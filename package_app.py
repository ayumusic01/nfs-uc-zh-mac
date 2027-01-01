#!/usr/bin/env python3
"""Build the self-contained Metal/RemoteIO app for NFS Undercover.

ReXGlue 0.13.1 runtime + XeniOS direct Metal driver (librexgpu-xenos-metal)
+ RemoteIO audio, statically recompiled game code (0.16.1 codegen function
bodies to avoid the 0.13.1 bctr-switch codegen bug), embedded XSF ISO and HD
guest cache.  Writes /Applications/NFS Undercover.app and ad-hoc signs it.
All bundle names stay ASCII on purpose: a non-ASCII CFBundleName kept macOS
from granting Game Mode to the app.
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "metal" / "build"
RUNTIME = ROOT / "runtime"
ISO = ROOT / "nfsuc_zh.iso"
ASSETS = ROOT / "build_assets"
ICON = ASSETS / "AppIcon.icns"
GUEST_CACHE = (
    Path.home() / "Library" / "Application Support" / "NFSUndercoverMetal" / "cache" / "guest_cache"
)
APP_NAME = "NFS Undercover"
APP = Path("/Applications") / (APP_NAME + ".app")
BUNDLE_ID = "com.native.nfsuc.undercover.metal"

# Runtime libraries that must sit next to the executable.
REQUIRED_LIBS = [
    "libSDL3.0.dylib",
    "libTracyClient.dylib",
    "librexapp.dylib",
    "librexapu-remoteio.dylib",
    "librexapu-sdl3.dylib",
    "librexapu.dylib",
    "librexbase.dylib",
    "librexfilesystem.dylib",
    "librexgpu-xenos-metal.dylib",
    "librexgpu.dylib",
    "librexhid-sdl3.dylib",
    "librexhid.dylib",
    "librexkernel.dylib",
    "librexppc.dylib",
    "librexui-sdl3.dylib",
    "librexui.dylib",
    "librexxam.dylib",
    "librexxbdm.dylib",
]

# The bundle executable is the game binary itself (no shell wrapper): a wrapper
# that execs a different binary prevents macOS Game Mode from activating.

PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>zh_TW</string>
  <key>CFBundleDisplayName</key><string>{name}</string>
  <key>CFBundleExecutable</key><string>nfsuc</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundleIdentifier</key><string>{bundle_id}</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>{name}</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>LSArchitecturePriority</key><array><string>arm64</string></array>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>GCSupportsGameMode</key><true/>
  <key>LSSupportsGameMode</key><true/>
  <key>LSMinimumSystemVersion</key><string>15.0</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
"""


def run(cmd):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


def main() -> int:
    binary = BUILD / "nfsuc"
    if not binary.is_file():
        raise SystemExit(f"missing native binary: {binary}")
    if not ISO.is_file():
        raise SystemExit(f"missing XSF ISO: {ISO}")
    if not ICON.is_file():
        raise SystemExit(f"missing icon: {ICON}")
    for lib in REQUIRED_LIBS:
        if not (BUILD / lib).is_file() and not (RUNTIME / lib).is_file():
            raise SystemExit(f"missing runtime library: {lib}")

    if APP.exists():
        shutil.rmtree(APP)
    macos = APP / "Contents" / "MacOS"
    resources = APP / "Contents" / "Resources"
    macos.mkdir(parents=True)
    resources.mkdir(parents=True)

    shutil.copy2(binary, macos / "nfsuc")
    for lib in REQUIRED_LIBS:
        src = BUILD / lib if (BUILD / lib).is_file() else RUNTIME / lib
        shutil.copy2(src, macos / lib)
    (macos / "rexgpu-xenos-metal.log").unlink(missing_ok=True)

    (APP / "Contents" / "Info.plist").write_text(
        PLIST.format(name=APP_NAME, bundle_id=BUNDLE_ID), encoding="utf-8"
    )

    print("bundling XSF ISO (5.0 GiB)...", flush=True)
    shutil.copy2(ISO, resources / "nfsuc_zh.iso")

    if GUEST_CACHE.is_dir() and (GUEST_CACHE / "UI" / "SPLASHSCREEN.BIG").is_file():
        print("bundling HD guest cache (3.6 GiB)...", flush=True)
        run(["ditto", GUEST_CACHE, resources / "guest_cache"])
    else:
        print("WARNING: guest cache not found; game will recreate it", file=sys.stderr)

    shutil.copy2(ICON, resources / "AppIcon.icns")

    codesign = subprocess.run(
        ["codesign", "--force", "--sign", "-", str(APP)],
        capture_output=True, text=True,
    )
    if codesign.returncode != 0:
        print("codesign:", codesign.stderr.strip(), file=sys.stderr)
        return 1

    print(f"created {APP}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
