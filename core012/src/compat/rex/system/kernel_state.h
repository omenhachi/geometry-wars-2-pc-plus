// Compatibility: 0.10's kernel_state(), for the parts PC Plus uses: the guest heap (xmemory.h) and the function
// dispatcher, which 0.12 keeps on the executable's module (found through the title's module registry and objects).
#pragma once
#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/title_runtime.h>
#include <rex/system/xmemory.h>

namespace rex::system {

class CompatKernelState {
 public:
  // The executable's dispatcher, or null before the title has loaded it.
  rex::kernel::FunctionDispatcher* function_dispatcher();
};

// Null until the app hands over the title (SetTitleRuntime), as 0.10's was before the kernel started.
CompatKernelState* kernel_state();
void SetTitleRuntime(rex::kernel::TitleRuntime* title);

}  // namespace rex::system
