#include "test_pad.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "aim_camera.h"

#if defined(_WIN32)
#include <windows.h>
#endif

REXCVAR_DEFINE_STRING(gw2_test_pad, "", "Test", "Timed pad presses for tests: seconds:button,...");

namespace gw2::test_pad {
namespace {

std::vector<Press> Parse(const std::string& script) {
  static const std::pair<const char*, uint16_t> kNames[] = {
      {"up", 0x0001}, {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008}, {"start", 0x0010}, {"back", 0x0020},
      {"lb", 0x0100}, {"rb", 0x0200}, {"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000}};
  std::vector<Press> presses;
  size_t pos = 0;
  while (pos < script.size()) {
    size_t end = script.find(',', pos);
    if (end == std::string::npos) end = script.size();
    const std::string item = script.substr(pos, end - pos);
    pos = end + 1;
    const size_t colon = item.find(':');
    if (colon == std::string::npos) continue;
    const std::string name = item.substr(colon + 1);
    const double at = std::atof(item.substr(0, colon).c_str());
    if (name == "crash") {  // a deliberate crash, to see the crash report written
      presses.push_back({at, 0, 9});
      continue;
    }
    if (name == "lmb" || name == "lmbup") {
      presses.push_back({at, 0, name == "lmb" ? 2 : 3});
      continue;
    }
    if (name == "rt") {
      presses.push_back({at, 0, 6});
      continue;
    }
    if (name.size() > 2 && (name.starts_with("ls") || name.starts_with("rs")) && name.find('x') != std::string::npos) {
      const size_t x = name.find('x');
      presses.push_back({at, 0, name[0] == 'l' ? 4 : 5, float(std::atof(name.substr(2, x - 2).c_str())),
                         float(std::atof(name.substr(x + 1).c_str()))});
      continue;
    }
    if (name.size() > 1 && name[0] == 'm' && name.find('x') != std::string::npos) {
      const size_t x = name.find('x');
      presses.push_back({at, 0, 1, float(std::atof(name.substr(1, x - 1).c_str())),
                         float(std::atof(name.substr(x + 1).c_str()))});
      continue;
    }
    for (auto& [n, bits] : kNames) {
      if (name == n) presses.push_back({at, bits});
    }
  }
  return presses;
}

}  // namespace

void Service(const std::function<void(const Press&)>& mouse) {
  static const auto start = std::chrono::steady_clock::now();
  static const std::vector<Press> presses = Parse(REXCVAR_GET(gw2_test_pad));
  static size_t next = 0;
  if (next >= presses.size()) return;
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  if (now < presses[next].at) return;
  const Press press = presses[next++];
  REXLOG_INFO("Test pad: {:04X} mouse {} at {:.1f}s", press.buttons, press.mouse, now);
  if (press.mouse == 9) {
#if defined(_WIN32)
    SetErrorMode(SEM_NOGPFAULTERRORBOX);  // no Windows error dialog on anyone's screen, only the report in the log
#endif
    REXLOG_INFO("Test pad: crashing on purpose");
    *static_cast<volatile int*>(nullptr) = 1;
  }
  if (press.mouse == 6) {
    aim::PulseTestTrigger();
  } else if (press.mouse == 4 || press.mouse == 5) {
    static float sticks[4] = {};
    sticks[press.mouse == 4 ? 0 : 2] = press.x;
    sticks[press.mouse == 4 ? 1 : 3] = press.y;
    aim::HoldTestSticks(int16_t(sticks[0]), int16_t(sticks[1]), int16_t(sticks[2]), int16_t(sticks[3]));
  } else if (press.mouse == 0) {
    aim::PulseButtons(press.buttons);
  } else if (mouse) {
    mouse(press);
  }
}

}  // namespace gw2::test_pad
