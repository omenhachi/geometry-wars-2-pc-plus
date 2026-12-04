// Compatibility: 0.10's kernel_memory() gave one Memory object that allocated, translated addresses and found heaps.
// In 0.12 those are the TitleRuntime's GetGuestHeap() (allocation; the GuestAddressSpace behind it finds heaps) and
// GetMembase() (translation). The app hands both over when the title launches (compat.cpp).
#pragma once
#include <rex/kernel/heap.h>
#include <rex/memory/mapped_ptr.h>

namespace rex::memory {
using BaseHeap = rex::kernel::BaseHeap;
using HeapAllocationInfo = rex::kernel::HeapAllocation;
using rex::kernel::kMemoryAllocationCommit;
}  // namespace rex::memory

namespace rex::system {

class CompatMemory {
 public:
  CompatMemory(rex::kernel::ISystemHeap& heap, rex::memory::GuestMembase membase) : heap_(heap), membase_(membase) {}
  u32 SystemHeapAlloc(u32 size, u32 alignment = 0x20, u32 flags = rex::kernel::kSystemHeapDefault) {
    return heap_.SystemHeapAlloc(size, alignment, flags);
  }
  void SystemHeapFree(u32 address) { heap_.SystemHeapFree(address); }
  template <typename T = u8*>
  T TranslateVirtual(u32 address) const {
    return rex::memory::GuestPtr<T>(membase_.GetBase(), address);
  }
  // The host address the GPU's command processor stores a physical address's word at (null when unknown).
  template <typename T = u8*>
  T TranslatePhysical(u32 address) const {
    auto* space = dynamic_cast<rex::kernel::GuestAddressSpace*>(&heap_);
    return space ? space->TranslatePhysical<T>(address) : nullptr;
  }
  rex::kernel::BaseHeap* LookupHeap(u32 address) {
    auto* space = dynamic_cast<rex::kernel::GuestAddressSpace*>(&heap_);
    return space ? space->LookupHeap(address) : nullptr;
  }

 private:
  rex::kernel::ISystemHeap& heap_;
  rex::memory::GuestMembase membase_;
};

CompatMemory* kernel_memory();
void SetKernelMemory(rex::kernel::ISystemHeap& heap, rex::memory::GuestMembase membase);

}  // namespace rex::system
