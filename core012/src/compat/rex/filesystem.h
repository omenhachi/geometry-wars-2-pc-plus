// Compatibility (replay-core spike): rex::filesystem::GetExecutableFolder is rex::platform's in 0.12.
#pragma once
#include <rex/platform/file.h>
namespace rex::filesystem {
using rex::platform::GetExecutableFolder;
}
