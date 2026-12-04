// The PC Plus overlays' fonts and accent, from launcher.cpp (which also holds the 0.10 launcher, not built here).
// LoadLauncherFonts is copied unchanged; the app calls it with 0.12's font atlas.
#include <filesystem>
#include <system_error>

#include <imgui.h>

#include "trg/launcher.h"

#include "dpi.h"
#include "launcher.h"
#include "launcher_platform.h"

namespace gw2 {
namespace {
const ImVec4 kAccent = ImVec4(0.490f, 1.0f, 0.290f, 1.0f);
trg::Fonts g_fonts;
float g_font_density = 1.0f;
}  // namespace

void LoadLauncherFonts(ImFontAtlas* atlas, float density) {
  // Latin-1 plus General Punctuation.
  static const ImWchar kRanges[] = {0x0020, 0x00FF, 0x2010, 0x205E, 0};
  density = ValidDpiScale(density);
  g_font_density = density;
  ImFontConfig config;
  config.RasterizerDensity = density;
  const auto load = [&](const std::filesystem::path& path) -> ImFont* {
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) {
      return nullptr;
    }
    return atlas->AddFontFromFileTTF(Utf8(path).c_str(), g_fonts.size, &config, kRanges);
  };
  const UiFontFiles fonts = FindUiFonts();
  g_fonts.regular = load(fonts.regular);
  g_fonts.semibold = load(fonts.semibold);
  g_fonts.bold = load(fonts.bold);
}

ImFont* LauncherRegularFont() {
  return g_fonts.regular;
}

ImFont* LauncherSemiboldFont() {
  return g_fonts.semibold;
}

ImVec4 LauncherAccent() {
  return kAccent;
}

}  // namespace gw2
