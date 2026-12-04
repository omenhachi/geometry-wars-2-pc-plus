// The game's Achievements row on ReXGlue 0.12: a PC Plus panel in the style of Watch replays (the game's line font on a
// dark grid, the interface colour), in place of the SDK's plain list. Icons come from the game's own XDBF data, as
// 1.5.1's did. live_fix.cpp holds the game's input while it shows; B (from the game's pad) or Escape closes it.
#include "achievements_panel_012.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem/xdbf.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging.h>
#include <rex/title.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>
#include <rex/utility.h>
#include <rex/xam/achievement_manager.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_STATIC
#include <stb_image.h>

#include "line_font.h"
#include "live_fix.h"
#include "neon_ui.h"
#include "window_host.h"

REXCVAR_DEFINE_INT32(gw2_test_unlock, -1, "Test",
                     "Test only: unlock the achievement at this list position 18 s after start (shows the toast)");

namespace gw2 {
namespace {

using neon::Rgba;
using neon::Theme;
using neon::TileGrid;

// Icons are drawn as quads, not textures: an ImGui texture made while the game runs races 0.12's renderer (the UI
// thread adds it while the game's frames paint), which crashed in the driver. 48 x 48 cells, runs of one colour merged.
constexpr int kIconCells = 48;

struct IconPixels {
  std::vector<uint32_t> rgba;  // kIconCells squared, ABGR as ImU32, alpha 0 where transparent
};

std::string Grouped(int value) {
  std::string digits = std::to_string(value);
  for (int i = int(digits.size()) - 3; i > 0; i -= 3) digits.insert(size_t(i), ",");
  return digits;
}

// Splits `text` into lines no wider than `width` at `size` in the line font.
std::vector<std::string> Wrap(const std::string& text, float size, float width) {
  std::vector<std::string> lines;
  std::string line;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find(' ', pos);
    if (end == std::string::npos) end = text.size();
    const std::string word = text.substr(pos, end - pos);
    pos = end + 1;
    const std::string candidate = line.empty() ? word : line + " " + word;
    if (!line.empty() && line_font::GameWidth(candidate, size) > width) {
      lines.push_back(line);
      line = word;
    } else {
      line = candidate;
    }
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

// The achievement icons, decoded once and shared by the panel and the unlock toast. UI thread only.
class IconCache {
 public:
  // Draws the icon at `at`, `size` across; a locked one greyed and dimmed.
  static void Draw(ImDrawList* draw, const IconPixels& icon, ImVec2 at, float size, bool locked) {
    const float cell = size / float(kIconCells);
    for (int row = 0; row < kIconCells; ++row) {
      int x = 0;
      while (x < kIconCells) {
        uint32_t c = icon.rgba[size_t(row * kIconCells + x)];
        int end = x + 1;
        while (end < kIconCells && icon.rgba[size_t(row * kIconCells + end)] == c) ++end;
        const uint32_t alpha = c >> 24;
        if (alpha >= 8) {
          if (locked) {
            const uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
            const uint32_t grey = (r * 30 + g * 59 + b * 11) / 100 * 55 / 100 + 20;
            c = (alpha * 55 / 100) << 24 | (grey + 8) << 16 | grey << 8 | grey;
          }
          // Each run overlaps its neighbours by a fraction of a cell, so no seams show between rows.
          draw->AddRectFilled(ImVec2(at.x + float(x) * cell, at.y + float(row) * cell),
                              ImVec2(at.x + float(end) * cell + 0.35f, at.y + float(row + 1) * cell + 0.35f), c);
        }
        x = end;
      }
    }
  }

  // The icon from the game's XDBF image section, decoded once (PNG) and scaled to kIconCells, or null.
  const IconPixels* Get(rex::kernel::TitleRuntime& title, uint32_t image_id) {
    if (image_id == 0) return nullptr;
    auto it = icons_.find(image_id);
    if (it != icons_.end()) return it->second.get();
    std::unique_ptr<IconPixels> icon;
    if (!xdbf_) xdbf_ = title.GetTitleXDBF();
    if (xdbf_) {
      const rex::filesystem::XDBFBlock block = xdbf_->GetEntry(rex::filesystem::XDBFSection::kImage, image_id);
      int w = 0, h = 0, channels = 0;
      stbi_uc* pixels = block ? stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(block.buffer), int(block.size),
                                                     &w, &h, &channels, 4)
                              : nullptr;
      if (pixels && w > 0 && h > 0) {
        icon = std::make_unique<IconPixels>();
        icon->rgba.resize(size_t(kIconCells) * kIconCells);
        // Box filter: each cell averages the source pixels it covers (premultiplied, so edges stay clean).
        for (int cy = 0; cy < kIconCells; ++cy) {
          for (int cx = 0; cx < kIconCells; ++cx) {
            const int x0 = cx * w / kIconCells, x1 = std::max(x0 + 1, (cx + 1) * w / kIconCells);
            const int y0 = cy * h / kIconCells, y1 = std::max(y0 + 1, (cy + 1) * h / kIconCells);
            uint32_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int py = y0; py < y1; ++py) {
              for (int px = x0; px < x1; ++px) {
                const stbi_uc* p = pixels + (size_t(py) * size_t(w) + size_t(px)) * 4;
                sr += p[0] * p[3];
                sg += p[1] * p[3];
                sb += p[2] * p[3];
                sa += p[3];
                ++n;
              }
            }
            const uint32_t a = sa / n;
            const uint32_t r = sa ? sr / sa : 0, g = sa ? sg / sa : 0, b = sa ? sb / sa : 0;
            // Quantised a little so neighbouring cells of nearly one colour merge into a run.
            icon->rgba[size_t(cy * kIconCells + cx)] =
                (a & 0xF8) << 24 | (b & 0xFC) << 16 | (g & 0xFC) << 8 | (r & 0xFC);
          }
        }
      }
      stbi_image_free(pixels);
    }
    const IconPixels* raw = icon.get();
    icons_.emplace(image_id, std::move(icon));
    return raw;
  }

 private:
  std::unique_ptr<rex::filesystem::IXDBFTitleData> xdbf_;
  std::unordered_map<uint32_t, std::unique_ptr<IconPixels>> icons_;
};

IconCache g_icons;

class AchievementsPanel final : public rex::ui::DialogBase {
 public:
  AchievementsPanel(rex::kernel::TitleRuntime& title, std::function<void()> request_close)
      : title_(title), request_close_(std::move(request_close)) {}


  bool Draw(ImGuiIO& io) override {
    if (closing_) return false;
    // 0.12's overlay uses 16-bit indices; its D3D12 and Vulkan drawers honour each command's vertex offset, so ImGui may
    // split a big draw list (dozens of icons as quads) rather than overflow 65,535 vertices.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) request_close_();

    // ListAchievements leaves `unlocked` false; the manager's IsUnlocked has the saved state.
    auto& manager = title_.GetAchievementManager();
    auto list = manager.ListAchievements();
    for (auto& a : list) a.unlocked = a.unlocked || manager.IsUnlocked(a.id);
    int unlocked = 0, earned = 0, total = 0;
    for (const auto& a : list) {
      total += int(a.gamerscore);
      if (a.unlocked) {
        ++unlocked;
        earned += int(a.gamerscore);
      }
    }

    const float cw = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float ch = cw * 9.0f / 16.0f;
    const ImVec2 origin((io.DisplaySize.x - cw) * 0.5f, (io.DisplaySize.y - ch) * 0.5f);
    const float u = ch / 100.0f;
    const ImVec2 p0(origin.x + cw * 0.14f, origin.y + ch * 0.08f);
    const ImVec2 p1(origin.x + cw * 0.86f, origin.y + ch * 0.92f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize, Rgba(0, 0, 0, 0.45f));
    draw->AddRectFilled(p0, p1, Rgba(0.02f, 0.03f, 0.08f, 1.0f), u * 1.2f);
    TileGrid(draw, p0, p1, u);
    draw->AddRect(p0, p1, Theme(0.0, 0.25f), u * 1.2f, 0, u * 0.9f);
    draw->AddRect(p0, p1, Theme(0.0, 0.9f), u * 1.2f, 0, u * 0.25f);

    const float pad = u * 3.0f;
    const float title = u * 4.6f;
    line_font::GameText(draw, ImVec2(p0.x + pad, p0.y + pad), title, "Achievements", Theme(),
                        std::max(1.2f, title * 0.06f));
    // The count and gamerscore, right-aligned on the title's line.
    const float stat = u * 2.6f;
    const float stat_thin = std::max(1.0f, stat * 0.07f);
    const std::string score = Grouped(earned) + "G of " + Grouped(total) + "G";
    const std::string count = std::to_string(unlocked) + " of " + std::to_string(list.size());
    const float right = p1.x - pad;
    const float score_w = line_font::GameWidth(score, stat);
    const float stat_y = p0.y + pad + (title - stat) * 0.5f;
    line_font::GameText(draw, ImVec2(right - score_w, stat_y), stat, score, Rgba(1, 0.92f, 0.5f), stat_thin);
    line_font::GameText(draw, ImVec2(right - score_w - u * 3.0f - line_font::GameWidth(count, stat), stat_y), stat,
                        count, Rgba(1, 1, 1, 0.92f), stat_thin);
    // Progress, a thin neon line under the title.
    const float bar_y = p0.y + pad + title + u * 1.6f;
    const float left = p0.x + pad;
    draw->AddRectFilled(ImVec2(left, bar_y), ImVec2(right, bar_y + u * 0.5f), Theme(0.0, 0.15f), u * 0.25f);
    if (!list.empty() && unlocked > 0) {
      const float x = left + (right - left) * float(unlocked) / float(list.size());
      draw->AddRectFilled(ImVec2(left, bar_y), ImVec2(x, bar_y + u * 0.5f), Theme(0.0, 0.95f), u * 0.25f);
    }

    // Rows, scrolled by the stick or D-pad (held by live_fix.cpp) and the wheel, clipped to the list.
    const float list_top = bar_y + u * 2.4f;
    const float footer = u * 6.0f;
    const float list_bottom = p1.y - footer;
    const float icon = u * 6.4f;
    const float name = u * 2.6f;
    const float desc = u * 1.9f;
    const float text_left = left + icon + u * 2.2f;
    const float gs_col = u * 7.0f;
    const float text_width = right - gs_col - text_left;
    float content = 0;
    std::vector<std::vector<std::string>> wrapped;
    std::vector<float> heights;
    for (const auto& a : list) {
      wrapped.push_back(Wrap(a.GetDescription(), desc, text_width));
      const float h = std::max(icon, name + u * 1.0f + float(wrapped.back().size()) * desc * 1.45f) + u * 1.8f;
      heights.push_back(h);
      content += h;
    }
    const float view = list_bottom - list_top;
    const float max_scroll = std::max(0.0f, content - view);
    if (const float axis = live::AchievementsScrollAxis(); axis != 0.0f) scroll_ += axis * u * 55.0f * io.DeltaTime;
    if (ImGui::IsMouseHoveringRect(p0, p1, false) && io.MouseWheel != 0.0f) scroll_ -= io.MouseWheel * u * 8.0f;
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll);

    draw->PushClipRect(ImVec2(p0.x, list_top), ImVec2(p1.x, list_bottom), true);
    float y = list_top - scroll_;
    for (size_t i = 0; i < list.size(); ++i) {
      const auto& a = list[i];
      const float h = heights[i];
      if (y + h >= list_top && y <= list_bottom) DrawRow(draw, a, wrapped[i], y, h, left, right, u, icon, name, desc);
      y += h;
    }
    draw->PopClipRect();
    // Fades at the clipped edges, so a cut row reads as more to scroll to.
    if (scroll_ > 0.5f) {
      draw->AddRectFilledMultiColor(ImVec2(p0.x + u, list_top), ImVec2(p1.x - u, list_top + u * 3.0f),
                                    Rgba(0.02f, 0.03f, 0.08f, 1), Rgba(0.02f, 0.03f, 0.08f, 1),
                                    Rgba(0.02f, 0.03f, 0.08f, 0), Rgba(0.02f, 0.03f, 0.08f, 0));
    }
    if (scroll_ < max_scroll - 0.5f) {
      draw->AddRectFilledMultiColor(ImVec2(p0.x + u, list_bottom - u * 5.0f), ImVec2(p1.x - u, list_bottom),
                                    Rgba(0.02f, 0.03f, 0.08f, 0), Rgba(0.02f, 0.03f, 0.08f, 0),
                                    Rgba(0.02f, 0.03f, 0.08f, 1), Rgba(0.02f, 0.03f, 0.08f, 1));
    }

    const float hint = u * 2.0f;
    const std::string hints = PromptsUseKeyboard() ? "Wheel Scroll   Esc Back" : "Stick Scroll   B Back";
    line_font::GameText(draw, ImVec2(left, p1.y - pad - hint), hint, hints, Rgba(0.7f, 0.75f, 0.85f, 0.85f),
                        std::max(1.0f, hint * 0.07f));
    return true;
  }

  bool WantsExclusiveInput() const override { return false; }  // live_fix.cpp holds the game's pad itself

  void Close() { closing_ = true; }

 private:
  void DrawRow(ImDrawList* draw, const rex::Achievement& a, const std::vector<std::string>& lines, float y, float h,
               float left, float right, float u, float icon, float name, float desc) {
    const ImVec2 r0(left, y), r1(right, y + h - u * 0.8f);
    if (a.unlocked) {
      draw->AddRectFilled(r0, r1, Theme(0.0, 0.10f), u * 0.6f);
      draw->AddRect(r0, r1, Theme(0.0, 0.45f), u * 0.6f, 0, 1.2f);
    } else {
      draw->AddRect(r0, r1, Rgba(0.5f, 0.55f, 0.7f, 0.25f), u * 0.6f, 0, 1.0f);
    }
    const ImVec2 i0(left + u * 1.0f, y + u * 0.5f), i1(i0.x + icon, i0.y + icon);
    if (const IconPixels* pixels = g_icons.Get(title_, a.image_id)) {
      IconCache::Draw(draw, *pixels, i0, icon, !a.unlocked);
    } else {
      draw->AddRect(i0, i1, Rgba(0.5f, 0.55f, 0.7f, 0.4f), u * 0.4f);
    }
    if (a.unlocked) draw->AddRect(i0, i1, Theme(0.0, 0.8f), u * 0.4f, 0, 1.5f);

    const float text_left = left + icon + u * 2.2f;
    const ImU32 name_colour = a.unlocked ? Theme() : Rgba(0.75f, 0.78f, 0.88f, 0.85f);
    line_font::GameText(draw, ImVec2(text_left, y + u * 0.9f), name, a.label, name_colour,
                        std::max(1.0f, name * 0.07f));
    float line_y = y + u * 0.9f + name + u * 1.0f;
    const ImU32 desc_colour = a.unlocked ? Rgba(0.9f, 0.93f, 1.0f, 0.9f) : Rgba(0.65f, 0.7f, 0.8f, 0.75f);
    for (const std::string& line : lines) {
      line_font::GameText(draw, ImVec2(text_left, line_y), desc, line, desc_colour, std::max(1.0f, desc * 0.07f));
      line_y += desc * 1.45f;
    }
    const std::string gs = std::to_string(a.gamerscore) + "G";
    const float gs_size = u * 2.6f;
    const ImU32 gs_colour = a.unlocked ? Rgba(1, 0.92f, 0.5f) : Rgba(0.6f, 0.62f, 0.7f, 0.7f);
    line_font::GameText(draw, ImVec2(right - u * 1.5f - line_font::GameWidth(gs, gs_size), y + u * 0.9f), gs_size, gs,
                        gs_colour, std::max(1.0f, gs_size * 0.07f));
  }

  rex::kernel::TitleRuntime& title_;
  std::function<void()> request_close_;
  float scroll_ = 0;
  bool closing_ = false;
};

AchievementsPanel* g_panel = nullptr;  // UI thread only

// "Achievement unlocked" in the game's look, in place of the SDK's grey window: a neon card that rises at the bottom
// of the screen with the icon, the name and its G, then fades. Unlocks arrive on the game's thread and wait here.
class AchievementToast final : public rex::ui::DialogBase {
 public:
  explicit AchievementToast(rex::kernel::TitleRuntime& title) : title_(title) {}

  void Push(const rex::Achievement& a) {
    std::lock_guard lock(mutex_);
    queue_.push_back({a.label, a.gamerscore, a.image_id, 0.0});
  }

  bool Draw(ImGuiIO& io) override {
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // as the panel
    if (const int test = REXCVAR_GET(gw2_test_unlock); test >= 0 && !tested_ && ImGui::GetTime() > 18.0) {
      tested_ = true;
      const auto list = title_.GetAchievementManager().ListAchievements();
      if (size_t(test) < list.size()) {
        title_.GetAchievementManager().UnlockAchievement(list[size_t(test)].id,
                                                         rex::xam::AchievementNotification::kShow);
      }
    }
    Entry entry;
    double age = 0;
    {
      std::lock_guard lock(mutex_);
      const double now = ImGui::GetTime();
      while (!queue_.empty()) {
        if (queue_.front().since == 0.0) queue_.front().since = now;
        age = now - queue_.front().since;
        if (age < kSeconds) break;
        queue_.pop_front();
      }
      if (queue_.empty()) return true;
      entry = queue_.front();
    }
    const float t = float(age);
    const float in = std::clamp(t / 0.35f, 0.0f, 1.0f);
    const float alpha = std::min(in, std::clamp((float(kSeconds) - t) / 0.6f, 0.0f, 1.0f));
    const float rise = 1.0f - (1.0f - in) * (1.0f - in) * (1.0f - in);

    const float cw = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float ch = cw * 9.0f / 16.0f;
    const ImVec2 origin((io.DisplaySize.x - cw) * 0.5f, (io.DisplaySize.y - ch) * 0.5f);
    const float u = ch / 100.0f;
    const float icon = u * 7.0f;
    const float head = u * 2.0f, name = u * 3.0f;
    const std::string gs = std::to_string(entry.gamerscore) + "G";
    const float text_w = std::max(line_font::GameWidth("Achievement unlocked", head),
                                  line_font::GameWidth(entry.label, name) + u * 3.0f + line_font::GameWidth(gs, name));
    const float w = u * 2.0f + icon + u * 2.2f + text_w + u * 2.5f;
    const float h = icon + u * 2.0f;
    const ImVec2 p0(origin.x + (cw - w) * 0.5f, origin.y + ch * 0.875f + (1.0f - rise) * u * 6.0f);
    const ImVec2 p1(p0.x + w, p0.y + h);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const auto fade = [alpha](ImU32 c) {
      return (c & 0x00FFFFFFu) | (ImU32(float(c >> 24) * alpha) << 24);
    };
    draw->AddRectFilled(p0, p1, fade(Rgba(0.02f, 0.03f, 0.08f, 0.94f)), u * 1.0f);
    draw->AddRect(p0, p1, fade(Theme(0.0, 0.25f)), u * 1.0f, 0, u * 0.9f);
    draw->AddRect(p0, p1, fade(Theme(0.0, 0.95f)), u * 1.0f, 0, u * 0.25f);
    // A sheen that crosses the card once as it arrives.
    if (t < 0.9f) {
      const float x = p0.x + (w + u * 8.0f) * (t / 0.9f) - u * 4.0f;
      draw->PushClipRect(p0, p1, true);
      draw->AddRectFilledMultiColor(ImVec2(x - u * 4.0f, p0.y), ImVec2(x, p1.y), 0, fade(Rgba(1, 1, 1, 0.18f)),
                                    fade(Rgba(1, 1, 1, 0.18f)), 0);
      draw->AddRectFilledMultiColor(ImVec2(x, p0.y), ImVec2(x + u * 4.0f, p1.y), fade(Rgba(1, 1, 1, 0.18f)), 0, 0,
                                    fade(Rgba(1, 1, 1, 0.18f)));
      draw->PopClipRect();
    }
    const ImVec2 i0(p0.x + u * 2.0f, p0.y + u * 1.0f);
    if (alpha > 0.6f) {  // the quads have no alpha of their own to fade, so the icon leaves a moment early
      if (const IconPixels* pixels = g_icons.Get(title_, entry.image_id)) IconCache::Draw(draw, *pixels, i0, icon, false);
    }
    draw->AddRect(i0, ImVec2(i0.x + icon, i0.y + icon), fade(Theme(0.0, 0.8f)), u * 0.4f, 0, 1.5f);
    const float tx = i0.x + icon + u * 2.2f;
    line_font::GameText(draw, ImVec2(tx, p0.y + u * 1.4f), head, "Achievement unlocked", fade(Theme()),
                        std::max(1.0f, head * 0.07f));
    const float ny = p0.y + u * 1.4f + head + u * 1.4f;
    line_font::GameText(draw, ImVec2(tx, ny), name, entry.label, fade(Rgba(1, 1, 1, 0.97f)),
                        std::max(1.2f, name * 0.07f));
    line_font::GameText(draw, ImVec2(p1.x - u * 2.5f - line_font::GameWidth(gs, name), ny), name, gs,
                        fade(Rgba(1, 0.92f, 0.5f)), std::max(1.2f, name * 0.07f));
    return true;
  }

  bool NeedsContinuousPaint() const override {
    std::lock_guard lock(mutex_);
    return !queue_.empty();
  }
  bool WantsExclusiveInput() const override { return false; }

 private:
  static constexpr double kSeconds = 5.0;
  struct Entry {
    std::string label;
    uint32_t gamerscore = 0;
    uint32_t image_id = 0;
    double since = 0.0;  // ImGui time it first showed, 0 while waiting
  };
  rex::kernel::TitleRuntime& title_;
  bool tested_ = false;
  mutable std::mutex mutex_;
  std::deque<Entry> queue_;
};

AchievementToast* g_toast = nullptr;
rex::ScopeGuard g_toast_listener;

}  // namespace

void ShowAchievementsPanel(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title, bool visible,
                           std::function<void()> request_close) {
  if (visible && !g_panel) {
    auto panel = std::make_unique<AchievementsPanel>(title, std::move(request_close));
    g_panel = panel.get();
    ui.AddDialog(std::move(panel));
  } else if (!visible && g_panel) {
    g_panel->Close();  // the UI drops it at its next frame
    g_panel = nullptr;
  }
}

void InstallAchievementToast(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title) {
  if (g_toast) return;
  // The SDK's own toast has no off switch: it is moved far off screen, and this one shows instead.
  ui.GetStyle().metrics.toast_padding = -100000.0f;
  auto toast = std::make_unique<AchievementToast>(title);
  g_toast = toast.get();
  ui.AddDialog(std::move(toast));
  g_toast_listener = title.GetAchievementManager().RegisterNotificationCallback(
      [](const rex::xam::AchievementEvent& event) {
        if (g_toast) g_toast->Push(event.achievement);
      });
}

}  // namespace gw2
