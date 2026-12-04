// Compatibility: 0.10's rex::system::X_VIDEO_MODE is 0.12's rex::kernel::X_VIDEO_MODE (the same 48-byte layout).
#pragma once
#include <rex/kernel/xboxkrnl.h>
namespace rex::system {
using rex::kernel::X_VIDEO_MODE;
}  // namespace rex::system
