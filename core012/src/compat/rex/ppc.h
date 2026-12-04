// Compatibility: 0.10's <rex/ppc.h> for the PC Plus files that wrap a kernel import (mouse aim wraps XamInputGetState,
// the online client XamUserGetName).
//
// Such a file defines the import's symbol itself (REX_HOOK_RAW(__imp__Name)), so the recompiled code calls it, and in
// 0.10 called the SDK's body through HostToGuestFunction<Name_entry>. 0.12 keeps the bodies private, but its kernel
// module still exports each import under its symbol, so HostToGuestFunction calls that export instead.
#pragma once

#include <rex/input/input.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/context.h>
#include <rex/types.h>

namespace rex {
template <typename T>
using ppc_ptr_t = rex::memory::MappedPtr<T>;
using mapped_string = rex::memory::MappedPtr<char>;
}  // namespace rex

// The SDK entries the PC Plus files name, declared as they declare them.
namespace rex::kernel::xam {
u32 XamInputGetState_entry(u32 user_index, u32 flags, ppc_ptr_t<rex::input::X_INPUT_STATE> input_state);
u32 XamUserGetName_entry(u32 user_index, mapped_string buffer, u32 buffer_len);
}  // namespace rex::kernel::xam

namespace rex::compat {
// Calls the kernel module's export of an import symbol, such as "__imp__XamInputGetState", with the guest's registers.
void CallKernelExport(const char* symbol, PPCContext& ctx, u8* base);

template <auto Entry>
inline constexpr const char* kKernelExport = nullptr;
template <>
inline constexpr const char* kKernelExport<&rex::kernel::xam::XamInputGetState_entry> = "__imp__XamInputGetState";
template <>
inline constexpr const char* kKernelExport<&rex::kernel::xam::XamUserGetName_entry> = "__imp__XamUserGetName";
}  // namespace rex::compat

namespace rex::ppc {
template <auto Entry>
void HostToGuestFunction(PPCContext& ctx, u8* base) {
  static_assert(rex::compat::kKernelExport<Entry> != nullptr, "no kernel export known for this SDK entry");
  rex::compat::CallKernelExport(rex::compat::kKernelExport<Entry>, ctx, base);
}
}  // namespace rex::ppc
