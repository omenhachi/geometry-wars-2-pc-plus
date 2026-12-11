# Replay-core spike for ReXGlue 0.12 (X1): the game plus the parts of PC Plus that can change a run.
# The full 1.5.1 build is the CMakeLists.txt one folder up, which stays on ReXGlue 0.10.
cmake_minimum_required(VERSION 3.25)
project(geometry_wars_retro_evolved_2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(rexglue 0.12.0 EXACT REQUIRED CONFIG)
rexglue_project(geometry_wars_retro_evolved_2 OUTPUT_DIR generated/default)

set(GW2_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
# The ReXGlue 0.12 source checkout (patches/rexglue-sdk-012 applied), for the header-only libraries the SDK install
# leaves out: toml++ and stb_image. tools/build-experimental.ps1 sets it.
set(GW2_REXGLUE012_SOURCE "" CACHE PATH "ReXGlue 0.12 source checkout")
if(NOT GW2_REXGLUE012_SOURCE)
  message(FATAL_ERROR "Set GW2_REXGLUE012_SOURCE to the ReXGlue 0.12 checkout (tools/build-experimental.ps1 does)")
endif()
# The launcher library's headers (launcher_settings.h includes them), from a 1.5.x build. The core uses no launcher.
set(GW2_TRG_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../../release-1.5/build-release/trg-launcher-patched/include")
# GW2_REPLAY_CORE=ON builds the X1 replay core (in-step baseline): the game plus only the files that can change a run.
# Otherwise this is the E1 build: every 1.5.1 file that does not need the launcher, updater or old UI classes, unchanged.
option(GW2_REPLAY_CORE "Build the X1 replay core" OFF)
if(GW2_REPLAY_CORE)
  set(GW2CORE_HOST_SOURCES
      src/core_hooks.cpp src/core_stubs.cpp src/core_bot.cpp src/compat/compat.cpp
      ${GW2_SRC}/demo.cpp ${GW2_SRC}/demo_file.cpp ${GW2_SRC}/benchmark.cpp ${GW2_SRC}/effect_random.cpp
      ${GW2_SRC}/frame_limiter.cpp ${GW2_SRC}/frame_wait.cpp ${GW2_SRC}/visual_interpolation.cpp ${GW2_SRC}/run_stats.cpp
      ${GW2_SRC}/run_stats_hooks.cpp ${GW2_SRC}/cheats.cpp ${GW2_SRC}/custom_mode_rules.cpp ${GW2_SRC}/demo_library.cpp)
else()
  set(GW2CORE_HOST_SOURCES src/e1_stubs.cpp src/compat/compat.cpp src/compat/ui_compat.cpp src/sdk_settings.cpp src/guest_functions_012.cpp src/window_host_012.cpp src/launcher_fonts_012.cpp src/achievements_panel_012.cpp
      src/gpu_fence_wait_012.cpp)
  foreach(_file
      diagnostics.cpp
      input_summary.cpp
      system_info.cpp
      profile_fix.cpp
      live_fix.cpp
      aim_camera.cpp
      camera_view.cpp
      aspect_render.cpp
      keyboard_prompts.cpp
      title_logo.cpp
      hud_colour.cpp
      hud_colour_hooks.cpp
      replays_menu.cpp
      custom_modes_menu.cpp
      deadline_rank.cpp
      deadline_rank_hooks.cpp
      run_stats.cpp
      run_stats_hooks.cpp
      results_panel.cpp
      demo.cpp
      custom_modes.cpp
      ironman.cpp
      benchmark.cpp
      mode_builder.cpp
      master_page.cpp
      main_menu_panels.cpp
      custom_mode_rules.cpp
      progression_rules.cpp
      progression.cpp
      progression_overlay.cpp
      pilot_menu.cpp
      ship_colour.cpp
      demo_file.cpp
      demo_library.cpp
      effect_random.cpp
      online_board.cpp
      cheat_hooks.cpp
      cheat_menu.cpp
      cheats.cpp
      bloom_fix.cpp
      crash_report.cpp
      player_rumble_hooks.cpp
      rumble.cpp
      king_rumble_hooks.cpp
      gravity_well_hooks.cpp
      gate_rumble_hooks.cpp
      crt_native.cpp
      graphics_adapters.cpp
      imgui_gamepad.cpp
      live_stats.cpp
      local_stats.cpp
      main_menu_exit_game.cpp
      game_files.cpp
      stfs.cpp
      frame_counter.cpp
      frame_limiter.cpp
      frame_wait.cpp
      launcher_cvars.cpp
      engine_choice.cpp
      video_export_job.cpp
      launcher_platform.cpp
      launcher_platform_win32.cpp
      updater/json.cpp
      updater/sha256.cpp
      updater/update_paths.cpp
      online_leaderboard.cpp
      test_pad.cpp
      replays_board.cpp
      launcher_options.cpp
      launcher_settings.cpp
      log_path.cpp
      user_data.cpp
      visual_interpolation.cpp
  )
    list(APPEND GW2CORE_HOST_SOURCES "${GW2_SRC}/${_file}")
  endforeach()
  # ReXGlue 0.12 exports the hybrid-GPU hints itself, so this file's copies are renamed out of the way.
  set_source_files_properties("${GW2_SRC}/launcher_platform_win32.cpp" PROPERTIES COMPILE_DEFINITIONS
      "NvOptimusEnablement=gw2_unused_NvOptimusEnablement;AmdPowerXpressRequestHighPerformance=gw2_unused_AmdPowerXpress")
  # The launcher's settings store (launcher_settings.cpp reads settings.toml through it), from the patched launcher.
  list(APPEND GW2CORE_HOST_SOURCES "${GW2_TRG_INCLUDE}/../src/settings.cpp" "${GW2_TRG_INCLUDE}/../src/platform.cpp")
endif()
set(GW2CORE_DEFINITIONS $<$<BOOL:${GW2_REPLAY_CORE}>:GW2_REPLAY_CORE> GW2_PORT_VERSION="2.0.1" GW2_BUILD_CONFIG="$<CONFIG>" _CRT_SECURE_NO_WARNINGS)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(gw2core_common OBJECT ${GW2CORE_HOST_SOURCES})
rexglue_setup_host_library(gw2core_common)
target_include_directories(gw2core_common BEFORE PRIVATE src/compat src "${GW2_SRC}" "${GW2_TRG_INCLUDE}" "${GW2_REXGLUE012_SOURCE}/thirdparty/tomlplusplus/include" "${GW2_REXGLUE012_SOURCE}/thirdparty/stb")
target_compile_definitions(gw2core_common PRIVATE ${GW2CORE_DEFINITIONS})

if (WIN32)
  add_executable(geometry_wars_retro_evolved_2 WIN32 src/main.cpp)
else ()
  add_executable(geometry_wars_retro_evolved_2 src/main.cpp)
endif ()
rexglue_setup_target(geometry_wars_retro_evolved_2)
target_include_directories(geometry_wars_retro_evolved_2 BEFORE PRIVATE src/compat src "${GW2_SRC}" "${GW2_TRG_INCLUDE}" "${GW2_REXGLUE012_SOURCE}/thirdparty/tomlplusplus/include" "${GW2_REXGLUE012_SOURCE}/thirdparty/stb")
target_compile_definitions(geometry_wars_retro_evolved_2 PRIVATE ${GW2CORE_DEFINITIONS})
target_link_libraries(geometry_wars_retro_evolved_2 PRIVATE gw2core_common)
target_link_options(geometry_wars_retro_evolved_2 PRIVATE "LINKER:/errorlimit:0")
if(NOT GW2_REPLAY_CORE)
  find_library(GW2_SDL3_LIB SDL3 PATHS "${rexglue_DIR}/../.." REQUIRED NO_DEFAULT_PATH)
  target_link_libraries(geometry_wars_retro_evolved_2 PRIVATE "${GW2_SDL3_LIB}" bcrypt winhttp dxgi dwmapi shcore synchronization)
endif()
if(NOT GW2_REPLAY_CORE)
  # Beside the exe, as the packaged Experimental folder has them: the shipped defaults (0.12 names) and the built-in modes.
  add_custom_command(TARGET geometry_wars_retro_evolved_2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/config/geometry_wars_retro_evolved_2.toml"
            "$<TARGET_FILE_DIR:geometry_wars_retro_evolved_2>/geometry_wars_retro_evolved_2.toml"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${GW2_SRC}/../assets/modes"
            "$<TARGET_FILE_DIR:geometry_wars_retro_evolved_2>/assets/modes")
endif()
