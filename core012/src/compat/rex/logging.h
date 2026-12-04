// Compatibility (replay-core spike): REXLOG_* live in <rex/logging/log_category.h> in 0.12.
#pragma once
#include <rex/logging/log_category.h>

namespace rex {
inline void FlushLogging() { ::rex::log::Flush(); }
}  // namespace rex
