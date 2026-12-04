// Compatibility (replay-core spike): ReXGlue 0.10's <rex/hook.h> is <rex/ppc/hook.h> in 0.12.
#pragma once
#include <rex/ppc/hook.h>

namespace rex {
// From ReXGlue 0.10's <rex/hook.h>, which 0.12 dropped: a side call's own registers, sharing only the stack, the TOC
// pointer and the rounding mode with the hook that makes it.
struct CallFrame {
  PPCContext ctx;
  PPCContext& parent_;

  explicit CallFrame(PPCContext& parent) : parent_(parent) {
    ctx.r1 = parent.r1;
    ctx.r13 = parent.r13;
    ctx.fpscr = parent.fpscr;
  }
  ~CallFrame() { parent_.fpscr = ctx.fpscr; }
  operator PPCContext&() { return ctx; }
  CallFrame(const CallFrame&) = delete;
  CallFrame& operator=(const CallFrame&) = delete;
};
}  // namespace rex
