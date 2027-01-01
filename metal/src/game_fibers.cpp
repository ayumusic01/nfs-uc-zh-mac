// Guest SEH / fiber context-switch support for NFS Undercover.
//
// NFSUC's runtime performs non-local context switches (Xbox 360 setjmp/longjmp
// style) through sub_82D335D0: it restores a saved guest context (r1, LR, CR,
// FPR, VMX) from a context block and transfers control to the saved LR without
// returning to its caller. ReXGlue 0.16.1's RtlUnwind / __C_specific_handler
// are stubs, so a plain return from sub_82D335D0 leaves the surrounding
// recompiled C++ frames with a corrupted PPCContext.
//
// We turn that transfer into a host C++ exception caught at the outermost
// guest entry frame for the thread. All intermediate recompiled frames are
// unwound normally, and the target guest function is entered with the restored
// context. Any further context switches are handled by the same loop.

#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <execinfo.h>
#include <map>
#include <memory>

#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ppc/call.h>
#include <rex/ppc/recompiled_code.h>

#include "generated/default/nfsuc_pch.h"

namespace rex::kernel {
FunctionDispatcher* GetFunctionDispatcher(TitleRuntime&);
}

static double FiberSeconds() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration<double>(steady_clock::now() - start).count();
}

struct GuestContextSwitch {
  std::unique_ptr<PPCContext> ctx;
  u8* base;
};

// Called from generated code inside a guest function that contains a context
// restore target. Re-throws the current exception, restores the guest registers
// when it is a non-local context switch, and returns true so the caller can
// resume at the target label without losing its host callers.
bool RestoreGuestContextSwitch(PPCContext& ctx) {
  try {
    throw;
  } catch (GuestContextSwitch& sw) {
    ctx = *sw.ctx;
    if (std::getenv("NFSUC_TRACE_FIBER")) {
      std::fprintf(stderr, "[%8.3f] NFSUC local context restore -> lr=0x%08X r1=%08X r3=%08X\n",
                   FiberSeconds(), static_cast<u32>(ctx.lr), ctx.r1.u32, ctx.r3.u32);
    }
    return true;
  } catch (...) {
    return false;
  }
}

void ThrowGuestContextSwitch(PPCContext& ctx, u8* base) {
  static int s_switch_count = 0;
  const int index = ++s_switch_count;
  if (std::getenv("NFSUC_TRACE_FIBER")) {
    std::fprintf(stderr, "[%8.3f] NFSUC context switch #%d\n", FiberSeconds(), index);
  }
  if (std::getenv("NFSUC_TRACE_STACK") && index <= 3) {
    void* frames[64];
    const int n = backtrace(frames, 64);
    std::fprintf(stderr, "[%8.3f] NFSUC context switch host stack (#%d):\n", FiberSeconds(), index);
    for (int i = 0; i < n && i < 30; ++i) {
      Dl_info fi{};
      if (dladdr(frames[i], &fi) && fi.dli_sname) {
        std::fprintf(stderr, "  [%2d] %s+%zu\n", i, fi.dli_sname,
                     reinterpret_cast<uintptr_t>(frames[i]) -
                         reinterpret_cast<uintptr_t>(fi.dli_saddr));
      }
    }
  }
  throw GuestContextSwitch{std::make_unique<PPCContext>(ctx), base};
}

static std::map<u32, PPCFunc*> g_fiber_entries;

// Mid-function SEH catch targets emitted by the XEX are not function starts,
// so ReXGlue's function table has no entry for them.
extern "C" void sub_82AC8730_resume_82AC8784(PPCContext&, u8*);

static PPCFunc* ResolveFiberTarget(u32 target) {
  if (target == 0x82AC8784u) return &sub_82AC8730_resume_82AC8784;
  return rex::ppc::ResolveFunction(target);
}

static void RunFiber(PPCContext& ctx, u8* base, u32 entry_addr) {
  PPCFunc* fn = g_fiber_entries.at(entry_addr);
  for (;;) {
    try {
      fn(ctx, base);
      return;
    } catch (GuestContextSwitch& sw) {
      ctx = *sw.ctx;
      const u32 target = static_cast<u32>(ctx.lr);
      fn = ResolveFiberTarget(target);
      if (!fn) {
        std::fprintf(stderr, "NFSUC fiber target 0x%08X is unresolved\n", target);
        std::abort();
      }
      ctx.lr = rex::ppc::kHostReturnAddress;
      if (std::getenv("NFSUC_TRACE_FIBER")) {
        std::fprintf(stderr, "[%8.3f] NFSUC fiber switch -> 0x%08X r1=%08X r3=%08X\n",
                     FiberSeconds(), target, ctx.r1.u32, ctx.r3.u32);
      }
    }
    if (std::getenv("NFSUC_TRACE_FIBER")) {
      std::fprintf(stderr, "[%8.3f] NFSUC fiber resume returned for 0x%08X r3=%08X\n",
                   FiberSeconds(), entry_addr, ctx.r3.u32);
    }
    return;
  }
}

#define DEFINE_FIBER_TRAMPOLINE(name, addr)             \
  static void FiberEntry_##name(PPCContext& ctx, u8* base) { \
    RunFiber(ctx, base, addr);                          \
  }

static constexpr u32 kXexEntry = 0x82D5DB70u;
DEFINE_FIBER_TRAMPOLINE(Main, kXexEntry)

static rex::kernel::FunctionDispatcher* g_dispatcher = nullptr;

#define DEFINE_DYNAMIC_TRAMPOLINE(n)                              \
  static u32 g_dynamic_addr_##n = 0;                              \
  static void DynamicFiberEntry_##n(PPCContext& ctx, u8* base) {  \
    RunFiber(ctx, base, g_dynamic_addr_##n);                      \
  }

DEFINE_DYNAMIC_TRAMPOLINE(0)
DEFINE_DYNAMIC_TRAMPOLINE(1)
DEFINE_DYNAMIC_TRAMPOLINE(2)
DEFINE_DYNAMIC_TRAMPOLINE(3)
DEFINE_DYNAMIC_TRAMPOLINE(4)
DEFINE_DYNAMIC_TRAMPOLINE(5)
DEFINE_DYNAMIC_TRAMPOLINE(6)
DEFINE_DYNAMIC_TRAMPOLINE(7)
DEFINE_DYNAMIC_TRAMPOLINE(8)
DEFINE_DYNAMIC_TRAMPOLINE(9)
DEFINE_DYNAMIC_TRAMPOLINE(10)
DEFINE_DYNAMIC_TRAMPOLINE(11)
DEFINE_DYNAMIC_TRAMPOLINE(12)
DEFINE_DYNAMIC_TRAMPOLINE(13)
DEFINE_DYNAMIC_TRAMPOLINE(14)
DEFINE_DYNAMIC_TRAMPOLINE(15)

struct DynamicSlot {
  u32* addr;
  PPCFunc* func;
};
static constexpr DynamicSlot kDynamicSlots[] = {
    {&g_dynamic_addr_0, &DynamicFiberEntry_0},
    {&g_dynamic_addr_1, &DynamicFiberEntry_1},
    {&g_dynamic_addr_2, &DynamicFiberEntry_2},
    {&g_dynamic_addr_3, &DynamicFiberEntry_3},
    {&g_dynamic_addr_4, &DynamicFiberEntry_4},
    {&g_dynamic_addr_5, &DynamicFiberEntry_5},
    {&g_dynamic_addr_6, &DynamicFiberEntry_6},
    {&g_dynamic_addr_7, &DynamicFiberEntry_7},
    {&g_dynamic_addr_8, &DynamicFiberEntry_8},
    {&g_dynamic_addr_9, &DynamicFiberEntry_9},
    {&g_dynamic_addr_10, &DynamicFiberEntry_10},
    {&g_dynamic_addr_11, &DynamicFiberEntry_11},
    {&g_dynamic_addr_12, &DynamicFiberEntry_12},
    {&g_dynamic_addr_13, &DynamicFiberEntry_13},
    {&g_dynamic_addr_14, &DynamicFiberEntry_14},
    {&g_dynamic_addr_15, &DynamicFiberEntry_15},
};

void InstallGuestFiberEntry(u32 entry_addr) {
  if (!g_dispatcher || !entry_addr || g_fiber_entries.count(entry_addr)) return;
  PPCFunc* original = g_dispatcher->GetFunction(entry_addr);
  if (!original) return;
  for (const auto& slot : kDynamicSlots) {
    if (*slot.addr == 0 || *slot.addr == entry_addr) {
      *slot.addr = entry_addr;
      g_fiber_entries[entry_addr] = original;
      g_dispatcher->SetFunction(entry_addr, slot.func);
      if (std::getenv("NFSUC_TRACE_FIBER")) {
        std::fprintf(stderr, "NFSUC fiber wrapped entry 0x%08X\n", entry_addr);
      }
      return;
    }
  }
  std::fprintf(stderr, "NFSUC fiber entry pool exhausted for 0x%08X\n", entry_addr);
}

void InstallGuestFiberHooks(rex::kernel::TitleRuntime& title) {
  auto* dispatcher = rex::kernel::GetFunctionDispatcher(title);
  if (!dispatcher) return;
  g_dispatcher = dispatcher;
  PPCFunc* original = dispatcher->GetFunction(kXexEntry);
  if (!original) return;
  g_fiber_entries[kXexEntry] = original;
  dispatcher->SetFunction(kXexEntry, &FiberEntry_Main);
}
