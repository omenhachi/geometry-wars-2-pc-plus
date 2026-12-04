// Compatibility (replay-core spike): ReXGlue 0.10's cvars, for the PC Plus files the core build takes unchanged.
//
// 0.12 replaced cvars with settings classes and refuses command-line options it does not know, so these are a small
// registry of their own: main() takes every --name=value that names one out of the command line before 0.12 reads
// it (TakeCommandLine). Storage and defaults work exactly as REXCVAR_DEFINE_* did in 0.10.
#pragma once

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rex::cvar {

struct CompatFlag {
  std::string name;
  std::function<bool(std::string_view)> set;
  std::function<std::string()> get;
  std::string default_value;  // filled in on registration, from the storage's initial value
};
using FlagEntry = CompatFlag;

std::map<std::string, CompatFlag, std::less<>>& Registry();

enum class Lifecycle { kHotReload, kInitOnly, kRequiresRestart };

// Registers on construction. 0.10's chained modifiers (.lifecycle, .allowed) are accepted and change nothing here:
// these flags are read once at start-up, and the launcher that checked allowed values stays on 0.10.
struct CompatRegistrar {
  explicit CompatRegistrar(CompatFlag flag) {
    flag.default_value = flag.get();
    std::string name = flag.name;
    Registry()[std::move(name)] = std::move(flag);
  }
  CompatRegistrar(const CompatRegistrar&) = default;
  CompatRegistrar& lifecycle(Lifecycle) { return *this; }
  CompatRegistrar& allowed(std::initializer_list<const char*>) { return *this; }
  template <typename T>
  CompatRegistrar& range(T, T) { return *this; }
};

bool SetFlagByName(std::string_view name, std::string_view value);
std::string GetFlagByName(std::string_view name);

// How GetFlagByName and SetFlagByName reach 0.10's SDK settings by their old names (installed by sdk_settings.cpp).
struct SdkBridge {
  bool (*get)(std::string_view name, std::string& value) = nullptr;
  bool (*set)(std::string_view name, std::string_view value) = nullptr;
};
void SetSdkBridge(SdkBridge bridge);
const FlagEntry* GetFlagInfo(std::string_view name);
inline std::vector<std::string> GetPendingRestartFlags() { return {}; }
inline void ClearPendingRestartFlags() {}
// Restores a flag's default value.
void ResetToDefault(std::string_view name);
// Reads a 0.10 settings file: every key, in any table, that names a compat flag sets it. Other keys are left for 0.12's
// own settings (the app maps the ones it owns).
void LoadConfig(const std::filesystem::path& path);
// The keys of the files LoadConfig read that name no compat flag (the SDK's own settings in 0.10), as text, in order.
std::vector<std::pair<std::string, std::string>> TakeOtherConfigValues();
// Sets every compat flag named on the command line (--name=value, --name value, or --name for a bool) and returns
// the arguments that are left, for 0.12.
std::vector<std::string> TakeCommandLine(const std::vector<std::string>& args);

namespace detail {
template <typename T>
bool ParseNumber(std::string_view v, T& out) {
  auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), out);
  return ec == std::errc() && ptr == v.data() + v.size();
}
inline bool ParseBool(std::string_view v, bool& out) {
  if (v == "true" || v == "1" || v.empty()) return out = true, true;
  if (v == "false" || v == "0") return out = false, true;
  return false;
}
}  // namespace detail

}  // namespace rex::cvar

#define REXCVAR_DECLARE(type, name) type& FLAGS_##name##_storage_()
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#define REXCVAR_SET(name, value) (FLAGS_##name##_storage_() = (value))

#define REXCVAR_COMPAT_DEFINE_(type, name, default_val, parse, show)                                    \
  type& FLAGS_##name##_storage_() {                                                                     \
    static type storage = (default_val);                                                                \
    return storage;                                                                                     \
  }                                                                                                     \
  static ::rex::cvar::CompatRegistrar _cvar_reg_##name = ::rex::cvar::CompatRegistrar({#name,                                          \
                                                        [](std::string_view v) {                        \
                                                          type parsed{};                                \
                                                          if (!(parse)) return false;                   \
                                                          FLAGS_##name##_storage_() = parsed;           \
                                                          return true;                                  \
                                                        },                                              \
                                                        []() -> std::string { return show; }})

#define REXCVAR_DEFINE_BOOL(name, default_val, category, desc)                                       \
  REXCVAR_COMPAT_DEFINE_(bool, name, default_val, ::rex::cvar::detail::ParseBool(v, parsed),       \
                         FLAGS_##name##_storage_() ? "true" : "false")
#define REXCVAR_DEFINE_INT32(name, default_val, category, desc)                                      \
  REXCVAR_COMPAT_DEFINE_(int32_t, name, default_val, ::rex::cvar::detail::ParseNumber(v, parsed),  \
                         std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_INT64(name, default_val, category, desc)                                      \
  REXCVAR_COMPAT_DEFINE_(int64_t, name, default_val, ::rex::cvar::detail::ParseNumber(v, parsed),  \
                         std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_UINT32(name, default_val, category, desc)                                     \
  REXCVAR_COMPAT_DEFINE_(uint32_t, name, default_val, ::rex::cvar::detail::ParseNumber(v, parsed), \
                         std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_DOUBLE(name, default_val, category, desc)                                     \
  REXCVAR_COMPAT_DEFINE_(double, name, default_val, ::rex::cvar::detail::ParseNumber(v, parsed),   \
                         std::to_string(FLAGS_##name##_storage_()))
#define REXCVAR_DEFINE_STRING(name, default_val, category, desc)                                     \
  REXCVAR_COMPAT_DEFINE_(std::string, name, default_val, (parsed = std::string(v), true),          \
                         FLAGS_##name##_storage_())
