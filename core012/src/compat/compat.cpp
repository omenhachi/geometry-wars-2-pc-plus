// Compatibility (replay-core spike): the cvar registry and the guest heap handed over by the app.
#include <atomic>
#include <format>

#include <toml++/toml.hpp>

#include <rex/cvar.h>
#include <rex/system/xmemory.h>

namespace rex::cvar {

std::map<std::string, CompatFlag, std::less<>>& Registry() {
  static std::map<std::string, CompatFlag, std::less<>> registry;
  return registry;
}

namespace {
SdkBridge g_sdk_bridge;
}  // namespace

void SetSdkBridge(SdkBridge bridge) { g_sdk_bridge = bridge; }

// A name that is not one of ours may be one of 0.10's SDK settings, which live under new names in 0.12 (sdk_settings.cpp).
bool SetFlagByName(std::string_view name, std::string_view value) {
  auto it = Registry().find(name);
  if (it != Registry().end()) return it->second.set(value);
  return g_sdk_bridge.set && g_sdk_bridge.set(name, value);
}

std::string GetFlagByName(std::string_view name) {
  auto it = Registry().find(name);
  if (it != Registry().end()) return it->second.get();
  std::string value;
  if (g_sdk_bridge.get && g_sdk_bridge.get(name, value)) return value;
  return {};
}

const FlagEntry* GetFlagInfo(std::string_view name) {
  auto it = Registry().find(name);
  return it == Registry().end() ? nullptr : &it->second;
}

void ResetToDefault(std::string_view name) {
  auto it = Registry().find(name);
  if (it != Registry().end()) it->second.set(it->second.default_value);
}

namespace {
std::vector<std::pair<std::string, std::string>> g_other_values;

void LoadTable(const toml::table& table) {
  for (const auto& [key, node] : table) {
    if (const toml::table* inner = node.as_table()) {
      LoadTable(*inner);
      continue;
    }
    std::string text;
    if (auto v = node.value_exact<bool>()) text = *v ? "true" : "false";
    else if (auto i = node.value_exact<int64_t>()) text = std::to_string(*i);
    else if (auto d = node.value_exact<double>()) text = std::format("{}", *d);
    else if (auto str = node.value_exact<std::string>()) text = *str;
    else continue;
    if (Registry().contains(key.str())) {
      SetFlagByName(key.str(), text);
    } else {
      g_other_values.emplace_back(std::string(key.str()), std::move(text));
    }
  }
}
}  // namespace

void LoadConfig(const std::filesystem::path& path) {
  try {
    LoadTable(toml::parse_file(path.string()));
  } catch (const toml::parse_error&) {
    // An unreadable file leaves every flag as it was, as 0.10 did.
  }
}

std::vector<std::pair<std::string, std::string>> TakeOtherConfigValues() { return std::exchange(g_other_values, {}); }

std::vector<std::string> TakeCommandLine(const std::vector<std::string>& args) {
  std::vector<std::string> rest;
  for (size_t i = 0; i < args.size(); ++i) {
    std::string_view arg = args[i];
    if (!arg.starts_with("--")) {
      rest.push_back(args[i]);
      continue;
    }
    std::string_view body = arg.substr(2);
    const size_t eq = body.find('=');
    const std::string_view name = body.substr(0, eq);
    auto it = Registry().find(name);
    if (it == Registry().end()) {
      rest.push_back(args[i]);
      continue;
    }
    std::string_view value;
    if (eq != std::string_view::npos) {
      value = body.substr(eq + 1);
    } else if (!it->second.set("") && i + 1 < args.size() && !std::string_view(args[i + 1]).starts_with("--")) {
      value = args[++i];  // --name value, for a flag that is not a bool
    } else {
      continue;  // a bool given as --name: set to true above
    }
    it->second.set(value);
  }
  return rest;
}

}  // namespace rex::cvar

namespace rex::system {
namespace {
std::atomic<CompatMemory*> g_memory{nullptr};
}
CompatMemory* kernel_memory() { return g_memory.load(std::memory_order_acquire); }
void SetKernelMemory(rex::kernel::ISystemHeap& heap, rex::memory::GuestMembase membase) {
  g_memory.store(new CompatMemory(heap, membase), std::memory_order_release);  // kept for the session
}
}  // namespace rex::system

// Kernel exports (compat/rex/ppc.h). Resolved once per symbol; a missing export is a broken install, so it stops.
#include <windows.h>

#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>

#include <rex/logging.h>
#include <rex/ppc.h>

namespace rex::compat {
void CallKernelExport(const char* symbol, PPCContext& ctx, u8* base) {
  static std::mutex mutex;
  static std::unordered_map<std::string, PPCFunc*> found;
  PPCFunc* function = nullptr;
  {
    std::lock_guard lock(mutex);
    auto [it, added] = found.try_emplace(symbol, nullptr);
    if (added) {
      if (HMODULE kernel = GetModuleHandleW(L"rexkernel.dll")) {
        it->second = reinterpret_cast<PPCFunc*>(GetProcAddress(kernel, symbol));
      }
    }
    function = it->second;
  }
  if (!function) {
    REXLOG_ERROR("rexkernel.dll has no export {}", symbol);
    rex::FlushLogging();
    std::abort();
  }
  function(ctx, base);
}
}  // namespace rex::compat

// The entries are named only as template arguments; nothing calls them.
namespace rex::kernel::xam {
u32 XamInputGetState_entry(u32, u32, ppc_ptr_t<rex::input::X_INPUT_STATE>) { std::abort(); }
u32 XamUserGetName_entry(u32, mapped_string, u32) { std::abort(); }
}  // namespace rex::kernel::xam

// kernel_state (compat/rex/system/kernel_state.h).
#include <variant>

#include <rex/kernel/module.h>
#include <rex/kernel/object/module_object.h>
#include <rex/kernel/object/object_table.h>
#include <rex/system/kernel_state.h>

namespace rex::system {
namespace {
std::atomic<rex::kernel::TitleRuntime*> g_title{nullptr};
CompatKernelState g_kernel_state;
}  // namespace

rex::kernel::FunctionDispatcher* CompatKernelState::function_dispatcher() {
  static std::atomic<rex::kernel::FunctionDispatcher*> found{nullptr};
  if (auto* dispatcher = found.load(std::memory_order_acquire)) return dispatcher;
  rex::kernel::TitleRuntime* title = g_title.load(std::memory_order_acquire);
  if (!title) return nullptr;
  const auto executable = title->GetModuleRegistry().GetExecutable();
  if (!executable) return nullptr;
  rex::kernel::ObjectPin pin = title->GetObjectTable().Get(*executable);
  if (!pin) return nullptr;
  auto* module = std::get_if<rex::kernel::ModuleObject>(&pin.GetData());
  rex::kernel::XEXModule* xex = module ? module->GetXEX() : nullptr;
  rex::kernel::FunctionDispatcher* dispatcher = xex ? xex->GetFunctionDispatcher() : nullptr;
  found.store(dispatcher, std::memory_order_release);
  return dispatcher;
}

CompatKernelState* kernel_state() { return g_title.load(std::memory_order_acquire) ? &g_kernel_state : nullptr; }
void SetTitleRuntime(rex::kernel::TitleRuntime* title) { g_title.store(title, std::memory_order_release); }
}  // namespace rex::system
