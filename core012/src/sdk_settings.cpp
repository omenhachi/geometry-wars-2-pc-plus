#include "sdk_settings.h"

#include <rex/cvar.h>

#include <charconv>
#include <string_view>

#include <rex/logging.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>
#include <string>

#include "graphics_adapters.h"
#include "internal_render_scale.h"
#include "launcher_settings.h"
#include "multisampling.h"

// 1.5.1's SDK flags PC Plus code reads by name: kept as compat flags with 1.5.1's defaults.
REXCVAR_DEFINE_INT32(resolution_scale, 1, "GPU", "Draw resolution scale (0.12: gpu.resolution_scale_x/y)");
REXCVAR_DEFINE_INT32(gw2_internal_render_scale, 100, "GPU", "Internal render percent (not on 0.12 yet)");

namespace gw2 {
namespace {

struct Mapping {
  std::string_view from;
  std::string_view to;
};

// Same meaning, new name.
constexpr Mapping kRenamed[] = {
    {"fullscreen", "ui.fullscreen"},
    {"window_width", "ui.window_width"},
    {"window_height", "ui.window_height"},
    {"audio_mute", "apu.mute"},
    {"vsync", "gpu.vsync"},
    {"swap_post_effect", "gpu.xenos.swap_post_effect"},
    {"mnk_mode", "hid.mnk_mode"},
    {"mnk_mouse", "hid.mnk_mouse"},
    {"mnk_sensitivity", "hid.mnk_sensitivity"},
    {"audio_maxqframes", "apu.max_queued_frames"},
    {"draw_resolution_scaled_texture_offsets", "gpu.d3d12.draw_resolution_scaled_texture_offsets"},
    {"render_target_path_d3d12", "gpu.d3d12.render_target_path"},
    {"native_2x_msaa", "gpu.xenos.native_2x_msaa"},
    {"d3d12_adapter", "gpu.d3d12.adapter"},
};

// The 0.12 name of a 0.10 SDK setting PC Plus reads or writes by name, or empty. The monitor is counted differently.
std::string NewName(std::string_view name) {
  for (const Mapping& mapping : kRenamed) {
    if (name == mapping.from) return std::string(mapping.to);
  }
  if (name.starts_with("keybind_")) return "hid." + std::string(name);
  if (name == "monitor") return "ui.monitor";
  return {};
}

bool BridgeGet(std::string_view name, std::string& value) {
  const std::string new_name = NewName(name);
  if (new_name.empty()) return false;
  auto setting = rex::GetSettingsRegistry().Find(new_name);
  if (!setting || !*setting) return false;
  value = (*setting)->GetText();
  if (name == "monitor") {
    int monitor = 0;
    std::from_chars(value.data(), value.data() + value.size(), monitor);
    value = std::to_string(monitor + 1);  // 0.12's first display is 0.10's 1
  }
  return true;
}

bool BridgeSet(std::string_view name, std::string_view value) {
  std::string new_name = NewName(name);
  if (new_name.empty()) return false;
  std::string text(value);
  if (name == "monitor") {
    int monitor = 0;
    std::from_chars(text.data(), text.data() + text.size(), monitor);
    text = std::to_string(monitor <= 1 ? 0 : monitor - 1);
  }
  return bool(rex::GetSettingsRegistry().SetText(rex::SettingLayer::kRuntime, new_name, text));
}

void Set(rex::SettingsRegistry& settings, std::string_view name, std::string_view text) {
  if (auto result = settings.SetText(rex::SettingLayer::kFile, name, text); !result) {
    REXLOG_WARN("Settings: {} = {} not applied on ReXGlue 0.12", name, text);
  }
}

// The launcher's Graphics choices, as 1.5.1 applies them at start (its OnFinalizePaths): the render path, the
// Multisampling workaround and the graphics card, into 0.12's settings before the GPU is set up. The 75% internal
// render (SDK patch 0036) has no 0.12 equivalent, so the plan is made at 100%.
void ApplyGraphicsChoices(rex::SettingsRegistry& settings) {
  std::string configured;
  if (auto setting = settings.Find("gpu.d3d12.render_target_path"); setting && *setting) configured = (*setting)->GetText();
  const RenderPath choice = ParseRenderPath(rex::cvar::GetFlagByName(kRenderPathKey));
  const RenderPathPlan plan = PlanRenderPath(choice, kInternalRenderScaleNative, configured);
  if (plan.target_path) Set(settings, "gpu.d3d12.render_target_path", *plan.target_path);
  const bool compatibility = rex::cvar::GetFlagByName(kMultisamplingKey) == "true";
  Set(settings, "gpu.xenos.native_2x_msaa", Native2xMsaaFor(compatibility) ? "true" : "false");
  std::string card = rex::cvar::GetFlagByName("gw2_graphics_adapter");
  if (ParseGraphicsAdapter(card)) {
    const int index = ResolveGraphicsAdapter(card, ListGraphicsAdapters());
    if (index >= 0) {
      Set(settings, "gpu.d3d12.adapter", std::to_string(index));
    } else {
      REXLOG_WARN("Graphics card {} is not available, using Automatic", card);
      card.clear();
    }
  }
  std::string path = plan.target_path ? std::string(*plan.target_path) : configured;
  REXLOG_INFO("Graphics: render path {} (gpu.d3d12.render_target_path \"{}\"), {}, graphics card {}",
              rex::cvar::GetFlagByName(kRenderPathKey), path, compatibility ? "4x MSAA (Compatibility)" : "2x MSAA",
              card.empty() ? "auto" : card);
}

}  // namespace

void ApplySdkSettings(rex::SettingsRegistry& settings, const std::vector<std::pair<std::string, std::string>>& values) {
  rex::cvar::SetSdkBridge({&BridgeGet, &BridgeSet});
  // 1.5.1's draw-path defaults (its SDK patch 0006), as title defaults so a config or command line still wins. 0.12
  // clears the page state at every frame end, which re-uploads every buffer the next frame: the GPU Commands thread
  // was busy copying the whole time and held the game near 120 fps (144 limit: 117 fps before, 143 after).
  for (const auto& [name, text] : {std::pair<std::string_view, std::string_view>{"gpu.xenos.clear_memory_page_state", "false"},
                                   {"gpu.xenos.primitive_processor_cache_min_indices", "4096"}}) {
    if (auto result = settings.SetText(rex::SettingLayer::kTitle, name, text); !result) {
      REXLOG_WARN("Settings: {} = {} not applied on ReXGlue 0.12", name, text);
    }
  }
  for (const auto& [name, text] : values) {
    bool done = false;
    for (const Mapping& mapping : kRenamed) {
      if (name == mapping.from) {
        Set(settings, mapping.to, text);
        done = true;
      }
    }
    if (done) continue;
    if (name.starts_with("keybind_")) {
      Set(settings, "hid." + name, text);  // the same binding names and key list format
    } else if (name == "monitor") {
      // 0.10 counts 0 as the default and 1 as the primary display, 2 the second; 0.12 counts displays from 0.
      int monitor = 0;
      std::from_chars(text.data(), text.data() + text.size(), monitor);
      Set(settings, "ui.monitor", std::to_string(monitor <= 1 ? 0 : monitor - 1));
    } else if (name == "license_mask" || name == "gpu_plugin") {
      // The app sets the license itself (OnConfigure); 0.12 picks its GPU driver by platform.
    } else {
      REXLOG_INFO("Settings: {} is not used on ReXGlue 0.12", name);
    }
  }
  // resolution_scale is a compat flag (below), so PC Plus code reading it (the benchmark line) sees the player's value:
  // 0.12's draw resolution scale. gw2_internal_render_scale (SDK patch 0036) has no 0.12 equivalent yet: patch triage.
  ApplyGraphicsChoices(settings);
  const std::string scale = rex::cvar::GetFlagByName("resolution_scale");
  if (scale != "1") {
    Set(settings, "gpu.resolution_scale_x", scale);
    Set(settings, "gpu.resolution_scale_y", scale);
  }
}

}  // namespace gw2
