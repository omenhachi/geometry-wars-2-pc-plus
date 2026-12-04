#pragma once

#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

#include <rex/filesystem.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <rex/ui/windowed_app_context.h>
#include <rex/version.h>

#include "achievements_overlay.h"
#include "aim_camera.h"
#include "active_log.h"
#include "cheat_menu.h"
#include "benchmark.h"
#include "video_export.h"
#include "custom_modes.h"
#include "custom_modes_menu.h"
#include "main_menu_panels.h"
#include "master_page.h"
#include "demo.h"
#include "diagnostics.h"
#include "engine_choice.h"
#include "frame_counter.h"
#include "game_files.h"
#include "hud_colour_hooks.h"
#include "graphics_fallback.h"
#include "guest_functions.h"
#include "input_summary.h"
#include "keyboard_prompts.h"
#include "online_leaderboard.h"
#include "launcher.h"
#include "launcher_cvars.h"
#include "launcher_platform.h"
#include "launcher_settings.h"
#include "live_fix.h"
#include "log_filter.h"
#include "log_path.h"
#include "replays_menu.h"
#include "pilot_menu.h"
#include "progression.h"
#include "progression_overlay.h"
#include "results_panel.h"
#include "rumble.h"
#include "session_log.h"
#include "system_info.h"
#include "title_logo.h"
#include "user_data.h"
#include "window_host.h"

inline rex::ui::FrameStats DebugOverlayFrameStats() {
  const gw2::GuestFrameStats stats = gw2::GetGuestFrameStats();
  return {stats.frame_time_ms, stats.fps, stats.frame_count};
}

class GeometryWarsRetroEvolved2App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& ctx) {
    gw2::SetApplicationId();
    gw2::InstallGuestFunctionTable(PPCImageConfig.func_mappings);
    return std::unique_ptr<GeometryWarsRetroEvolved2App>(
        new GeometryWarsRetroEvolved2App(ctx, "geometry_wars_retro_evolved_2", PPCImageConfig));
  }

 protected:
  void OnConfigurePaths(rex::PathConfig& paths) override {
    if (const auto inherited = gw2::TakeInheritedSessionLog()) {
      rex::cvar::SetFlagFromCommandLine("log_file", gw2::Utf8(*inherited));
      gw2::InstallCrashReports();
    }
    const std::filesystem::path port_folder = gw2::PortFolder();
    if (paths.game_data_root.empty()) {
      paths.game_data_root = port_folder / "game";
    }
    shipped_config_ = paths.config_path;
    ChooseUserData(paths, port_folder);
    // ReXGlue writes its logs beside the executable, which is read-only inside an AppImage.
    const bool appimage = port_folder != rex::filesystem::GetExecutableFolder();
    if (appimage && rex::cvar::GetFlagByName("log_file").empty()) {
      const std::filesystem::path logs = gw2::LogsFolder(port_folder, paths.user_data_root, {}, appimage);
      if (const std::filesystem::path file = gw2::NextLogFile(logs, "geometry_wars_retro_evolved_2");
          !file.empty()) {
        rex::cvar::SetFlagByName("log_file", gw2::Utf8(file));
      }
    }
  }

  bool SetupPresentation() override {
    if (!TakeEngineTurn()) {
      return false;  // another engine has the save, or 2.0's engine plays instead: no window
    }
    if (rex::ReXApp::SetupPresentation()) {
      return true;
    }
    REXLOG_WARN("Graphics unavailable; opening the launcher without graphics");
    gw2::RunLauncherWithoutGraphics(
        gw2::DescribeGameFilesWithoutGraphics(game_data_root(), gw2::CheckGameFiles(game_data_root()).state));
    return false;
  }

  // Before the window: one engine at a time on the save, and with PC Plus 2.0's engine chosen and no launcher to show,
  // this exe hands over to it and waits for it to close, so whatever started PC Plus (a shortcut, Steam, the arcade)
  // sees the whole session. The hidden video export copy is neither: it never writes the save.
  bool TakeEngineTurn() {
    if (!rex::cvar::GetFlagByName("gw2_export_video").empty()) {
      return true;
    }
    const std::filesystem::path user_data = std::filesystem::absolute(user_data_root());
    // Started again while PC Plus plays (a double-click): its window comes forward at once. Only a launcher
    // restarting itself or a game closing is waited for, as those hand the save over in a moment.
    if (!gw2::engine_choice::TakeLock(user_data, 0)) {
      if (!REXCVAR_GET(gw2_skip_launcher) && gw2::BringRunningForward()) {
        REXLOG_INFO("PC Plus is already running on this save; brought it forward, closing");
        return false;
      }
      if (!gw2::engine_choice::TakeLock(user_data, 10000)) {
        REXLOG_WARN("PC Plus is already running on this save; closing");
        gw2::ShowAlreadyRunning();
        return false;
      }
    }
    if (!NewEngineChosen()) {
      gw2::engine_choice::ClearStarting(user_data);  // a marker from before Classic Engine was turned on
      return true;
    }
    if (gw2::engine_choice::StartingNow(user_data)) {
      REXLOG_INFO("PC Plus 2.0 is starting from another launch; closing");  // a double-click
      gw2::engine_choice::ReleaseLock();
      return false;
    }
    const bool game_ready = gw2::CheckGameFiles(game_data_root()).state == gw2::GameFileState::kValid;
    const bool show_setting = rex::cvar::GetFlagByName(gw2::kShowLauncherKey) != "false";
    if (gw2::LauncherWanted(game_ready, show_setting || NewEngineFailed(), gw2::ShiftHeld(),
                            REXCVAR_GET(gw2_skip_launcher))) {
      return true;  // the launcher opens here, and its Play starts 2.0
    }
    gw2::engine_choice::MarkStarting(user_data);
    gw2::engine_choice::ReleaseLock();
    REXLOG_INFO("Starting PC Plus 2.0's engine and waiting for it to close");
    unsigned long exit_code = 0;
    if (!gw2::StartExperimental(game_data_root(), user_data, gw2::benchmark::RelaunchArgs(), &exit_code)) {
      gw2::engine_choice::ClearStarting(user_data);
      REXLOG_WARN("Could not start PC Plus 2.0's engine; playing on the Classic engine");
      return gw2::engine_choice::TakeLock(user_data, 10000);
    }
    REXLOG_INFO("PC Plus 2.0 closed (exit code {})", exit_code);
    rex::FlushLogging();
    // Its exit code, as if this process had played: nothing here was set up beyond the log.
    std::_Exit(int(exit_code));
    return false;
  }

  bool NewEngineChosen() const {
    return !gw2::ExperimentalExe().empty() && !gw2::engine_choice::ClassicChosen();
  }

  // 2.0's engine is chosen and never reached its main menu last time: the launcher opens to say so.
  bool NewEngineFailed() const {
    return NewEngineChosen() && gw2::engine_choice::DidNotStartLastTime(std::filesystem::absolute(user_data_root()));
  }

  void OnPostInitLogging() override {
    gw2::InitializeProcessUptime();
    gw2::InstallCrashReports();
    const gw2::UserDataMessage message = gw2::DescribeUserData(user_data_);
    if (message.warning) {
      REXLOG_WARN("{}", message.text);
    } else {
      REXLOG_INFO("{}", message.text);
    }
    gw2::LoadPlayerSettings(gw2::LauncherSettingsPath(user_data_root()));
    gw2::ApplyDetailedLogging();
    gw2::InstallSessionLogCleanup();
    gw2::RemoveDiscardedSessionLogs();
    const gw2::ApplicationIdentity identity{
        .product = "Geometry Wars: Retro Evolved 2",
        .version = GW2_PORT_VERSION,
        .build_config = gw2::BuildConfigurationName(),
        .architecture = gw2::ArchitectureName(),
        .sdk = REXGLUE_VERSION_STRING,
        .backend = gw2::GraphicsBackendName(),
    };
    REXLOG_INFO("{}", gw2::FormatApplicationVersion(identity));
    REXLOG_INFO("{}", gw2::FormatBuildIdentity(identity));
    gw2::ApplyGraphicsAdapter();
    gw2::ApplyAspectRatio();
  }

  // The requested window is recorded before the display fit caps it, so a size the player saved is not reported as
  // changed.
  void OnPreSetup(rex::RuntimeConfig&) override {
    settings_ = std::make_unique<gw2::GameSettings>(cvars_, gw2::LauncherSettingsPath(user_data_root()),
                                                    shipped_config_);
    settings_->Capture();
    settings_->MarkWindowCreated();
    gw2::SettleStartupCvars();
    SetGuestFrameStats(DebugOverlayFrameStats);
    PlaceLauncherWindow();
  }

  // The window is shown inside Open(), so a saved placement has to be in effect before it is created. The SDK opens
  // it fullscreen from the `fullscreen` cvar, which carries the launcher's own choice until Play applies Display mode.
  void PlaceLauncherWindow() {
    const bool game_ready = gw2::CheckGameFiles(game_data_root()).state == gw2::GameFileState::kValid;
    if (!gw2::LauncherWanted(game_ready, gw2::ShowLauncherSetting(*settings_) || NewEngineFailed(), gw2::ShiftHeld(),
                             REXCVAR_GET(gw2_skip_launcher))) {
      return;
    }
    const gw2::WindowPlacement saved = gw2::ReadPlacement(*settings_);
    rex::cvar::SetFlagByName(gw2::kFullscreenKey, saved.fullscreen ? "true" : "false");
    gw2::InstallPreShowPlacement(gw2::PlanPreShow(saved, gw2::WorkAreas()), saved);
  }

  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    if (drawer) {
      gw2::CreateFrameCounter(drawer);
      gw2::CreateResultsPanel(drawer);
      gw2::CreateProgressionOverlay(drawer);
      gw2::replays_menu::CreateReplaysMenu(drawer);
      gw2::custom_modes_menu::CreateCustomModesMenu(drawer);
      gw2::pilot_menu::CreatePilotMenu(drawer);
      gw2::benchmark::CreateOverlay(drawer);
      gw2::master_page::CreateOverlay(drawer);
      gw2::main_menu_panels::CreateOverlay(drawer);
      gw2::demo::RegisterKeys();
      gw2::custom_modes::RegisterKeys();
      gw2::CreateMouseAim(drawer);
      gw2::CreateCursorSync(drawer);
    }
  }

  void OnConfigureFonts(ImFontAtlas* atlas) override {
    gw2::LoadLauncherFonts(atlas, window() ? float(window()->GetDpi()) / float(window()->GetMediumDpi()) : 1.0f);
  }

  void OnDpiScaleChanged(float scale) override {
    gw2::UpdateLauncherFonts(imgui_drawer(), immediate_drawer(), scale);
  }

  // Missing or invalid game files open the launcher before the runtime exists, since it is the only way to install.
  // Valid files open it after the runtime is built, so the Achievements page reads the game's own achievement data.
  std::optional<rex::PathConfig> OnFinalizePaths(const rex::PathConfig& defaults,
                                                 std::function<void(rex::PathConfig)> resume) override {
    gw2::AttachWindowHost(window(), app_context(), [this] { ToggleWindowMode(); },
                          [this] { return !launcher_open_; }, [this] { return CursorUiActive(); });
    gw2::ApplyWindowIcon();
    settings_->CaptureLateRegistered();
    gw2::ApplyMultisampling(cvars_);
    REXLOG_INFO("Multisampling: {}", REXCVAR_GET(gw2_msaa_compatibility) ? "4x MSAA (Compatibility)" : "2x MSAA");
    // Before the runtime builds the render target cache, which reads the path once; the launcher may open after it.
    gw2::ApplyInternalRenderPath(cvars_);
    REXLOG_INFO("Render path: {} (render_target_path_d3d12 \"{}\", internal render {}%)",
                rex::cvar::GetFlagByName(gw2::kRenderPathKey), rex::cvar::GetFlagByName(gw2::kD3D12RenderTargetPathKey),
                rex::cvar::GetFlagByName(gw2::kInternalRenderScaleKey));
    const bool game_ready = gw2::CheckGameFiles(defaults.game_data_root).state == gw2::GameFileState::kValid;
    // Before the runtime mounts the game folder, which it lists once.
    if (game_ready) {
      gw2::InstallKeyboardDiagram(defaults.game_data_root);
      InstallTitleLogo(defaults.game_data_root);
    }
    gw2::ApplyHudColourSetting();
    gw2::SetHudColourSaver([this](std::string_view key, std::string value) {
      app_context().CallInUIThreadDeferred([this, key = std::string(key), value = std::move(value)] {
        cvars_.Assign(key, value);
        settings_->SaveNow(key, value);
      });
    });
    gw2::pilot_menu::SetSaver([this](std::string_view key, std::string value) {
      app_context().CallInUIThreadDeferred([this, key = std::string(key), value = std::move(value)] {
        cvars_.Assign(key, value);
        settings_->SaveNow(key, value);
      });
    });
    gw2::SetResultsScreenSaver([this](std::string_view key, std::string value) {
      app_context().CallInUIThreadDeferred([this, key = std::string(key), value = std::move(value)] {
        cvars_.Assign(key, value);
        settings_->SaveNow(key, value);
      });
    });
    const bool show = gw2::LauncherWanted(game_ready, gw2::ShowLauncherSetting(*settings_) || NewEngineFailed(),
                                          gw2::ShiftHeld(), gw2::TakeSkipLauncher());
    if (!show || !imgui_drawer()) {
      return defaults;
    }
    if (game_ready) {
      show_launcher_after_runtime_ = true;
      return defaults;
    }
    launcher_open_ = true;
    const std::filesystem::path logs_dir = LogsDirectory(defaults.user_data_root);
    gw2::ShowLauncher(imgui_drawer(),
                      {defaults.game_data_root, defaults.user_data_root, logs_dir, user_data_.outcome,
                       immediate_drawer()},
                      *settings_, {},
                      {.play = [this, resume, defaults] {
                         launcher_open_ = false;
                         app_context().CallInUIThreadDeferred([resume, defaults] {
                           gw2::ApplyDetailedLogging();
                           gw2::InstallKeyboardDiagram(defaults.game_data_root);
                           InstallTitleLogo(defaults.game_data_root);
                           gw2::ApplyHudColourSetting();
                           resume(defaults);
                         });
                       },
                       .restart = [this] { return RestartInNewWindow(); },
                       .quit = [this] {
                         launcher_open_ = false;
                         app_context().CallInUIThreadDeferred([this] { app_context().QuitFromUIThread(); });
                       },
                       .window_handle = [this] { return window() ? window()->GetNativeWindowHandle() : nullptr; },
                       .window_fullscreen = [this] { return window() && window()->IsFullscreen(); },
                       .set_window_fullscreen = [this](bool on) { if (window()) window()->SetFullscreen(on); }});
    return std::nullopt;
  }

  void LaunchModule() override {
    if (!show_launcher_after_runtime_) {
      StartGame();
      return;
    }
    show_launcher_after_runtime_ = false;
    launcher_open_ = true;
    gw2::ShowLauncher(imgui_drawer(),
                      {game_data_root(), user_data_root(), LogsDirectory(user_data_root()), user_data_.outcome,
                       immediate_drawer()},
                      *settings_, {runtime(), immediate_drawer(), &achievements()},
                      {.play = [this] {
                         launcher_open_ = false;
                         gw2::ApplyDetailedLogging();
                         gw2::ApplyHudColourSetting();
                         StartGame();
                       },
                       .restart = [this] { return RestartInNewWindow(); },
                       .quit = [this] {
                         launcher_open_ = false;
                         app_context().CallInUIThreadDeferred([this] { app_context().QuitFromUIThread(); });
                       },
                       .window_handle = [this] { return window() ? window()->GetNativeWindowHandle() : nullptr; },
                       .window_fullscreen = [this] { return window() && window()->IsFullscreen(); },
                       .set_window_fullscreen = [this](bool on) { if (window()) window()->SetFullscreen(on); }});
  }

  void OnPostSetup() override {
    auto* kernel = runtime()->kernel_state();
    const auto* profile = kernel ? kernel->user_profile() : nullptr;
    if (!profile) return;
    gw2::demo::SetFolder(std::filesystem::absolute(user_data_root()) / "demos");
    gw2::benchmark::SetResultsFile(std::filesystem::absolute(user_data_root()) / "benchmark.txt");
    if (auto* graphics = runtime()->graphics_system()) gw2::video_export::SetPresenter(graphics->presenter());
    if (window()) gw2::video_export::SetWindow(window()->GetNativeWindowHandle());
    gw2::custom_modes::SetFolders(rex::filesystem::GetExecutableFolder() / "assets" / "modes",
                                  std::filesystem::absolute(user_data_root()) / "mods");
    gw2::progression::Load(std::filesystem::absolute(user_data_root()) / "progression.toml");
    gw2::live::Install({
        .stats_file = gw2::StatsFilePath(std::filesystem::absolute(user_data_root()), kernel->title_id()),
        .user = {profile->xuid(), profile->name()},
        .bridge = {
            .open_achievements = [this] { app_context().CallInUIThreadDeferred([this] { OpenAchievements(); }); },
            .close_achievements = [this] { app_context().CallInUIThreadDeferred([this] { CloseAchievements(); }); },
        },
    });
  }

  void OnShutdown() override {
    // ReXApp destroys the window before the runtime; the input drivers must detach while it still exists. The
    // runtime's own Shutdown call later finds nothing left to release.
    if (auto* input = runtime() ? runtime()->input_system() : nullptr) {
      gw2::rumble::Shutdown(input);
      input->Shutdown();
    }
    gw2::DetachCheatMenu();
    gw2::DetachWindowHost();
    CloseAchievements();
    REXLOG_INFO("Execution complete: clean exit, uptime {}", gw2::ProcessUptimeText());
  }

  // Window close is a hard exit: the base TerminateTitle would wait on guest threads that are still running guest
  // code. Those threads may still log, so logging is not shut down here.
  void OnClosing(rex::ui::UIEvent&) override {
    REXLOG_INFO("Window closing, hard-exiting process.");
    gw2::DiscardSessionLogBeforeHardExit();
    rex::FlushLogging();
    std::_Exit(0);
  }

  // F7 toggles the same overlay as the game's Achievements item. The overlay is owned here, not by ReXApp.
  std::unique_ptr<rex::ui::ImGuiDialog> CreateAchievementsOverlay() override {
    if (launcher_open_) {
      return nullptr;
    }
    if (achievements_) {
      CloseAchievements();
    } else {
      OpenAchievements();
    }
    return nullptr;
  }

 private:
  // PC PLUS+ under GEOMETRY on the menu logo; any failure keeps the original logo.
  static void InstallTitleLogo(const std::filesystem::path& game_data_root) {
    const gw2::TitleLogoInstall logo = gw2::InstallTitleLogo(game_data_root);
    if (!logo.ready) {
      REXLOG_WARN("Title logo: the original stays ({})", logo.detail);
    } else if (logo.written) {
      REXLOG_INFO("Title logo: wrote {}", gw2::kTitleLogoFile);
    }
  }

  std::filesystem::path LogsDirectory(const std::filesystem::path& user_data) const {
    const std::filesystem::path port_folder = gw2::PortFolder();
    return gw2::LogsFolder(port_folder, user_data, gw2::ActiveLogFile(),
                           port_folder != rex::filesystem::GetExecutableFolder());
  }

  // The cache folder ReXGlue derived from the system root follows the user data root unless it was set explicitly.
  void ChooseUserData(rex::PathConfig& paths, const std::filesystem::path& port_folder) {
    user_data_ = gw2::SelectUserData({port_folder, paths.user_data_root, !REXCVAR_GET(user_data_root).empty()});
    if (user_data_.root == paths.user_data_root) {
      return;
    }
    paths.user_data_root = user_data_.root;
    if (REXCVAR_GET(cache_root).empty()) {
      paths.cache_root = user_data_.root / "cache";
    }
  }

  // The cheat menu exists only once the game starts, so F10 does nothing over the launcher or the installer.
  void StartGame() {
    REXLOG_INFO("Online leaderboards: {}", gw2::online::Describe());
    const int monitor = std::atoi(rex::cvar::GetFlagByName(gw2::kMonitorKey).c_str());
    gw2::StartupWindowInfo startup_window;
    startup_window.fullscreen = window() != nullptr && window()->IsFullscreen();
    const int window_width = std::atoi(rex::cvar::GetFlagByName(gw2::kWindowWidthKey).c_str());
    const int window_height = std::atoi(rex::cvar::GetFlagByName(gw2::kWindowHeightKey).c_str());
    startup_window.selected_width = settings_ ? settings_->GetInt(gw2::kWindowWidthKey, window_width) : window_width;
    startup_window.selected_height = settings_ ? settings_->GetInt(gw2::kWindowHeightKey, window_height) : window_height;
    startup_window.configured_width = window() != nullptr ? int(window()->GetDesiredLogicalWidth()) : window_width;
    startup_window.configured_height = window() != nullptr ? int(window()->GetDesiredLogicalHeight()) : window_height;
    const gw2::WindowSize drawable = gw2::CurrentDrawableSize(window());
    startup_window.output_width = drawable.width;
    startup_window.output_height = drawable.height;
    startup_window.controller = gw2::ControllerSummary();
    gw2::LogStartupDiagnostics(gw2::MonitorForSetting(monitor), monitor, game_data_root(), startup_window);
    InstallCheatMenu();
    ReXApp::LaunchModule();
  }

  void InstallCheatMenu() {
    if (!window() || !imgui_drawer()) {
      return;
    }
    gw2::AttachCheatMenu(window(), imgui_drawer(), [this] { return !achievements_; });
    // Replaces ReXApp's own callback, which the menu's version repeats.
    if (auto* input = static_cast<rex::input::InputSystem*>(runtime()->input_system())) {
      input->SetActiveCallback(gw2::GameInputActive);
    }
  }

  bool CursorUiActive() const {
    return launcher_open_ || gw2::CheatMenuOpen() || achievements_ != nullptr;
  }

  // The new process owns the game, so this one hard-exits like OnClosing, without the subsystem teardown.
  // Deferred, so the launcher has saved its placement first.
  bool RestartInNewWindow() {
    // A benchmark asked for from the launcher goes with the game into the new window.
    if (!gw2::RelaunchSelf(L"--gw2_skip_launcher=true" + gw2::benchmark::RelaunchArgs())) {
      return false;
    }
    app_context().CallInUIThreadDeferred([] {
      REXLOG_INFO("Restarted in a new window; hard-exiting this process.");
      rex::FlushLogging();
      std::_Exit(0);
    });
    return true;
  }

  // In the game, F11 changes the window at once and keeps the choice as the player's Display mode. In the launcher it
  // only toggles the launcher's own fullscreen, which is saved with the launcher placement.
  void ToggleWindowMode() {
    if (launcher_open_) {
      window()->SetFullscreen(!window()->IsFullscreen());
      return;
    }
    const bool fullscreen = !window()->IsFullscreen();
    const std::string value = fullscreen ? "true" : "false";
    window()->SetFullscreen(fullscreen);
    cvars_.Assign(gw2::kFullscreenKey, value);
    settings_->SaveNow(gw2::kFullscreenKey, value);
  }

  void OpenAchievements() {
    if (achievements_ || gw2::CheatMenuOpen() || !runtime() || !runtime()->kernel_state() || !imgui_drawer() ||
        !immediate_drawer()) return;
    achievements_ = std::make_unique<gw2::AchievementsOverlay>(
        imgui_drawer(), immediate_drawer(), runtime(), &achievements(),
        gw2::AchievementsOverlay::Controls{
            .request_close = [this] { app_context().CallInUIThreadDeferred([this] { CloseAchievements(); }); },
            .scroll_axis = [] { return gw2::live::AchievementsScrollAxis(); },
        });
    gw2::live::SetAchievementsModal(true);
  }

  void CloseAchievements() {
    if (!achievements_) return;
    achievements_.reset();
    gw2::live::SetAchievementsModal(false);
  }

  std::unique_ptr<gw2::AchievementsOverlay> achievements_;
  std::filesystem::path shipped_config_;
  gw2::UserDataSelection user_data_;
  gw2::RexCvars cvars_;
  std::unique_ptr<gw2::GameSettings> settings_;
  bool show_launcher_after_runtime_ = false;
  bool launcher_open_ = false;
};
