// Native macOS arm64 host for the statically recompiled NFS Undercover (45410876).
// ReXGlue 0.13.1 + XeniOS direct Metal driver + RemoteIO audio driver,
// matching the NFS: The Run (NFS16) port. No emulator is present.

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <execinfo.h>
#include <filesystem>
#include <iostream>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>
#include <thread>

#include <CoreFoundation/CoreFoundation.h>
#include <objc/runtime.h>

#include <rex/app/title_app.h>
#include <rex/apu/audio_system.h>
#include <rex/filesystem/file_system.h>
#include <rex/kernel/title_runtime.h>
#include <rex/result.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

#include "generated/default/nfsuc_init.h"

void InstallGuestFiberHooks(rex::kernel::TitleRuntime& title);

namespace fs = std::filesystem;

static fs::path ExecutableDir() {
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string buf(size, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return fs::current_path();
  return fs::path(buf).parent_path();
}

static bool IsDiscImage(const fs::path& p) {
  std::error_code ec;
  if (!fs::is_regular_file(p, ec)) return false;
  if (p.extension() == ".iso") return true;
  return false;
}

static fs::path ResolveGameRoot() {
  if (const char* env = std::getenv("NFSUC_METAL_ISO")) {
    if (IsDiscImage(env)) return fs::path(env);
  }
  fs::path exe = ExecutableDir();
  fs::path bundled = exe.parent_path() / "Resources" / "nfsuc_zh.iso";
  if (IsDiscImage(bundled)) return bundled;
  fs::path sibling = exe / "nfsuc_zh.iso";
  if (IsDiscImage(sibling)) return sibling;
  return bundled;
}

static void ConfigureMetalOptions() {
  // Renderer baseline aligned with XeniOS 2.4.12 defaults:
  //  - occlusion_query=fast: cached query results, no CPU<->GPU sync on
  //    EVENT_WRITE_ZPD (the driver's own default is "strict", which stalls
  //    complex scenes).
  //  - async_shader_compilation=true: new shaders build on the compile
  //    threads instead of blocking the guest frame.
  //  - metal_allow_tearing=true + framerate_limit=60 + _screen=true: present
  //    immediately and let the 60 fps limiter pace frames.  With CAMetalLayer
  //    vsync on, a 17-22 ms frame misses a vblank and snaps to 33 ms (36 fps
  //    with visible judder); this is why XeniOS stays smooth in busy races.
  //  - MetalFX spatial upscaling, FXAA, 16x anisotropic filtering and stored
  //    pipeline prebuild keep parity with the previous image quality.
  // REX_METAL_OPTIONS from the environment is appended (later flags win).
  std::string base =
      "--async_shader_compilation=true --metal_prebuild_stored_pipelines=true "
      "--metal_presenter_use_metalfx=true --postprocess_antialiasing=fxaa "
      "--anisotropic_override=5 "
      "--occlusion_query=fast "
      "--metal_allow_tearing=true --framerate_limit=60 --framerate_limit_screen=true";
  if (const char* given = std::getenv("REX_METAL_OPTIONS"); given && *given) {
    base += " ";
    base += given;
  }
  setenv("REX_METAL_OPTIONS", base.c_str(), 1);
}

// The Metal driver initializes its own file log at
// <executable folder>/rexgpu-xenos-metal.log before it reads REX_METAL_OPTIONS.
// Writing that file into the signed bundle invalidates the code signature on
// every launch, so preload the driver here and point its exported cvar
// `cvars::log_file` at the writable support directory first.
static void RedirectDriverLogToSupportDir(const fs::path& logs) {
  const fs::path driver = ExecutableDir() / "librexgpu-xenos-metal.dylib";
  std::error_code ec;
  if (!fs::is_regular_file(driver, ec)) return;
  void* handle = dlopen(driver.c_str(), RTLD_NOW | RTLD_GLOBAL);
  if (!handle) return;
  auto cvar = reinterpret_cast<std::string*>(dlsym(handle, "_ZN5cvars8log_fileE"));
  if (!cvar) cvar = reinterpret_cast<std::string*>(dlsym(handle, "__ZN5cvars8log_fileE"));
  if (!cvar) return;
  *cvar = (logs / "rexgpu-xenos-metal.log").string();
}

// Host-side replacement for the old launch.sh wrapper: the game binary is now
// the bundle's CFBundleExecutable directly, which keeps LaunchServices /
// gamepolicyd seeing a single game process (Game Mode is ignored for apps
// whose bundle executable launches a different binary).
static void PrepareHostEnvironment() {
  const char* home_env = std::getenv("HOME");
  if (!home_env || !*home_env) return;
  const fs::path home(home_env);
  const fs::path support = home / "Library" / "Application Support" / "NFSUndercoverMetal";
  const fs::path logs = support / "logs";
  std::error_code ec;
  fs::create_directories(logs, ec);
  RedirectDriverLogToSupportDir(logs);

  // System Metal HUD on by default; NFSUC_METAL_HUD=0 hides it.
  const char* hud = std::getenv("NFSUC_METAL_HUD");
  if (!hud || std::string(hud) != "0") {
    setenv("MTL_HUD_ENABLED", "1", 1);
  }

  // First run: seed the bundled HD guest cache into the writable support dir.
  const fs::path guest_cache = support / "cache" / "guest_cache";
  if (!fs::is_regular_file(guest_cache / "UI" / "SPLASHSCREEN.BIG", ec)) {
    const fs::path bundled = ExecutableDir().parent_path() / "Resources" / "guest_cache";
    if (fs::is_directory(bundled, ec)) {
      std::cerr << "NFSUC_METAL seeding guest cache from bundle" << std::endl;
      std::error_code cec;
      fs::create_directories(guest_cache, cec);
      for (auto it = fs::recursive_directory_iterator(
               bundled, fs::directory_options::skip_permission_denied, cec);
           it != fs::recursive_directory_iterator(); it.increment(cec)) {
        const fs::path rel = fs::relative(it->path(), bundled, cec);
        const fs::path dst = guest_cache / rel;
        if (it->is_directory(cec)) {
          fs::create_directories(dst, cec);
        } else if (it->is_regular_file(cec)) {
          fs::create_directories(dst.parent_path(), cec);
          std::error_code copy_ec;
          fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, copy_ec);
        }
      }
    }
  }

  // Redirect stdout/stderr to the support log (NFSUC_NO_LOG_REDIRECT=1 keeps
  // the inherited console streams, e.g. for debugging from a terminal).
  const char* no_redirect = std::getenv("NFSUC_NO_LOG_REDIRECT");
  if (!no_redirect || std::string(no_redirect) != "1") {
    const fs::path log = logs / "nfsuc_metal_stderr.log";
    if (FILE* f = std::fopen(log.c_str(), "a")) {
      dup2(fileno(f), STDERR_FILENO);
      dup2(fileno(f), STDOUT_FILENO);
      std::fclose(f);
    }
  }
}

static void LockSettings() {
  auto& reg = rex::GetSettingsRegistry();
  const rex::SettingLayer layer = rex::SettingLayer::kLock;

  (void)reg.SetText(layer, "kernel.user_language", "8");
  (void)reg.SetText(layer, "kernel.user_country", "103");

  const fs::path game_root = ResolveGameRoot();
  if (!game_root.empty()) {
    (void)reg.SetText(layer, "title.game_root", game_root.string());
  }

  // Separate support directory so this Metal build never shares saves or
  // caches with the existing 0.16.1 Vulkan build.
  if (const char* home = std::getenv("HOME")) {
    const fs::path support =
        fs::path(home) / "Library" / "Application Support" / "NFSUndercoverMetal";
    std::error_code ec;
    fs::create_directories(support, ec);
    (void)reg.SetText(rex::SettingLayer::kTitle, "app.root", support.string());
    const fs::path cache = support / "cache";
    fs::create_directories(cache, ec);
    (void)reg.SetText(rex::SettingLayer::kTitle, "app.cache_root", cache.string());
    const fs::path metadata = support / "metadata";
    fs::create_directories(metadata, ec);
    (void)reg.SetText(rex::SettingLayer::kTitle, "title.metadata_root", metadata.string());
  }

  // Direct Metal through the XeniOS graphics driver (no Vulkan/MoltenVK).
  // NFSUC_GPU_DRIVER is a diagnostic override (e.g. "vulkan") used when
  // isolating driver-specific faults; the shipped default is Metal.
  const char* gpu_driver = std::getenv("NFSUC_GPU_DRIVER");
  (void)reg.SetText(layer, "gpu.driver", (gpu_driver && *gpu_driver) ? gpu_driver : "metal");
  // RemoteIO-style ring-buffer audio driver, same as the NFS16 port.
  (void)reg.SetText(layer, "apu.driver", "remoteio");
  (void)reg.SetText(layer, "apu.force_stereo", "true");
  (void)reg.SetText(rex::SettingLayer::kTitle, "apu.gain", "0.8");

  (void)reg.SetText(rex::SettingLayer::kTitle, "hid.mnk_mode", "true");
  (void)reg.SetText(rex::SettingLayer::kTitle, "hid.shared_pads", "true");
  // Start with a regular window; ScheduleNativeFullscreenPromotion() moves it
  // into a native full-screen Space right after the title window appears,
  // which is what macOS requires before it enables Game Mode.
  (void)reg.SetText(rex::SettingLayer::kTitle, "ui.fullscreen", "false");
}

struct SavedSignal {
  struct sigaction action{};
  bool installed = false;
};
static SavedSignal g_sigbus;
static SavedSignal g_sigsegv;
static SavedSignal g_sigabrt;
static SavedSignal g_sigtrap;
static SavedSignal g_sigill;

static void TermSignalHandler(int sig);
static void AtExitHook();

static void SymbolizeCrash(int sig, siginfo_t* info, void* uctx) {
  if (g_sigbus.installed || g_sigsegv.installed || g_sigabrt.installed) {
    {
      std::cerr << "NFSUC_METAL_SIGNAL=" << sig << std::endl;
      auto* uc = static_cast<ucontext_t*>(uctx);
      const uintptr_t pc = static_cast<uintptr_t>(uc->uc_mcontext->__ss.__pc);
      Dl_info pc_info{};
      if (dladdr(reinterpret_cast<void*>(pc), &pc_info)) {
        std::cerr << "NFSUC_METAL_CRASH_PC=" << std::hex << pc << " fault=" << info->si_addr
                  << " image=" << pc_info.dli_fname
                  << " sym=" << (pc_info.dli_sname ? pc_info.dli_sname : "(none)") << std::dec
                  << std::endl;
      }
    }
    void* frames[32];
    int n = backtrace(frames, 32);
    for (int i = 0; i < n && i < 12; ++i) {
      Dl_info fi{};
      if (dladdr(frames[i], &fi) && fi.dli_sname) {
        std::cerr << "NFSUC_METAL_FRAME[" << i << "]=" << fi.dli_sname << "+"
                  << (reinterpret_cast<uintptr_t>(frames[i]) -
                      reinterpret_cast<uintptr_t>(fi.dli_saddr))
                  << " (" << fi.dli_fname << ")" << std::endl;
      }
    }
  }
  // Unclaimed signal: print diagnostics, then terminate through the default
  // disposition so the process cannot spin retrying the faulting instruction.
  struct sigaction dfl{};
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  sigaction(sig, &dfl, nullptr);
  raise(sig);
}

static void InstallCrashSymbolizer() {
  struct sigaction handler{};
  handler.sa_sigaction = SymbolizeCrash;
  sigemptyset(&handler.sa_mask);
  handler.sa_flags = SA_SIGINFO;
  sigaction(SIGBUS, &handler, &g_sigbus.action);
  g_sigbus.installed = true;
  sigaction(SIGSEGV, &handler, &g_sigsegv.action);
  g_sigsegv.installed = true;
  sigaction(SIGABRT, &handler, &g_sigabrt.action);
  g_sigabrt.installed = true;
  sigaction(SIGTRAP, &handler, &g_sigtrap.action);
  g_sigtrap.installed = true;
  sigaction(SIGILL, &handler, &g_sigill.action);
  g_sigill.installed = true;

  struct sigaction term{};
  term.sa_handler = TermSignalHandler;
  sigemptyset(&term.sa_mask);
  sigaction(SIGTERM, &term, nullptr);
  sigaction(SIGINT, &term, nullptr);
  sigaction(SIGHUP, &term, nullptr);
  std::atexit(AtExitHook);
}

static long long CurrentRSSMB() {
  mach_task_basic_info info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
    return static_cast<long long>(info.resident_size / (1024 * 1024));
  }
  return -1;
}

static void DumpExitTrace(const char* tag) {
  std::cerr << "NFSUC_METAL " << tag << " rss_mb=" << CurrentRSSMB() << std::endl;
  void* frames[32];
  const int n = backtrace(frames, 32);
  for (int i = 1; i < n && i < 14; ++i) {
    Dl_info fi{};
    if (dladdr(frames[i], &fi) && fi.dli_sname) {
      std::cerr << "NFSUC_METAL " << tag << " FRAME[" << i << "]=" << fi.dli_sname << "+"
                << (reinterpret_cast<uintptr_t>(frames[i]) -
                    reinterpret_cast<uintptr_t>(fi.dli_saddr)) << std::endl;
    }
  }
}

static void TermSignalHandler(int sig) {
  DumpExitTrace(sig == SIGTERM ? "SIGTERM" : (sig == SIGINT ? "SIGINT" : "SIGHUP"));
  struct sigaction dfl{};
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  sigaction(sig, &dfl, nullptr);
  raise(sig);
}

static void AtExitHook() { DumpExitTrace("ATEXIT"); }

static std::atomic<bool> g_rss_stop{false};
static void RssMonitor() {
  while (!g_rss_stop.load()) {
    std::this_thread::sleep_for(std::chrono::seconds(2));
    std::cerr << "NFSUC_METAL RSS_MB=" << CurrentRSSMB() << std::endl;
  }
}

extern "C" void _exit(int status) {
  DumpExitTrace("_EXIT");
  std::cerr << "NFSUC_METAL _EXIT status=" << status << std::endl;
  if (auto fn = reinterpret_cast<void (*)(int)>(dlsym(RTLD_NEXT, "_exit"))) fn(status);
  syscall(SYS_exit, status);
  __builtin_unreachable();
}

extern "C" void exit(int status) {
  DumpExitTrace("EXIT");
  std::cerr << "NFSUC_METAL EXIT status=" << status << std::endl;
  if (auto fn = reinterpret_cast<void (*)(int)>(dlsym(RTLD_NEXT, "exit"))) fn(status);
  syscall(SYS_exit, status);
  __builtin_unreachable();
}

#define NFSUC_DYLD_INTERPOSE(repl, replacee)                                   \
  __attribute__((used)) static struct { const void* fn; const void* sym; }     \
  _nfsuc_interpose_##replacee __attribute__((section("__DATA,__interpose"))) = \
      { reinterpret_cast<const void*>(&repl),                                 \
        reinterpret_cast<const void*>(&replacee) };


extern "C" int kill(pid_t, int);
extern "C" kern_return_t task_terminate(task_t);

template <typename Fn>
static Fn OrigSymbol(const char* name) {
  return reinterpret_cast<Fn>(dlsym(RTLD_NEXT, name));
}

#define NFSUC_DEFINE_REX_HOOK(sym)                                            \
  extern "C" void sym(PPCContext& ctx, u8* base) {                            \
    DumpExitTrace("CALL " #sym);                                              \
    if (auto fn = OrigSymbol<void (*)(PPCContext&, u8*)>(#sym)) fn(ctx, base);\
  }

NFSUC_DEFINE_REX_HOOK(__imp__KeBugCheck)
NFSUC_DEFINE_REX_HOOK(__imp__KeBugCheckEx)
NFSUC_DEFINE_REX_HOOK(__imp__XamLoaderTerminateTitle)
NFSUC_DEFINE_REX_HOOK(__imp__HalReturnToFirmware)
NFSUC_DEFINE_REX_HOOK(__imp__XamShowDirtyDiscErrorUI)
#undef NFSUC_DEFINE_REX_HOOK
extern "C" int nfsuc_hook_kill(pid_t pid, int sig) {
  if (sig == SIGKILL || pid == getpid()) DumpExitTrace("CALL kill");
  if (auto fn = OrigSymbol<int (*)(pid_t, int)>("kill")) return fn(pid, sig);
  return -1;
}
extern "C" kern_return_t nfsuc_hook_task_terminate(task_t task) {
  DumpExitTrace("CALL task_terminate");
  if (auto fn = OrigSymbol<kern_return_t (*)(task_t)>("task_terminate")) return fn(task);
  return KERN_FAILURE;
}

NFSUC_DYLD_INTERPOSE(nfsuc_hook_kill, kill)
NFSUC_DYLD_INTERPOSE(nfsuc_hook_task_terminate, task_terminate)

// ---------------------------------------------------------------------------
// Native full-screen promotion so macOS Game Mode can engage.
//
// ReX's SDL3 UI opens a borderless window sized to the display; macOS only
// treats a true full-screen Space as "full screen" for Game Mode, so the
// system HUD keeps showing "Game Mode: OFF" even though the bundle declares
// LSApplicationCategoryType=games and GCSupportsGameMode.  The host therefore
// asks AppKit to move the UI window into a native full-screen Space once it
// exists, which is what makes Game Mode activate automatically.
// NFSUC_NATIVE_FULLSCREEN=0 keeps the plain borderless window.
// ---------------------------------------------------------------------------
namespace {
using NfsucObjcId = void*;

NfsucObjcId NfsucObjcMsg0(NfsucObjcId obj, const char* sel) {
  using Fn = NfsucObjcId (*)(NfsucObjcId, void*);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  return (obj && send) ? send(obj, sel_registerName(sel)) : nullptr;
}
NfsucObjcId NfsucObjcMsg1(NfsucObjcId obj, const char* sel, NfsucObjcId arg) {
  using Fn = NfsucObjcId (*)(NfsucObjcId, void*, NfsucObjcId);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  return (obj && send) ? send(obj, sel_registerName(sel), arg) : nullptr;
}
unsigned long NfsucObjcULong0(NfsucObjcId obj, const char* sel) {
  using Fn = unsigned long (*)(NfsucObjcId, void*);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  return (obj && send) ? send(obj, sel_registerName(sel)) : 0;
}
void NfsucObjcVoidULong(NfsucObjcId obj, const char* sel, unsigned long arg) {
  using Fn = void (*)(NfsucObjcId, void*, unsigned long);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  if (obj && send) send(obj, sel_registerName(sel), arg);
}
void NfsucObjcVoidId(NfsucObjcId obj, const char* sel, NfsucObjcId arg) {
  using Fn = void (*)(NfsucObjcId, void*, NfsucObjcId);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  if (obj && send) send(obj, sel_registerName(sel), arg);
}

bool NfsucObjcBool0(NfsucObjcId obj, const char* sel) {
  using Fn = bool (*)(NfsucObjcId, void*);
  static Fn send = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "objc_msgSend"));
  return (obj && send) ? send(obj, sel_registerName(sel)) : false;
}

// ---------------------------------------------------------------------------
// Hide the system mouse cursor while the game is the active application.
//
// ReX's SDL3 UI never hides the pointer, so the arrow sits in the middle of
// the full-screen picture until it is pushed against a screen edge.  A small
// main-run-loop timer asks SDL3 to hide the cursor while NSApp is active and
// to show it again on deactivation (SDL tracks its own cursor visibility, so
// repeated SDL_HideCursor calls are idempotent and always balanced).
// NFSUC_HIDE_CURSOR=0 keeps the pointer visible.
// ---------------------------------------------------------------------------
struct CursorAutoHideState {
  bool hidden = false;
  bool via_sdl = false;
};

void CursorAutoHideTimer(CFRunLoopTimerRef, void* info) {
  auto* st = static_cast<CursorAutoHideState*>(info);
  NfsucObjcId app_cls = reinterpret_cast<NfsucObjcId>(objc_getClass("NSApplication"));
  NfsucObjcId app = app_cls ? NfsucObjcMsg0(app_cls, "sharedApplication") : nullptr;
  // Present the game title as the window title rather than the ReX build tag.
  if (app) {
    NfsucObjcId win = NfsucObjcMsg0(app, "mainWindow");
    if (!win) win = NfsucObjcMsg0(app, "keyWindow");
    if (win) {
      // ASCII on purpose: a non-ASCII window/bundle name keeps Game Mode off.
      static constexpr const char kWindowTitle[] = "NFS Undercover";
      NfsucObjcId cur = NfsucObjcMsg0(win, "title");
      const char* cur_utf8 =
          cur ? static_cast<const char*>(NfsucObjcMsg0(cur, "UTF8String")) : nullptr;
      if (!cur_utf8 || std::strcmp(cur_utf8, kWindowTitle) != 0) {
        NfsucObjcId str_cls = reinterpret_cast<NfsucObjcId>(objc_getClass("NSString"));
        NfsucObjcId title =
            str_cls ? NfsucObjcMsg1(str_cls, "stringWithUTF8String:", const_cast<char*>(kWindowTitle))
                    : nullptr;
        if (title) {
          NfsucObjcVoidId(win, "setTitle:", title);
          static bool reported = false;
          if (!reported) {
            reported = true;
            std::cerr << "NFSUC_WINDOW_TITLE=set" << std::endl;
          }
        }
      }
    }
  }
  const bool active = app && NfsucObjcBool0(app, "isActive");
  if (active) {
    auto hide = reinterpret_cast<bool (*)(void)>(dlsym(RTLD_DEFAULT, "SDL_HideCursor"));
    if (hide && hide()) {
      if (!st->hidden || !st->via_sdl) {
        std::cerr << "NFSUC_CURSOR=hidden" << std::endl;
      }
      st->hidden = true;
      st->via_sdl = true;
      return;
    }
    if (!st->hidden) {
      if (NfsucObjcId cls = reinterpret_cast<NfsucObjcId>(objc_getClass("NSCursor"))) {
        NfsucObjcMsg0(cls, "hide");
        st->hidden = true;
        st->via_sdl = false;
        std::cerr << "NFSUC_CURSOR=hidden_nscursor" << std::endl;
      }
    }
    return;
  }
  if (!st->hidden) return;
  bool shown = false;
  if (st->via_sdl) {
    if (auto show = reinterpret_cast<bool (*)(void)>(dlsym(RTLD_DEFAULT, "SDL_ShowCursor"))) {
      shown = show();
    }
  }
  if (!shown) {
    if (NfsucObjcId cls = reinterpret_cast<NfsucObjcId>(objc_getClass("NSCursor"))) {
      NfsucObjcMsg0(cls, "unhide");
    }
  }
  st->hidden = false;
  std::cerr << "NFSUC_CURSOR=visible" << std::endl;
}

struct FullscreenPromotionState {
  int attempts = 0;
  bool requested = false;
  int ticks_after_request = 0;
};

void FullscreenPromotionTimer(CFRunLoopTimerRef timer, void* info) {
  auto* st = static_cast<FullscreenPromotionState*>(info);
  ++st->attempts;
  NfsucObjcId cls = reinterpret_cast<NfsucObjcId>(objc_getClass("NSApplication"));
  NfsucObjcId app = cls ? NfsucObjcMsg0(cls, "sharedApplication") : nullptr;
  NfsucObjcId win = app ? NfsucObjcMsg0(app, "mainWindow") : nullptr;
  if (!win && app) win = NfsucObjcMsg0(app, "keyWindow");
  if (!win) {
    if (st->attempts > 200) CFRunLoopTimerInvalidate(timer);
    return;
  }
  const unsigned long mask = NfsucObjcULong0(win, "styleMask");
  // NSWindowStyleMaskFullScreen (1 << 14).  -[NSWindow isFullScreen] no longer
  // exists in the macOS 27 SDK, so the style mask is the reliable signal.
  if ((mask & (1UL << 14)) != 0) {
    if (st->requested) {
      std::cerr << "NFSUC_NATIVE_FULLSCREEN=active" << std::endl;
      st->requested = false;
    }
    CFRunLoopTimerInvalidate(timer);
    return;
  }
  if (st->requested) {
    if (++st->ticks_after_request > 40) {
      std::cerr << "NFSUC_NATIVE_FULLSCREEN=not_activated" << std::endl;
      CFRunLoopTimerInvalidate(timer);
    }
    return;
  }
  if ((mask & 1UL) == 0) {
    // Borderless SDL window: give AppKit a full-screen capable style first.
    NfsucObjcVoidULong(win, "setStyleMask:", mask | 15UL);
  }
  const unsigned long behavior = NfsucObjcULong0(win, "collectionBehavior");
  NfsucObjcVoidULong(win, "setCollectionBehavior:", behavior | (1UL << 7));
  NfsucObjcVoidId(win, "toggleFullScreen:", nullptr);
  st->requested = true;
  std::cerr << "NFSUC_NATIVE_FULLSCREEN=requested style_mask=" << mask << std::endl;
}
}  // namespace

static void ScheduleCursorAutoHide() {
  if (const char* env = std::getenv("NFSUC_HIDE_CURSOR"); env && std::string(env) == "0") {
    return;
  }
  static CursorAutoHideState state;
  CFRunLoopTimerContext ctx{};
  ctx.info = &state;
  CFRunLoopTimerRef timer = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 2.0, 0.15,
                                                0, 0, &CursorAutoHideTimer, &ctx);
  if (timer) {
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
  }
}

static void ScheduleNativeFullscreenPromotion() {
  if (const char* env = std::getenv("NFSUC_NATIVE_FULLSCREEN"); env && std::string(env) == "0") {
    return;
  }
  static FullscreenPromotionState state;
  CFRunLoopTimerContext ctx{};
  ctx.info = &state;
  CFRunLoopTimerRef timer = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 2.0, 0.25,
                                                0, 0, &FullscreenPromotionTimer, &ctx);
  if (timer) {
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
  }
}

class NfsucMetalApp : public rex::app::TitleApp {
 public:
  NfsucMetalApp() : TitleApp("nfsuc", kPPCImageConfig) {}

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    auto& files = title.GetFileSystem();
    if (std::getenv("NFSUC_METAL_DUMP_MOUNTS")) {
      for (const auto& m : files.GetMounts()) {
        std::cerr << "NFSUC_METAL MOUNT path='" << m.path
                  << "' src='" << m.source.string() << "'" << std::endl;
      }
    }
    if (const char* home = std::getenv("HOME")) {
      const fs::path guest_cache = fs::path(home) / "Library" / "Application Support" /
                                   "NFSUndercoverMetal" / "cache" / "guest_cache";
      std::error_code ec;
      fs::create_directories(guest_cache, ec);
      rex::filesystem::MountEntry entry;
      entry.path = "cache:";
      entry.type = rex::filesystem::ProviderType::kHostDirectory;
      entry.source = guest_cache;
      entry.flags = rex::filesystem::MountFlags::kWritable;
      (void)files.Mount(entry);
    }
    InstallGuestFiberHooks(title);
    return TitleApp::OnTitleLaunch(title);
  }

  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    std::cerr << "NFSUC_METAL TITLE EXIT reason="
              << rex::kernel::GetTitleExitReasonName(reason) << std::endl;
    TitleApp::OnTitleExit(reason);
  }
};

static int NfsucMetalMain(NfsucMetalApp& app, const rex::CLIArgList& args) {
  PrepareHostEnvironment();
  ConfigureMetalOptions();
  LockSettings();
  if (app.Init(args)) {
    InstallCrashSymbolizer();
    ScheduleNativeFullscreenPromotion();
    ScheduleCursorAutoHide();
    std::thread rss_thread(RssMonitor);
    if (app.LaunchTitle()) app.Run();
    g_rss_stop.store(true);
    rss_thread.join();
  }
  return app.Shutdown();
}

REX_TITLE_APP_MAIN(NfsucMetalApp, NfsucMetalMain)
