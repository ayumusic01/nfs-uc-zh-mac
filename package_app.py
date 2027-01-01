#!/usr/bin/env python3
"""Build the self-contained Metal/RemoteIO app for NFS Undercover.

ReXGlue 0.13.1 runtime + XeniOS direct Metal driver (librexgpu-xenos-metal)
+ RemoteIO audio, statically recompiled game code (0.16.1 codegen function
bodies to avoid the 0.13.1 bctr-switch codegen bug), embedded XSF ISO and HD
guest cache.  Writes /Applications/极品飞车12：无间风云(Metal版).app and
ad-hoc signs it.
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
APP_NAME = "极品飞车12：无间风云(Metal版)"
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

LAUNCHER = """#!/bin/sh
# Native macOS arm64 port of Need for Speed: Undercover (45410876, zh-TW).
# Statically recompiled Xbox 360 code (ReXGlue 0.13.1) + XeniOS direct Metal
# graphics driver + RemoteIO audio.  No emulator is involved.
set -e
MACOS_DIR="$(cd "$(dirname "$0")" && pwd)"
CONTENTS="$(cd "$MACOS_DIR/.." && pwd)"
export NFSUC_METAL_ISO="${NFSUC_METAL_ISO:-$CONTENTS/Resources/nfsuc_zh.iso}"
SUPPORT="$HOME/Library/Application Support/NFSUndercoverMetal"
GUEST_CACHE="$SUPPORT/cache/guest_cache"
if [ ! -f "$GUEST_CACHE/UI/SPLASHSCREEN.BIG" ] && [ -d "$CONTENTS/Resources/guest_cache" ]; then
  mkdir -p "$GUEST_CACHE"
  # Copy (not hardlink): the bundle is code-signed, so cache writes must never
  # touch files inside it.
  cp -R "$CONTENTS/Resources/guest_cache/." "$GUEST_CACHE/"
fi
# System Metal HUD (FPS / GPU / frame time overlay) is on by default; set
# NFSUC_METAL_HUD=0 to hide it.
defaults write com.native.nfsuc.undercover.metal MetalHUDForceEnabled -bool YES 2>/dev/null || true
if [ "${NFSUC_METAL_HUD:-1}" != "0" ]; then
  export MTL_HUD_ENABLED=1
else
  unset MTL_HUD_ENABLED
fi
LOG_DIR="$SUPPORT/logs"
mkdir -p "$LOG_DIR" "$SUPPORT"
# Run from the writable support directory so runtime logs written to the
# current directory never land inside the signed bundle.
cd "$SUPPORT"
exec "$MACOS_DIR/nfsuc" \\
  --gpu.driver=metal \\
  --apu.driver=remoteio \\
  --hid.mnk_mode=true \\
  --hid.shared_pads=true \\
  --log_file="$LOG_DIR/rexgpu-xenos-metal.log" \\
  "$@" >>"$LOG_DIR/nfsuc_metal_stderr.log" 2>&1
"""

PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>zh_TW</string>
  <key>CFBundleDisplayName</key><string>{name}</string>
  <key>CFBundleExecutable</key><string>launch.sh</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundleIdentifier</key><string>{bundle_id}</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>{name}</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>LSArchitecturePriority</key><array><string>arm64</string></array>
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

    launch_sh = macos / "launch.sh"
    launch_sh.write_text(LAUNCHER, encoding="utf-8")
    launch_sh.chmod(0o755)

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
