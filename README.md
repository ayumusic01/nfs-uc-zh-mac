# 极品飞车12：无间风云 — macOS Apple Silicon 原生移植版

将 Xbox 360 版《Need for Speed: Undercover / 极品飞车12：无间风云》（繁体中文，Title ID `45410876`，Content Type `00007000` GOD，语言 ID `8`）**静态重编译为 macOS arm64 原生可执行文件**，不使用 CPU 模拟器、不使用 JIT。

PowerPC 代码由 [ReXGlue](https://github.com/rexglue/rexglue-sdk) 预先翻译为 C++ 并编译成本机代码；图形通过 [XeniOS](https://github.com/xenios-jp/XeniOS) 的 Metal 后端（`librexgpu-xenos-metal.dylib`）直出 GPU；音频走 macOS RemoteIO；输入走 SDL3 HID。最终产物是一个自带全部游戏数据的 `.app`（约 8.8 GB），双击即玩。

> **本仓库不包含任何游戏文件**：没有 ISO、GOD、XEX、音频、贴图、缓存或已编译的游戏二进制。仓库只包含构建配方、宿主代码、兼容补丁和打包脚本。你需要自己拥有合法游戏副本，并按下面的步骤生成镜像与编译。
>
> 剧透式结论：整个移植最关键的一处是 ReXGlue `0.13.1` 代码生成器的 `bctr` 跳转表 bug（读档必崩），修复办法是用 `0.16.1` 的 codegen 只替换函数体，详见 [docs/PORTING-NOTES.md](docs/PORTING-NOTES.md)。

## 当前状态

| 项目 | 状态 |
| --- | --- |
| 平台 | macOS 15+，Apple Silicon（arm64），仅 Metal |
| 语言 / 存档 | 繁体中文（`kernel.user_language = 8`）；沿用 `~/Library/Application Support/nfsuc/user` 下的存档 |
| 启动 / 流程 | 标题画面 → 读档 → 开场过场（片头字幕、海面、警车追逐）→ 暂停地图 → 高速公路警匪追逐，可正常游玩 |
| 帧率 | 稳定 60 FPS（360 版 NTSC 60 Hz 垂直消隐节奏），GPU 约 13 ms/帧、占用约 70% |
| 帧节奏 / 垂直同步 | 与 XeniOS 2.4.12 默认一致：`--metal_allow_tearing=true`（不锁 CAMetalLayer vsync）+ `--framerate_limit=60 --framerate_limit_screen=true` 做 60 FPS 节拍器；重场景 GPU 单帧略超 16.7 ms 时平滑降帧而不是掉成 33 ms 阶梯（60 fps 时基本无撕裂） |
| 画质 | 原生 1280×720 渲染 + MetalFX 空间超分到 2560×1440 + FXAA + 16x 各向异性过滤（`--anisotropic_override=5`） |
| 音频 / 输入 | RemoteIO 低延迟音频；SDL3 HID 手柄，支持键鼠映射（`--hid.mnk_mode=true`） |
| 调试 HUD | 系统 Metal 性能 HUD（FPS / 帧时间 / GPU / MetalFX）**默认开启**；`NFSUC_METAL_HUD=0` 关闭 |
| 游戏模式 | 已声明 `LSApplicationCategoryType=games` + `GCSupportsGameMode` + `LSSupportsGameMode`，并自动进入原生全屏 Space；是否点亮由 macOS GamePolicy 决定（见「关于游戏模式」） |
| 应用 | `NFS Undercover.app`（应用名 / 菜单栏 / 窗口标题均为 ASCII，为游戏模式判定让路），bundle id `com.native.nfsuc.undercover.metal`，adhoc 签名；`CFBundleExecutable` 直接是 `nfsuc`（无脚本包装） |
| 日志 / 支持目录 | `~/Library/Application Support/NFSUndercoverMetal/`（`logs/`、`cache/`、`metadata/`），由宿主 `PrepareHostEnvironment()` 处理 |

## 架构一览

```
GOD 容器 (Data0000..Data0031, 5.1 GB)
   │  tools/god_extract.py            解析 SVOD 目录树，还原 89 个文件 / 5,420,757,184 字节
   ▼
game/{default.xex, Movies/, NFS/, $SystemUpdate/}
   │  tools/xex_unpack.c              XEX2：AES-128 解密 + LZX 解压 → default.xex.plain (25 MB)
   │  tools/make_iso.py               重封为 XSF 光盘镜像 nfsuc_zh.iso（88 个文件，5,413,652,480 字节）
   ▼
metal/generated/default/              ReXGlue codegen：约 11.96 万个 PPC → C++ 函数（243 个 .cpp）
   │  metal/patch_generated.py        为 sub_82AC8730 添加 SEH/fiber 恢复入口
   │  metal/tools_split_register.py   把 11.99 万条注册项拆成 48 个分片（否则 -O2 编译要 28 分钟）
   ▼
clang -O2 → metal/build/nfsuc         单个 102 MB arm64 可执行文件（含全部重编译游戏代码）
   ▼
package_app.py                       打包 ISO + 高清缓存 + 18 个运行时 dylib + launch.sh → .app
```

运行期结构：单进程、无模拟器。`nfsuc` 内部只有四类东西 —— 重编译后的游戏代码、ReX 运行时（xboxkrnl HLE、内存、线程/纤程）、XeniOS Metal GPU 驱动、音频/输入/文件系统适配。详见 [docs/PORTING-NOTES.md](docs/PORTING-NOTES.md)。

## 目录布局约定

本仓库就是项目根目录（`git clone` 后直接往里放生成物即可）：

```
<project>/                      # 本仓库
├── tools/
│   ├── god_extract.py          # GOD/SVOD 解包 → 文件树
│   ├── xex_unpack.c            # XEX2 解密解压（需 libmspack + OpenSSL）
│   ├── make_iso.py             # 文件树 → XSF ISO
│   └── extract_cache.py        # 还原 HD 缓存 guest_cache（需 FileNames.list，可选）
├── metal/
│   ├── CMakeLists.txt
│   ├── nfsuc_manifest.toml     # rexglue codegen 清单
│   ├── patch_generated.py      # 代码生成后补丁（SEH 恢复入口）
│   ├── tools_split_register.py # 注册表分片
│   ├── src/                    # main.cpp / game_fixes.cpp / game_fibers.cpp / register_chunks/
│   ├── generated/default/      # codegen 产物（生成物，不入库）
│   └── build/                  # 构建目录（不入库）
├── runtime/                    # 18 个运行期 dylib（不入库，来自 XeniOS/参考成品）
├── ref016/                     # 0.16.1 codegen 工作目录（生成物，不入库）
├── build_assets/               # make_icon.swift → AppIcon.icns（icns 不入库）
├── nfsuc_zh.iso                # 生成的 XSF 镜像（不入库）
└── package_app.py              # 打包自包含 .app
```

## 环境准备

- Apple Silicon Mac，macOS 15 或更高；Xcode 命令行工具（`xcode-select --install`）；`cmake` + `ninja`；Python 3
- [ReXGlue 0.13.1](https://github.com/rexglue/rexglue-sdk/releases/tag/v0.13.1) macOS arm64 SDK，解压到 `sdk/0.13.1/mac-arm64/`（需含 `bin/rexglue`、`lib/cmake/rexglue`、`lib/librex*.dylib`）
- ReXGlue **0.16.1** macOS arm64 SDK，解压到 `sdk/0.16.1/mac-arm64/`（只用来跑 codegen）
- 18 个运行期 dylib 放进 `runtime/`（`librexgpu-xenos-metal.dylib` 必须是 0.13.1 ABI，其余 `librex*.dylib`、`libSDL3.0.dylib`、`libTracyClient.dylib` 取自 XeniOS 或参考成品 app 的 `Contents/MacOS`；完整列表见 `package_app.py` 的 `REQUIRED_LIBS`）
- [libmspack](https://github.com/kyz/libmspack) 源码（编译 `xex_unpack` 用）与 OpenSSL 头文件（`brew install openssl@4`）
- 自备的合法游戏副本：GOD 目录，内含头文件 `1039415210661CBBC9E4` 与 `1039415210661CBBC9E4.data/Data0000..Data0031`

校验用哈希（`default.xex`）：

| 文件 | 大小 | SHA-256 |
| --- | --- | --- |
| `default.xex`（GOD 内原始加密 XEX） | 6,914,048 | `bca3ede82060ab9a03e12cbaf3930fbdb4f6c6dc199176d7d23ca6d2d4bf9fde` |
| `default.xex.plain`（解密解压后） | 25,034,752 | `61725cc2a2080c8d15b9729787931111ab1eecc999ad0aee304a9094c0f7d646` |

## 构建步骤

以下命令都在项目根目录执行。

### 1. 解包 GOD，得到文件树

```sh
python3 tools/god_extract.py /path/to/NFSUC game
# title=45410876 content_type=00007000 layout=XSF data_files=32 ...
# entries=92 files=89 bytes=5420757184
```

### 2. 解密解压 XEX，并重封 ISO

```sh
# 编译 xex_unpack（libmspack 放 third_party/libmspack，路径按需调整）
cc -O2 -I third_party -I /opt/homebrew/opt/openssl@4/include \
   tools/xex_unpack.c \
   third_party/libmspack/mspack/lzxd.c \
   third_party/libmspack/mspack/system.c \
   third_party/libmspack/mspack/crc32.c \
   -L /opt/homebrew/opt/openssl@4/lib -lcrypto -o tools/xex_unpack

./tools/xex_unpack game/default.xex game/default.xex.plain

# 生成 ISO 用的源树：拷贝 game/ 但去掉 default.xex.plain
mkdir -p iso_src && ditto game iso_src && rm -f iso_src/default.xex.plain
python3 tools/make_iso.py iso_src nfsuc_zh.iso
# wrote nfsuc_zh.iso (5413652480 bytes, 88 files, root=36)
```

> `default.xex` 必须保留**原始加密版**，ReXGlue 的 entrypoint 只有加 `.plain` 会报 `Unknown module magic 4D5A9000`；`.plain` 只用于人工核对与补丁分析。

### 3. ReXGlue 0.13.1 codegen（生成骨架）

```sh
REX013="$PWD/sdk/0.13.1/mac-arm64"
(cd metal && "$REX013/bin/rexglue" codegen nfsuc_manifest.toml)
```

产物落在 `metal/generated/default/`：243 个 `nfsuc_recomp.N.cpp`、243 个 `nfsuc_funcs.N.h`、`nfsuc_init.{h,cpp}`、`nfsuc_pch.h`、`nfsuc_register.cpp`、`sources.cmake` 等。

### 4. 用 ReXGlue 0.16.1 的 codegen 函数体替换（修复 `bctr` 跳转表 bug）

0.13.1 生成的函数体里，`switch` 形式的 `bctr` 跳转表只输出 `case 0`，`case 1..4` 落入 `default: __builtin_trap()`，游戏读到存档后走分支即触发 `SIGTRAP`（退出码 133）。0.16.1 的 codegen 输出完整跳转表，两版的函数集合、PCH 完全一致，因此可以只换函数体：

```sh
REX016="$PWD/sdk/0.16.1/mac-arm64"
mkdir -p ref016/src && cp metal/nfsuc_manifest.toml ref016/
(cd ref016 && "$REX016/bin/rexglue" codegen nfsuc_manifest.toml)

# 只拷带编号的 recomp / funcs 文件，保留 0.13.1 的 init / register / nfsuc_funcs.h / pch
cp ref016/generated/default/nfsuc_recomp.*.cpp metal/generated/default/
cp ref016/generated/default/nfsuc_funcs.*.h  metal/generated/default/
```

### 5. 生成后补丁与注册表分片

```sh
cd metal
python3 patch_generated.py generated/default   # 给 sub_82AC8730 加 SEH/fiber 恢复入口（幂等）
python3 tools_split_register.py 48             # 11.99 万条 SetFunction 拆成 48 个分片
cd ..
```

### 6. 编译链接

```sh
REX013="$PWD/sdk/0.13.1/mac-arm64"
cmake -S metal -B metal/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -Drexglue_DIR="$REX013/lib/cmake/rexglue" \
  -DREXGLUE_RECOMP_OPTIMIZATION=O2
ninja -C metal/build -j8
# 8 核约 2 分 10 秒，产出 metal/build/nfsuc（约 102 MB）
# 确认最低系统版本已降到 15.0（不写部署目标时 clang 会按当前系统 27.x 链接，
# 朋友机器上的 macOS 15/16 会拒绝加载）：
otool -l metal/build/nfsuc | grep -A4 LC_BUILD_VERSION
```

### 7. 可选：还原高清缓存（`guest_cache`）

Xbox 360 版会把部分高清资源缓存到硬盘，文件名是按 EA 路径哈希（`h = 33*h + byte`，大写）索引的。若能从 NFS 安装里拿到 `FileNames.list`，可以还原：

```sh
python3 tools/extract_cache.py --game-root game \
  --names /path/to/FileNames.list \
  --out "$HOME/Library/Application Support/NFSUndercoverMetal/cache/guest_cache"
```

拿不到也没关系：不打包缓存时游戏首次运行会自行重建（首次加载更慢、画质按运行时生成的缓存为准）。已有缓存约 3.6 GB。

### 8. 图标与打包

```sh
cd build_assets && swift make_icon.swift icon_1024.png           # 画 1024 底图
# 用 sips 生成全尺寸 iconset，再 iconutil -c icns AppIcon.iconset -o AppIcon.icns
cd .. && python3 package_app.py
# 生成 /Applications/NFS Undercover.app 并 adhoc 签名
```

`package_app.py` 会把 `metal/build/nfsuc`、18 个 dylib、`nfsuc_zh.iso`、`guest_cache`、`AppIcon.icns` 一起塞进 `.app`，`CFBundleExecutable` 直接指向 `nfsuc`（不再用 shell 包装脚本：包装脚本 `exec` 别的二进制会让 LaunchServices / gamepolicyd 对"游戏进程"的识别与游戏模式失效），结尾 `codesign --force --sign -`。

## 运行与调试

直接双击 `.app` 即可。启动行为由宿主 `main.cpp` 的 `PrepareHostEnvironment()` 完成（不再有 `launch.sh`）：

- 首次运行把 `Contents/Resources/guest_cache` **拷贝**（不是硬链接，避免写缓存破坏代码签名）到 `~/Library/Application Support/NFSUndercoverMetal/cache/guest_cache`
- 默认 `setenv("MTL_HUD_ENABLED", "1")` 打开系统 Metal HUD
- `stdout/stderr` 重定向到 `~/Library/Application Support/NFSUndercoverMetal/logs/nfsuc_metal_stderr.log`（`NFSUC_NO_LOG_REDIRECT=1` 可禁用）
- 以普通窗口启动（`ui.fullscreen=false`），约 2 秒后由 CFRunLoop 定时器把窗口 `toggleFullScreen:` 进原生全屏 Space（这是系统启用游戏模式的前提）
- 存档在 `~/Library/Application Support/nfsuc/user/...`（`app.root` 未变，可与旧进度共用）
- 驱动自己的 `rexgpu-xenos-metal.log` 也被重定向到 `~/Library/Application Support/NFSUndercoverMetal/logs/`（宿主在 `PrepareHostEnvironment()` 里预先加载驱动并把其导出 cvar `cvars::log_file` 指到该目录），所以运行不再往 `.app` 包里写文件，`codesign --verify --deep --strict` 在运行前后都保持有效

可用环境变量：

| 变量 | 作用 |
| --- | --- |
| `NFSUC_METAL_HUD=0` | 关闭系统 Metal HUD（默认开） |
| `NFSUC_NATIVE_FULLSCREEN=0` | 不自动进入原生全屏 Space（保留无边框窗口，游戏模式不会开启） |
| `NFSUC_NO_LOG_REDIRECT=1` | 不把 stdout/stderr 重定向到日志文件（从终端调试用） |
| `NFSUC_HIDE_CURSOR=0` | 不自动隐藏系统鼠标光标（默认：游戏为前台应用时隐藏，切到别的应用自动恢复） |
| `NFSUC_METAL_ISO=/path/x.iso` | 覆盖游戏镜像路径（默认用 `.app` 自带的） |
| `REX_METAL_OPTIONS` | 追加 / 覆盖 Metal 驱动参数（默认见 `main.cpp`：`--async_shader_compilation=true --metal_prebuild_stored_pipelines=true --metal_presenter_use_metalfx=true --postprocess_antialiasing=fxaa --anisotropic_override=5 --occlusion_query=fast --metal_allow_tearing=true --framerate_limit=60 --framerate_limit_screen=true`；追加在基线之后，同名参数后者生效） |
| `NFSUC_GPU_DRIVER=vulkan` | 诊断用：改用 Vulkan（MoltenVK）驱动 |
| `NFSUC_PAD_FILE=/tmp/pad.txt` | 自动化测试：从文件读 16 位十六进制按键掩码注入手柄（`0010`=START，`1000`=A，`2000`=B…） |
| `NFSUC_TRACE_FILES=1` / `NFSUC_TRACE_EXIT=1` / `NFSUC_TRACE_HOOKS=1` / `NFSUC_TRACE_INPUT=1` / `NFSUC_TRACE_FIBER=1` / `NFSUC_TRACE_STATE=1` / `NFSUC_METAL_DUMP_MOUNTS=1` 等 | 各类跟踪输出到 stderr 日志 |

日志里的 `Strip merge: tiling session 0 of the frame failed …` 是 Xenos tiled 渲染目标在 Metal 上的预期降级提示，不是错误；`RSS_MB` 是宿主内存占用。旧版曾出现的 `__imp__sub_82633FD8+348` / `EXC_BAD_ACCESS` 是 GPU 写监视的可恢复页保护异常，同样是干扰项（详见 PORTING-NOTES）。

## 实测数据

- 标题画面与游戏中稳定 60.0 fps；Metal HUD 显示 Frame Interval 16.67 ms、GPU 13.25 ms、App 内存约 1.13 GB
- MetalFX 1280×720 → 2560×1440，FXAA，16x 各向异性过滤
- 宿主 RSS 约 780 MB；`.app` 8.8 GB（ISO 5.4 GB + 缓存 3.6 GB）；`nfsuc` 102 MB
- 全量编译（8 核，-O2）约 2 分 10 秒；`.app` 启动到标题画面约 25 秒

## 关于游戏模式（Game Mode）

macOS 的游戏模式由系统（`gamepolicyd`）决定，应用侧只需满足 Apple 文档列出的条件：

1. `Info.plist` 里 `LSApplicationCategoryType = public.app-category.games`；
2. `GCSupportsGameMode = true`（macOS 14+）与新的 `LSSupportsGameMode = true`（macOS 26+）；
3. 应用以**原生全屏 Space**（绿色按钮那种）全屏、处于最前台 —— 无边框满屏窗口不算；
4. 游戏进程就是应用 bundle 的可执行文件（不能再套一层 `launch.sh` 去 `exec nfsuc`，否则会被当成"启动器 + 外部进程"）。

本移植已全部满足：Info.plist 写入上述三个键，应用名、`CFBundleName`、`CFBundleDisplayName` 与窗口标题统一用 ASCII 的 `NFS Undercover`（实测中文 `CFBundleName` 会阻止游戏模式点亮，因此放弃中文命名）；宿主在启动 2 秒后调用 AppKit `toggleFullScreen:` 进入原生全屏；bundle 可执行文件直接是 `nfsuc`。

实测（macOS 27.3 / MacBook Air M4）：
- 同一份 `.app` 复制到 `/tmp`（或带审计隔离的新路径）双击运行 → Metal HUD 显示 **Game Mode: On**，稳定 60 fps；
- 装机在 `/Applications/NFS Undercover.app` 的这份（全部改为 ASCII 名称后复测）→ 上述条件、系统登记（`lsregister` 显示 `Game Mode: capable` / `Game Mode: capable can-change`）全部满足，但 HUD 仍显示 **Game Mode: Off**，系统没有给出可见原因。说明这是 macOS GamePolicy 侧对 `/Applications` 中 adhoc 签名应用的额外判定，应用侧无法再强制（要真正点亮需 Developer ID 签名并公证）。功能上影响很小：本游戏本身锁 60 fps 垂直同步，GPU 每帧仅 7–17 ms，无游戏模式也能稳定满帧。

## 分享给朋友

`.app` 是自包含的，但它是 adhoc 签名（未经 Apple 公证），跨机器分发有两个注意点：

- **系统与硬件**：仅 arm64（Apple Silicon），macOS 15.0 及以上（`nfsuc` 的最低系统版本，已用 `-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0` 固定）；朋友机器需预留约 15 GB 空间（应用 8.8 GB + 首次启动拷贝 3.6 GB 缓存 + 存档），不需要任何额外依赖（只链接系统框架）。
- **必须按应用包成 dmg 传**，保留包内权限与结构；仓库自带打包脚本（`.app` + `Applications` 快捷方式 + 使用说明，UDBZ 最高压缩）：

  ```sh
  ./tools/make_dmg.sh ~/Desktop/"NFS Undercover.dmg"
  # 等价于：ditto -c -k --keepParent "/Applications/NFS Undercover.app" ... 也可，但推荐 DMG
  ```

- **Gatekeeper**：收到后先解压到 `/Applications`，再**右键 → 打开 → 仍要打开**（macOS 15 需到「系统设置 → 隐私与安全性 → 仍要打开」确认一次）；或先去掉隔离标记：

  ```sh
  xattr -dr com.apple.quarantine "/Applications/NFS Undercover.app"
  ```

- **首次启动**：先把 3.6 GB 高清缓存拷贝到 `~/Library/Application Support/NFSUndercoverMetal/cache/guest_cache`，会黑屏 30–60 秒再出画面，属正常。
- **存档**：每台机器各自新建（已验证全新用户目录下首次启动会自动创建新档并进入开场流程）；不会带上你的存档。

## 发布用 DMG（已验证）

- 产物：`~/Desktop/NFS Undercover.dmg`，格式 **UDBZ**（HFS+ + bzip2 -9，`hdiutil` 提供的最高压缩率只读格式），**6.75 GB**（7,243,407,047 字节；`.app` 为 8.8 GB，缩小约 24%），SHA-256 `dae00494b9c799b8f6e1536bfcc3f5f488a47547626e2ef66148a328e470ad8e`。
- 内容：`NFS Undercover.app`、`Applications -> /Applications` 快捷方式（可直接拖放安装）、`使用说明.txt`（UTF-8，含安装/Gatekeeper/首次启动/可选开关）。
- 该 DMG 已包含「复杂场景掉帧修复」的 `nfsuc`（`occlusion_query=fast` / `async_shader_compilation=true` / `metal_allow_tearing=true` + `framerate_limit=60`），已验证卷内 `nfsuc` SHA-256 与 `/Applications` 安装版一致、`hdiutil verify` 通过。
- 打包脚本：`tools/make_dmg.sh`（APFS clone 暂存 → `hdiutil create -volname "NFS Undercover" -srcfolder … -fs HFS+ -format UDBZ`）。
- 验证（本机模拟「另一台电脑」）：
  - `hdiutil verify` 校验 CRC32 通过；
  - 只读挂载后 `codesign --verify --deep --strict` 通过（`valid on disk` / `satisfies its Designated Requirement`）；
  - 从只读挂载卷用 `ditto` 复制 `.app` 到全新 Applications 目录（约 5 分 45 秒），再用全新空 `HOME` 启动：自动把 3.6 GB 缓存复制到新用户目录，日志出现 `NFSUC_WINDOW_TITLE=set` / `NFSUC_NATIVE_FULLSCREEN=active`，画面进入标题/载入画面并稳定 **60.00 fps**（2560×1440，MetalFX 1280×720→2560×1440，GPU 12.73 ms，App 1.15 GB）；应用目录内不产生任何文件，`codesign --verify --deep --strict` 仍通过。
- 说明：UDBZ 顺序读约 17–25 MB/s（bzip2 解压开销），所以首次从 DMG 拖入「应用程序」约需 5–6 分钟；装好之后从本机磁盘运行与 DMG 无关，帧率不受影响。

## 已知问题

- 应用未经 Apple 公证：从网络下载的 DMG 首次打开需右键「打开」或去隔离标记（见「分享给朋友」），应用本身为 adhoc 签名。
- 在 `/Applications` 内以 adhoc 签名运行时，系统 Metal HUD 仍显示 `Game Mode: Off`（应用侧条件已全部满足，详见「关于游戏模式」）；不影响 60 fps 游玩。
- `.app` 8.8 GB，构建时需要预留约 20 GB 空间（`game/` 5.1 GB + `iso_src/` 5.1 GB + ISO 5.4 GB + 构建目录）。
- 已存管线由 `--metal_prebuild_stored_pipelines=true` 在启动时预建；遇到全新着色器时走异步编译（`--async_shader_compilation=true`），个别新特效可能晚几帧出现，但不会阻塞比赛帧。

## 许可与致谢

- 本仓库代码以 MIT 许可发布，见 [LICENSE](LICENSE)
- [ReXGlue](https://github.com/rexglue/rexglue-sdk)（Xbox 360 → C++ 静态重编译框架）
- [XeniOS](https://github.com/xenios-jp/XeniOS)（Metal 后端、RemoteIO 音频）
- [Xenia](https://github.com/xenia-project/xenia)（GOD/SVOD 容器格式与 Xenos 命令参考）、[libmspack](https://github.com/kyz/libmspack)
- [ayumusic01/nfs-the-run-mac](https://github.com/ayumusic01/nfs-the-run-mac)（极品飞车16 移植配方，本项目的宿主与打包结构参照）
