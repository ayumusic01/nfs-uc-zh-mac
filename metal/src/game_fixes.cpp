// NFS Undercover (45410876) native compatibility hooks.
// ReXGlue kernel does not implement two X_FILE_INFORMATION_CLASS queries that
// NFSUC's GOD/XContent file reader uses; returning the expected results keeps
// the game's file-system initialization from dereferencing an uninitialized query buffer.

#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach-o/dyld.h>
#include <mach/mach_time.h>
#include <map>
#include <string>

#include "generated/default/nfsuc_pch.h"

extern "C" void __imp__sub_82D6B648(PPCContext&, u8*);
extern "C" void __imp__sub_82D6AA58(PPCContext&, u8*);

extern "C" void sub_82D6B648(PPCContext& ctx, u8* base) {
  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    const u32 s = REX_LOAD_U32(0x83111AB8);
    const u32 vt = s ? REX_LOAD_U32(s) : 0;
    const u32 fn = vt ? REX_LOAD_U32(vt + 32) : 0;
    std::fprintf(stderr, "NFSUC sub_82D6B648 r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X vt=%08X fn32=%08X\n",
                 ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, vt, fn);
  }
  __imp__sub_82D6B648(ctx, base);
}

extern "C" void sub_82D6AA58(PPCContext& ctx, u8* base) {
  __imp__sub_82D6AA58(ctx, base);
  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    std::fprintf(stderr, "NFSUC sub_82D6AA58 ret=%08X\n", ctx.r3.u32);
  }
}

extern "C" void __imp__sub_82D5C4B8(PPCContext&, u8*);
extern "C" void __imp__sub_82D67B98(PPCContext&, u8*);

extern "C" void sub_82D5C4B8(PPCContext& ctx, u8* base) {
  __imp__sub_82D5C4B8(ctx, base);
  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    const u32 singleton = REX_LOAD_U32(0x83111AB8);
    const u32 vtable = singleton ? REX_LOAD_U32(singleton) : 0;
    std::fprintf(stderr, "NFSUC sub_82D5C4B8 ret=%u singleton=%08X vtable=%08X\n",
                 ctx.r3.u32, singleton, vtable);
  }
}

extern "C" void sub_82D67B98(PPCContext& ctx, u8* base) {
  __imp__sub_82D67B98(ctx, base);
  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    std::fprintf(stderr, "NFSUC sub_82D67B98 ret=%u\n", ctx.r3.u32);
  }
}

extern "C" void __imp__ExCreateThread(PPCContext&, u8*);

extern "C" void sub_82D335D0(PPCContext& ctx, u8* base);
void InstallGuestFiberEntry(u32 entry_addr);

extern "C" void ExCreateThread(PPCContext& ctx, u8* base) {
  if (std::getenv("NFSUC_TRACE_THREAD")) {
    std::fprintf(stderr, "NFSUC ExCreateThread stack=%08X entry=%08X arg=%08X thr=%08X\n",
                 ctx.r3.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
  }
  InstallGuestFiberEntry(ctx.r6.u32);
  __imp__ExCreateThread(ctx, base);
}

extern "C" void __imp__sub_82D5C200(PPCContext&, u8*);
extern "C" void sub_82D5C200(PPCContext& ctx, u8* base) {
  if (std::getenv("NFSUC_TRACE_INPUT")) {
    static u32 calls = 0;
    const u32 n = ++calls;
    if (n <= 5 || n % 100 == 0) {
      std::fprintf(stderr, "NFSUC sub_82D5C200 #%u user=%u out=%08X lr=%08llX\n",
                   n, ctx.r3.u32, ctx.r4.u32, static_cast<unsigned long long>(ctx.lr));
    }
  }
  __imp__sub_82D5C200(ctx, base);
}

extern "C" void __imp__sub_82D335D0(PPCContext&, u8*);

void ThrowGuestContextSwitch(PPCContext& ctx, u8* base);

extern "C" void sub_82D335D0(PPCContext& ctx, u8* base) {
  const u64 saved_lr = ctx.lr;
  const u32 ctxptr = ctx.r3.u32;
  const u32 target_lr = ctxptr ? REX_LOAD_U32(ctxptr + 0x134) : 0;
  const u32 target_r1 = ctxptr ? REX_LOAD_U32(ctxptr + 0x90) : 0;
  if (std::getenv("NFSUC_TRACE_FIBER")) {
    static int s_throw = 0;
    const int n = ++s_throw;
    if (n <= 5 || n % 25 == 0) {
      std::fprintf(stderr, "NFSUC THROW #%d ctx=%08X target_lr=%08X target_r1=%08X r4=%u lr=%08llX r1=%08X\n",
                   n, ctxptr, target_lr, target_r1, ctx.r4.u32,
                   static_cast<unsigned long long>(saved_lr), ctx.r1.u32);
    }
  }
  __imp__sub_82D335D0(ctx, base);
  if (ctx.lr != saved_lr) {
    // sub_82D335D0 restored a saved guest context and jumped to a different LR.
    ThrowGuestContextSwitch(ctx, base);
  }
}

extern "C" void __imp__sub_82B0F378(PPCContext&, u8*);
extern "C" void __imp__sub_82B0F1F8(PPCContext&, u8*);
extern "C" void __imp__sub_82B0F458(PPCContext&, u8*);

extern "C" void sub_82B0F378(PPCContext& ctx, u8* base) {
  const bool trace = std::getenv("NFSUC_TRACE_STATE") != nullptr;
  const u32 r31 = ctx.r31.u32;
  const u32 r1 = ctx.r1.u32;
  if (trace) std::fprintf(stderr, "NFSUC sub_82B0F378 enter r3=%08X r31=%08X r1=%08X saved_r31=%08X\n",
                          ctx.r3.u32, r31, r1, REX_STACK_LOAD_U64(r1 - 16));
  __imp__sub_82B0F378(ctx, base);
  if (trace) std::fprintf(stderr, "NFSUC sub_82B0F378 exit r31=%08X r3=%08X r1=%08X\n",
                          ctx.r31.u32, ctx.r3.u32, ctx.r1.u32);
}

extern "C" void sub_82B0F1F8(PPCContext& ctx, u8* base) {
  const bool trace = std::getenv("NFSUC_TRACE_STATE") != nullptr;
  const u32 r31 = ctx.r31.u32;
  if (trace) std::fprintf(stderr, "NFSUC sub_82B0F1F8 enter r3=%08X r31=%08X\n", ctx.r3.u32, r31);
  __imp__sub_82B0F1F8(ctx, base);
  if (trace) std::fprintf(stderr, "NFSUC sub_82B0F1F8 exit r31=%08X r3=%08X\n", ctx.r31.u32, ctx.r3.u32);
}

extern "C" void sub_82B0F458(PPCContext& ctx, u8* base) {
  const bool trace = std::getenv("NFSUC_TRACE_STATE") != nullptr;
  const u32 r31_before = ctx.r31.u32;
  if (trace) {
    std::fprintf(stderr, "NFSUC sub_82B0F458 enter r3=%08X lr=%08llX r4=%08X r5=%08X r6=%08X\n",
                 ctx.r3.u32, static_cast<unsigned long long>(ctx.lr), ctx.r4.u32,
                 ctx.r5.u32, ctx.r6.u32);
  }
  __imp__sub_82B0F458(ctx, base);
  if (trace) {
    std::fprintf(stderr, "NFSUC sub_82B0F458 exit r31 %08X -> %08X r3=%08X\n",
                 r31_before, ctx.r31.u32, ctx.r3.u32);
  }
}

extern "C" void __imp__sub_82FA0130(PPCContext&, u8*);

extern "C" void sub_82FA0130(PPCContext& ctx, u8* base) {
  if (std::getenv("NFSUC_TRACE_INIT")) {
    const u32 tbl = REX_LOAD_U32(0x8311555C);
    std::fprintf(stderr, "NFSUC sub_82FA0130 r26=%08X r29=%08X g_8311555C=%08X\n",
                 ctx.r3.u32, ctx.r4.u32, tbl);
    for (int i = 0; i < 8; ++i) {
      const u32 a = tbl + 0xa8 + i * 8;
      std::fprintf(stderr, "NFSUC init[%d] fn=%08X arg=%08X\n", i,
                   REX_LOAD_U32(a), REX_LOAD_U32(a + 4));
    }
  }
  __imp__sub_82FA0130(ctx, base);
}

extern "C" void __imp__NtCreateFile(PPCContext&, u8*);
extern "C" void __imp__NtClose(PPCContext&, u8*);
extern "C" void __imp__NtQueryInformationFile(PPCContext& ctx, u8* base);

using KernelEntry = void (*)(PPCContext&, u8*);

static void* g_kernel_image = nullptr;

static void* KernelImage() {
  if (g_kernel_image) return g_kernel_image;
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string exe(size, '\0');
  if (_NSGetExecutablePath(exe.data(), &size) != 0) return nullptr;
  const std::string path = exe.substr(0, exe.find_last_of('/')) + "/librexkernel.dylib";
  g_kernel_image = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    std::fprintf(stderr, "NFSUC dlopen('%s') = %p err=%s\n", path.c_str(), g_kernel_image,
                 g_kernel_image ? "(ok)" : dlerror());
  }
  return g_kernel_image;
}

static KernelEntry KernelOriginal(const char* symbol) {
  void* image = KernelImage();
  if (!image) return nullptr;
  auto* fn = reinterpret_cast<KernelEntry>(dlsym(image, symbol));
  if (!fn) std::fprintf(stderr, "NFSUC dlsym(%s) failed: %s\n", symbol, dlerror());
  return fn;
}

static std::map<std::string, u32> g_open_files;
static std::map<u32, std::string> g_handle_paths;

static KernelEntry GetOriginalNtClose() {
  static KernelEntry original = nullptr;
  if (!original) original = KernelOriginal("__imp__NtClose");
  return original;
}

extern "C" void __imp__NtClose(PPCContext& ctx, u8* base) {
  const u32 handle = ctx.r3.u32;
  auto it = g_handle_paths.find(handle);
  if (it != g_handle_paths.end()) {
    const std::string path = it->second;
    g_handle_paths.erase(it);
    auto fit = g_open_files.find(path);
    if (fit != g_open_files.end() && fit->second == handle) {
      g_open_files.erase(fit);
    }
    if (std::getenv("NFSUC_TRACE_FILES")) {
      std::fprintf(stderr, "NFSUC close '%s' %08X\n", path.c_str(), handle);
    }
  }
  GetOriginalNtClose()(ctx, base);
}

static std::string GuestAnsiString(u8* base, u32 str_addr) {
  if (!str_addr) return {};
  const u32 len = REX_LOAD_U16(str_addr + 0);
  const u32 ptr = REX_LOAD_U32(str_addr + 4);
  if (!ptr || len > 512) return {};
  if (ptr >= 0xE0000000u) return {};
  return std::string(reinterpret_cast<const char*>(base + ptr), len);
}

extern "C" void __imp__NtCreateFile(PPCContext& ctx, u8* base) {
  const u32 out_handle = ctx.r3.u32;
  const u32 obj_attr = ctx.r5.u32;
  const u32 name_ptr = obj_attr ? REX_LOAD_U32(obj_attr + 4) : 0;
  const std::string path = GuestAnsiString(base, name_ptr);
  const bool trace = std::getenv("NFSUC_TRACE_FILES") != nullptr;
  if (trace) {
    std::fprintf(stderr, "NFSUC open r4=%08X r9=%08X r10=%08X path='%s'\n",
                 ctx.r4.u32, ctx.r9.u32, ctx.r10.u32, path.c_str());
  }
  if (std::getenv("NFSUC_TRACE_UI") &&
      (path.find("SplashScreen") != std::string::npos ||
       path.find("MovieScreen") != std::string::npos)) {
    void* frames[32];
    const int n = backtrace(frames, 32);
    std::fprintf(stderr, "NFSUC UI BACKTRACE for '%s' lr=%08llX:\n", path.c_str(),
                 static_cast<unsigned long long>(ctx.lr));
    for (int i = 1; i < n && i < 14; ++i) {
      Dl_info fi{};
      if (dladdr(frames[i], &fi) && fi.dli_sname) {
        std::fprintf(stderr, "  [%d] %s+%zu\n", i, fi.dli_sname,
                     reinterpret_cast<uintptr_t>(frames[i]) -
                         reinterpret_cast<uintptr_t>(fi.dli_saddr));
      }
    }
  }
  static KernelEntry original = nullptr;
  if (!original) {
    original = KernelOriginal("__imp__NtCreateFile");
  }
  original(ctx, base);
  if (std::getenv("NFSUC_DEDUP") && ctx.r3.u32 == 0 && out_handle && !path.empty()) {
    const u32 handle = REX_LOAD_U32(out_handle);
    auto it = g_open_files.find(path);
    if (it != g_open_files.end() && it->second != handle) {
      // Opt-in handle folding (NFSUC_DEDUP=1). The title opens the same asset
      // concurrently for independent chunk reads; folding those handles onto
      // one shared file offset corrupts reads and triggers XamShowDirtyDiscErrorUI
      // during gameplay loading. Keep distinct handles by default.
      if (trace) {
        std::fprintf(stderr, "NFSUC dedup file '%s' %08X -> %08X\n", path.c_str(), handle,
                     it->second);
      }
      ctx.r3.u64 = handle;
      __imp__NtClose(ctx, base);
      REX_STORE_U32(out_handle, it->second);
      ctx.r3.u64 = 0;
    } else {
      g_open_files[path] = handle;
      g_handle_paths[handle] = path;
    }
  }
}


static KernelEntry GetOriginalNtQueryInformationFile() {
  static KernelEntry original = nullptr;
  if (!original) {
    original = KernelOriginal("__imp__NtQueryInformationFile");
  }
  return original;
}

extern "C" void __imp__NtQueryInformationFile(PPCContext& ctx, u8* base) {
  const u32 io_status = ctx.r4.u32;
  const u32 out_info = ctx.r5.u32;
  const u32 length = ctx.r6.u32;
  const u32 info_class = ctx.r7.u32;

  constexpr u32 kXFileSectorInformation = 26;
  constexpr u32 kXFileXctdCompressionInformation = 27;

  if (std::getenv("NFSUC_TRACE_HOOKS")) {
    std::fprintf(stderr, "NFSUC NtQueryInformationFile class=%u handle=%08X len=%u\n",
                 info_class, ctx.r3.u32, length);
  }
  if (info_class == kXFileSectorInformation && out_info && length >= 4) {
    // FATX/SVOD logical sector size.
    REX_STORE_U32(out_info, 0x800);
    if (io_status) REX_STORE_U32(io_status + 4, 4);
    ctx.r3.u64 = 0;  // STATUS_SUCCESS
    return;
  }
  if (info_class == kXFileXctdCompressionInformation && out_info && length >= 4) {
    // No XCTD compression on this title's package.
    REX_STORE_U32(out_info, 0);
    if (io_status) REX_STORE_U32(io_status + 4, 4);
    ctx.r3.u64 = 0;  // STATUS_SUCCESS
    return;
  }
  GetOriginalNtQueryInformationFile()(ctx, base);
}

// Diagnostic hooks for user sign-in state and pad input.
// All __imp__Xam* thunks are exported by librexkernel.dylib, not librexxam.dylib.
static KernelEntry XamOriginal(const char* symbol) {
  return KernelOriginal(symbol);
}

extern "C" void __imp__XamUserGetSigninState(PPCContext& ctx, u8* base) {
  const u32 user = ctx.r3.u32;
  auto orig = XamOriginal("__imp__XamUserGetSigninState");
  if (orig) orig(ctx, base);
  if (std::getenv("NFSUC_FAKE_SIGNIN") &&
      (user == 0 || user == 0xFFFFFFFFu || orig == nullptr)) {
    ctx.r3.u32 = 1;  // eXUserSigninState_SignedInLocally
  }
  if (std::getenv("NFSUC_TRACE_USER")) {
    std::fprintf(stderr, "NFSUC XamUserGetSigninState user=%u -> %08X\n", user, ctx.r3.u32);
  }
}

#define NFSUC_TRACE_XAM_IMPL(name)                                              \
  extern "C" void __imp__##name(PPCContext& ctx, u8* base) {                    \
    static KernelEntry orig = nullptr;                                          \
    if (!orig) orig = XamOriginal("__imp__" #name);                             \
    const bool trace = std::getenv("NFSUC_TRACE_XAM") != nullptr;               \
    if (trace) {                                                                \
      std::fprintf(stderr, "NFSUC XAM %s enter r3=%08X r4=%08X r5=%08X r6=%08X\n", \
                   #name, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);      \
    }                                                                           \
    if (orig) orig(ctx, base);                                                  \
    if (trace) {                                                                \
      std::fprintf(stderr, "NFSUC XAM %s exit  r3=%08X r4=%08X\n", #name,       \
                   ctx.r3.u32, ctx.r4.u32);                                     \
    }                                                                           \
  }

NFSUC_TRACE_XAM_IMPL(XamUserGetSigninInfo)
NFSUC_TRACE_XAM_IMPL(XamUserGetXUID)
NFSUC_TRACE_XAM_IMPL(XamUserReadProfileSettings)
NFSUC_TRACE_XAM_IMPL(XamShowSigninUI)
NFSUC_TRACE_XAM_IMPL(XamShowDeviceSelectorUI)
NFSUC_TRACE_XAM_IMPL(XamContentCreateEx)
NFSUC_TRACE_XAM_IMPL(XamNotifyCreateListener)
#undef NFSUC_TRACE_XAM_IMPL

extern "C" void __imp__XamInputGetCapabilities(PPCContext& ctx, u8* base) {
  static KernelEntry orig = nullptr;
  if (!orig) orig = XamOriginal("__imp__XamInputGetCapabilities");
  const bool trace = std::getenv("NFSUC_TRACE_XAM") != nullptr;
  if (trace) {
    std::fprintf(stderr, "NFSUC XAM __imp__XamInputGetCapabilities enter r3=%08X r4=%08X r5=%08X\n",
                 ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  }
  if (orig) orig(ctx, base);
  if (std::getenv("NFSUC_PAD_FILE") && ctx.r3.u32 == 0) {
    ctx.r3.u64 = 0;
    if (ctx.r5.u32) {
      REX_STORE_U8(ctx.r5.u32 + 0, 1);  // kXInputDevTypeGamepad
      REX_STORE_U8(ctx.r5.u32 + 1, 1);  // kXInputDevSubtypeGamepad
    }
  }
  if (trace) {
    std::fprintf(stderr, "NFSUC XAM __imp__XamInputGetCapabilities exit  r3=%08X\n",
                 ctx.r3.u32);
  }
}

// Sandboxed CI hosts may not have macOS Accessibility permission for CGEvent
// posting, so allow injecting guest gamepad buttons from a small file for
// automated testing. This is disabled unless NFSUC_PAD_FILE is set.
static u16 InjectedPadButtons() {
  const char* path = std::getenv("NFSUC_PAD_FILE");
  if (!path) return 0;
  FILE* f = std::fopen(path, "r");
  if (!f) return 0;
  unsigned int value = 0;
  if (std::fscanf(f, "%x", &value) != 1) value = 0;
  std::fclose(f);
  return static_cast<u16>(value);
}

extern "C" void __imp__XamInputGetState(PPCContext& ctx, u8* base) {
  static KernelEntry orig = nullptr;
  if (!orig) orig = XamOriginal("__imp__XamInputGetState");
  const bool trace = std::getenv("NFSUC_TRACE_INPUT") != nullptr;
  if (!trace && !std::getenv("NFSUC_PAD_FILE")) {
    if (orig) orig(ctx, base);
    return;
  }
  const u32 user = ctx.r3.u32;
  const u32 flags = ctx.r4.u32;
  const u32 state_ptr = ctx.r5.u32;
  if (orig) orig(ctx, base);
  const u16 injected = InjectedPadButtons();
  if (std::getenv("NFSUC_PAD_FILE")) {
    // Keep a virtual gamepad attached for user 0 and advance the packet counter
    // whenever the injected state changes; otherwise the title shows the
    // "Xbox 360 controller unplugged" overlay.
    if (user == 0) {
      ctx.r3.u64 = 0;
      if (state_ptr) {
        static u16 prev_buttons = 0;
        static u32 packet = 1;
        if (injected != prev_buttons) {
          ++packet;
          prev_buttons = injected;
        }
        REX_STORE_U16(state_ptr + 4, injected);
        REX_STORE_U32(state_ptr + 0, packet);
      }
    }
  }
  const u32 buttons = state_ptr ? REX_LOAD_U16(state_ptr + 4) : 0;
  const u32 packet = state_ptr ? REX_LOAD_U32(state_ptr + 0) : 0;
  static u32 last_buttons = 0;
  static u32 calls = 0;
  ++calls;
  if (buttons != last_buttons || buttons != 0 || calls == 1) {
    std::fprintf(stderr, "NFSUC INPUT #%u user=%u flags=%08X ret=%08X packet=%u buttons=%04X\n",
                 calls, user, flags, ctx.r3.u32, packet, buttons);
    last_buttons = buttons;
  }
}

extern "C" void __imp__XamInputGetKeystrokeEx(PPCContext& ctx, u8* base) {
  static KernelEntry orig = nullptr;
  if (!orig) orig = XamOriginal("__imp__XamInputGetKeystrokeEx");
  if (!std::getenv("NFSUC_TRACE_INPUT")) {
    if (orig) orig(ctx, base);
    return;
  }
  const u32 user = ctx.r3.u32;
  const u32 flags = ctx.r4.u32;
  const u32 out = ctx.r5.u32;
  if (orig) orig(ctx, base);
  const u16 vk = out ? REX_LOAD_U16(out + 0) : 0;
  const u16 kflags = out ? REX_LOAD_U16(out + 4) : 0;
  static u32 calls = 0;
  static u32 last = 0;
  ++calls;
  if (kflags || vk || calls == 1 || last != kflags) {
    std::fprintf(stderr, "NFSUC KEYSTROKE #%u user=%u flags=%08X ret=%08X vk=%04X kflags=%04X\n",
                 calls, user, flags, ctx.r3.u32, vk, kflags);
    last = kflags;
  }
}

// Trace title-exit requests to find out why the guest ends the title.
static void TraceExitCall(const char* name, PPCContext& ctx) {
  if (!std::getenv("NFSUC_TRACE_EXIT")) return;
  std::fprintf(stderr, "NFSUC EXIT CALL %s r3=%08X r4=%08X r5=%08X lr=%08llX r1=%08X\n",
               name, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
               static_cast<unsigned long long>(ctx.lr), ctx.r1.u32);
  void* frames[24];
  const int n = backtrace(frames, 24);
  for (int i = 1; i < n && i < 10; ++i) {
    Dl_info fi{};
    if (dladdr(frames[i], &fi) && fi.dli_sname) {
      std::fprintf(stderr, "NFSUC EXIT FRAME[%d]=%s+%zu\n", i, fi.dli_sname,
                   reinterpret_cast<uintptr_t>(frames[i]) -
                       reinterpret_cast<uintptr_t>(fi.dli_saddr));
    }
  }
}

extern "C" void __imp__XamLoaderTerminateTitle(PPCContext&, u8*);
extern "C" void __imp__HalReturnToFirmware(PPCContext&, u8*);
extern "C" void __imp__KeBugCheck(PPCContext&, u8*);
extern "C" void __imp__KeBugCheckEx(PPCContext&, u8*);

extern "C" void XamLoaderTerminateTitle(PPCContext& ctx, u8* base) {
  TraceExitCall("XamLoaderTerminateTitle", ctx);
  __imp__XamLoaderTerminateTitle(ctx, base);
}

extern "C" void HalReturnToFirmware(PPCContext& ctx, u8* base) {
  TraceExitCall("HalReturnToFirmware", ctx);
  __imp__HalReturnToFirmware(ctx, base);
}

extern "C" void KeBugCheck(PPCContext& ctx, u8* base) {
  TraceExitCall("KeBugCheck", ctx);
  __imp__KeBugCheck(ctx, base);
}

extern "C" void KeBugCheckEx(PPCContext& ctx, u8* base) {
  TraceExitCall("KeBugCheckEx", ctx);
  __imp__KeBugCheckEx(ctx, base);
}
