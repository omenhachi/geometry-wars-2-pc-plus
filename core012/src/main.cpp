// Geometry Wars: Retro Evolved 2 PC Plus on ReXGlue 0.12 (Experimental). The 0.10 build's launcher stays the front door;
// this app starts the game straight away, with the PC Plus files the 0.10 build uses, taken unchanged.
//
// Run it with --title.game_root=<game files>. --gw2_benchmark=<replay> plays a replay and says in the log whether it
// stayed in step; <exe folder>/user_data/benchmark.txt has the timing. (GW2_REPLAY_CORE=ON builds the X1 replay core.)
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <rex/app/title_app.h>
#include <rex/cvar.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging.h>
#include <rex/platform/file.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/ui/imgui_drawer.h>

#include "benchmark.h"
#include "custom_modes_menu.h"
#include "frame_counter.h"
#include "main_menu_panels.h"
#include "master_page.h"
#include "pilot_menu.h"
#include "progression_overlay.h"
#include "replays_menu.h"
#include "results_panel.h"
#include "custom_modes.h"
#include "engine_choice.h"
#include "video_export_job.h"
#include "launcher_platform.h"
#include "launcher_cvars.h"
#include "launcher_settings.h"
#include "live_fix.h"
#include "local_stats.h"
#include "online_leaderboard.h"
#include "progression.h"
#include "sdk_settings.h"
#include "aim_camera.h"
#include "cheat_menu.h"
#include "launcher.h"
#include <rex/ui/window_listener.h>
#include "window_host.h"
#include "window_host_012.h"
#include "demo.h"
#include "hud_colour_hooks.h"
#include "rumble.h"
#include "achievements_panel_012.h"
#include <rex/input/input_system.h>
#include "paths_012.h"
#include "title_logo.h"
#include "generated/default/geometry_wars_retro_evolved_2_init.h"

#if !defined(GW2_REPLAY_CORE)
REXCVAR_DEFINE_STRING(gw2_user_data, "", "Launcher",
                      "The PC Plus save to use, when the launcher's is not the user_data folder beside it");
#endif

namespace {
// The SDK's one profile and the game's title id, the same in ReXGlue 0.10 and 0.12 (xam/user_profile.cpp), so the
// local scores of a copied save are recognised as this player's.
constexpr uint64_t kProfileXuid = 0xB13EBABEBABEBABEull;
constexpr char kProfileName[] = "User";
constexpr uint32_t kTitleId = 0x584108FF;

#if !defined(GW2_REPLAY_CORE)
// The one PC Plus save both engines use: <PC Plus>\user_data, unless the launcher names another (--gw2_user_data, when
// its own save is somewhere else this run).
std::filesystem::path SaveFolder() {
  const std::string named = REXCVAR_GET(gw2_user_data);
  return named.empty() ? gw2::experimental::MainUserData() : std::filesystem::path(named);
}
#endif
}  // namespace

class Gw2CoreApp : public rex::app::TitleApp {
 public:
  Gw2CoreApp() : TitleApp("geometry_wars_retro_evolved_2", kPPCImageConfig) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    // As config/geometry_wars_retro_evolved_2.toml does for the 0.10 build: the full (purchased) game, not the trial.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "kernel.license_mask", "1"));
#if !defined(GW2_REPLAY_CORE)
    // 2.0: one save for both engines, PC Plus's user_data (locked, so no file can point it elsewhere), in 1.5.1's
    // layout. The shader cache is this engine's own (cache-2.0), kept apart from the Classic engine's cache.
    const std::filesystem::path user_data = SaveFolder();
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kLock, "app.user_root", user_data.string()));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "app.cache_root", (user_data / "cache-2.0").string()));
    // Logs beside the Classic engine's (<PC Plus>\logs), named apart (pcplus-2.0_NNN.log), the oldest dropped past 64 MB.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "app.log_root",
                                  (gw2::experimental::MainFolder() / "logs").string()));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "log.file_name", "pcplus-2.0"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "log.folder_budget", "67108864"));
    // The game files the main game installed; --title.game_root still wins.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "title.game_root",
                                  gw2::experimental::GameFolder().string()));
#endif
#if !defined(GW2_REPLAY_CORE)
    gw2::ApplySdkSettings(settings, rex::cvar::TakeOtherConfigValues());
    settings_ = &settings;  // the app's own registry, which outlives the title
#endif
    return TitleApp::OnConfigure(settings);
  }

#if !defined(GW2_REPLAY_CORE)
  // The UI is up: the PC Plus overlays, in 1.5.1's order (its OnCreateDialogs).
  rex::Result<void> OnInit() override {
    gw2::AttachWindowHost012(GetUI(), GetInput(), *settings_);
    InstallSavers();
    // PC PLUS+ on the title logo, read only: the stamped copy 1.5.1 left in the game folder, used when it is current.
    if (auto root = settings_->Find("title.game_root"); root && *root) {
      const gw2::TitleLogoInstall logo = gw2::InstallTitleLogo(std::filesystem::path((*root)->GetText()), false);
      if (logo.ready) REXLOG_INFO("Title logo: PC PLUS+ stamped copy in use");
      else REXLOG_INFO("Title logo: the game's own ({})", logo.detail);
    }
    // The SDK's developer overlays (F3 debug, ` console, F4 settings) and its F7 achievements hotkey are not for players:
    // PC Plus opens achievements from the game's own menu, with the game's input held, as 1.5.1 does.
    for (const char* bind : {"ui.bind.debug", "ui.bind.console", "ui.bind.settings", "ui.bind.achievements"}) {
      if (!settings_->SetText(rex::SettingLayer::kTitle, bind, "")) REXLOG_WARN("Could not clear {}", bind);
    }
    input_compat_ = std::make_unique<rex::input::InputSystem>(GetInput());
    gw2::LoadLauncherFonts(&GetUI().GetFonts(), 1.0f);  // DPI scaling: to check on a high-DPI display
    drawer_ = std::make_unique<rex::ui::ImGuiDrawer>(GetUI());
    rex::ui::ImGuiDrawer* drawer = drawer_.get();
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
    gw2::AttachCheatMenu(&rex::ui::Window::Game(), drawer, [] { return true; });
    return TitleApp::OnInit();
  }
#endif

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
#if !defined(GW2_REPLAY_CORE)
    gw2::InstallCrashReports();  // the log file is open by now (ActiveLogFile, e1_stubs.cpp)
    // Watch replays makes videos with the Classic engine beside this one (in a hidden copy, on a work folder of its own).
    // Run from a build folder there is none beside it, so Watch replays offers no videos.
    gw2::video_export::job::SetExporter(gw2::experimental::Packaged()
                                            ? gw2::experimental::MainFolder() / "geometry_wars_retro_evolved_2.exe"
                                            : gw2::experimental::OwnUserData() / "no-classic-engine-here.exe");
#endif
    rex::system::SetKernelMemory(title.GetGuestHeap(), title.GetMembase());
    rex::system::SetTitleRuntime(&title);
    title_ = &title;
    GetUI().PostTask([this] { gw2::InstallAchievementToast(GetUI(), *title_); });
    const std::filesystem::path user_data = SaveFolder();
    std::error_code error;
    std::filesystem::create_directories(user_data / "demos", error);
    gw2::demo::SetFolder(user_data / "demos");
    gw2::benchmark::SetResultsFile(user_data / "benchmark.txt");
#if !defined(GW2_REPLAY_CORE)
    // As 1.5.1's OnPostSetup.
    // The example modes: the main game's when packaged (one copy in the zip), else the ones beside this exe.
    gw2::custom_modes::SetFolders(gw2::experimental::MainFolder() / "assets" / "modes", user_data / "mods", {});
    gw2::progression::Load(user_data / "progression.toml");
    // The game's Achievements row opens the PC Plus achievements panel (achievements_panel_012.cpp); B closes it, and
    // the game sees no input meanwhile, as in 1.5.1.
    gw2::live::Install({.stats_file = gw2::StatsFilePath(user_data, kTitleId),
                        .user = {kProfileXuid, kProfileName},
                        .bridge = {.open_achievements = [this] { ShowAchievements(true); },
                                   .close_achievements = [this] { ShowAchievements(false); }}});
    // Online as the one PC Plus player (live::Install configured the token, made when there is none), with each score
    // marked as this engine's, so the server can tell the engines' runs apart.
    gw2::online::SetBuild("rexglue-0.12");
#endif
    REXLOG_INFO("PC Plus 2.0 (ReXGlue 0.12): user data in {}, saves in {}", user_data.string(),
                rex::GetPathSettings().user_root.Get().string());
    return TitleApp::OnTitleLaunch(title);
  }

 private:
#if !defined(GW2_REPLAY_CORE)
  void ShowAchievements(bool visible) {
    GetUI().PostTask([this, visible] {
      if (visible && gw2::CheatMenuOpen()) return;
      if (!title_) return;
      gw2::ShowAchievementsPanel(GetUI(), *title_, visible, [this] { ShowAchievements(false); });
      gw2::live::SetAchievementsModal(visible);
    });
  }

  // As 1.5.1's savers, into the one settings file both engines and the launcher read.
  void InstallSavers() {
    player_settings_ = std::make_unique<gw2::GameSettings>(cvars_,
                                                           gw2::LauncherSettingsPath(SaveFolder()),
                                                           rex::platform::GetExecutableFolder() /
                                                               "geometry_wars_retro_evolved_2.toml");
    player_settings_->Capture();
    gw2::ApplyHudColourSetting();
    auto saver = [this](std::string_view key, std::string value) {
      GetUI().PostTask([this, key = std::string(key), value = std::move(value)] {
        cvars_.Assign(key, value);
        player_settings_->SaveNow(key, value);
      });
    };
    gw2::SetHudColourSaver(saver);
    gw2::pilot_menu::SetSaver(saver);
    gw2::SetResultsScreenSaver(saver);
  }

  // As 1.5.1's OnShutdown: motors left running would keep buzzing after the game closes.
  void OnShutdown() override {
#if !defined(GW2_REPLAY_CORE)
    gw2::engine_choice::ClearStarting(SaveFolder());  // closed cleanly (even before its menu): it started
#endif
    if (input_compat_) gw2::rumble::Shutdown(input_compat_.get());
    gw2::DetachCheatMenu();
    TitleApp::OnShutdown();
  }

  std::unique_ptr<rex::input::InputSystem> input_compat_;
  rex::kernel::TitleRuntime* title_ = nullptr;
  gw2::RexCvars cvars_;
  std::unique_ptr<gw2::GameSettings> player_settings_;
#endif
  std::unique_ptr<rex::ui::ImGuiDrawer> drawer_;
  rex::SettingsRegistry* settings_ = nullptr;
};

namespace {
int CoreMain(Gw2CoreApp& app, const rex::CLIArgList& args) {
  // Our own --gw2_* options are compat cvars (compat/rex/cvar.h); 0.12 gets the rest.
  const std::vector<std::string> all(args.GetAll().begin(), args.GetAll().end());
  const std::vector<std::string> rest = rex::cvar::TakeCommandLine(all);
#if !defined(GW2_REPLAY_CORE)
  // The shipped defaults, then the player's settings, so the command line wins, as in 1.5.1. Read as it is: the
  // launcher (the Classic engine's exe) tidies the file, and only one engine runs at a time.
  // One engine at a time on the save, before its settings are read; a launcher handing over has let go already.
  if (!gw2::engine_choice::TakeLock(SaveFolder(), 10000)) {
    gw2::engine_choice::ClearStarting(SaveFolder());  // the other engine runs: not a failed start
    gw2::ShowAlreadyRunning();
    return 1;
  }
  gw2::engine_choice::SetUserData(SaveFolder());
  rex::cvar::LoadConfig(rex::platform::GetExecutableFolder() / "geometry_wars_retro_evolved_2.toml");
  rex::cvar::LoadConfig(gw2::LauncherSettingsPath(SaveFolder()));
  rex::cvar::TakeCommandLine(all);
#endif
  const rex::CLIArgList sdk_args = rex::CLIArgList::Parse(rest);
  if (app.Init(sdk_args)) {
    if (app.LaunchTitle()) {
      app.Run();
    }
  }
  return app.Shutdown();
}
}  // namespace

REX_TITLE_APP_MAIN(Gw2CoreApp, CoreMain)
