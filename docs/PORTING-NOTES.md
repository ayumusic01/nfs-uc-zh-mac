# 移植技术笔记：NFS Undercover (Xbox 360, 45410876) → macOS arm64

本文记录这次移植的技术细节、排查过的坑，以及这些方案背后的原因。

## 1. 输入数据

### 1.1 GOD / SVOD 容器

GOD 是 Xbox 360 的数字发行格式（Content Type `00007000`）。目录里有一个 45 KB 的头文件和 `头文件.data/Data0000..Data0031`：

- 头文件记录 content type、title id、数据文件数、起始数据块等元信息。
- 数据是 **SVOD（split VOD）**：每块 4 KB（`0x800`），按文件切成 `BLOCKS_PER_FILE = 0x14388` 块一段，每个数据文件开头有若干层哈希表（L0/L1，各 `0x1000` 字节），所以 `block → 字节偏移` 要按段号和哈希表数量换算。
- 目录本身也是块流里的**二叉搜索树**：每个节点是 `node_l, node_r, data_block, length, attributes, name_len` + 名字。`tools/god_extract.py` 按中序遍历还原出完整路径树。
- 魔数 `MICROSOFT*XBOX*MEDIA` 出现的位置决定布局：`0x2000` = EGDF，`0x12000` = XSF（本游戏），`0xD000` = SingleFile。

结果：92 个条目，89 个文件，合计 5,420,757,184 字节（`$SystemUpdate/`、`Movies/` 多语言 .vp6、`NFS/` 资源、`default.xex`）。

### 1.2 XEX2

`default.xex`（6.9 MB 加密）是 XEX2 容器：头部明文描述各段，正文用 AES-128-CBC（每段有对应会话密钥）加密、LZX 压缩。`tools/xex_unpack.c` 用 OpenSSL 解密（AES ECB/CBC 解会话密钥）后用 libmspack 的 `lzxd` 解压成 25 MB 的明文 `.plain`。

注意：`rexglue codegen` 的 manifest 里必须指向**加密原版** `default.xex`（`game_root` 下），传 `.plain` 会报 `Unknown module magic 4D5A9000`（它自己会解密，且按 XEX 魔数检查）。

### 1.3 XSF ISO 重封

游戏运行时要读"光盘"，所以把解出的树重新封成 XSF 镜像（`tools/make_iso.py`）：

- 扇区 0：XSF 头（`XSF\x1a\x00\x04\x00\x00`）
- 扇区 32：`MICROSOFT*XBOX*MEDIA` 描述符，`+0x14` 处放根目录扇区与字节长度
- 扇区 36 起：目录表与 2048 对齐的文件数据

产出 `nfsuc_zh.iso`：5,413,652,480 字节，88 个文件。这个 ISO 就是 `.app/Contents/Resources/nfsuc_zh.iso`，作为 `game_root` 挂进 ReXGlue 的虚拟文件系统（只读）。

### 1.4 HD 缓存 `cache:\`

NFS Undercover 有个"安装到硬盘"的缓存机制，存进 `cache:\`。内容在 `NFS/ZDIR.BIN` 里索引，每条 24 字节：

```
u32 name_hash; i32 archive_id; u32 local_offset_blocks; u32 total_offset; i32 size; u32 checksum;
```

负载在 `NFS/NAMES.HOO` 列出的 21 个归档文件里，偏移 = `local_offset_blocks << 11`。文件名是按路径的哈希：

```
h = 0xFFFFFFFF
for byte in path.upper(): h = (33 * h + byte) & 0xFFFFFFFF
```

`tools/extract_cache.py` 用 `FileNames.list`（来自 Ekey/NFS.BIN.Tool 的人类可读路径表）反查哈希并还原整棵树。有两个坑：

- `FileNames.list` **没有** `PermTracks\L8R_MW2.bun`（`20PERMTR.BIN`），但 ZDIR 里有它的条目；必须手工补上这个映射，不能用别的 `.bun` 顶替，否则游戏校验 chunk 链时崩。
- 拿不到 `FileNames.list` 时，可以直接把小时候游戏自己生成的 `guest_cache`（3.6 GB）打包进 `.app`，首次启动拷贝到支持目录即可。

## 2. 静态重编译管线

### 2.1 codegen

`rexglue codegen` 读加密 XEX，定位 PPC 代码段，做递归反汇编，为每个函数生成：

```cpp
DEFINE_REX_FUNC(sub_8275BF88) {
  REX_FUNC_PROLOGUE();
  ...
  ctx.r3.u64 = ctx.r4.u64 + ctx.r5.u64;
  REX_STORE_U32(ctx.r3.u32 + 0x10, ctx.r6.u32);
  ...
}
```

规模（0.13.1 与 0.16.1 均为）：243 个 `nfsuc_recomp.N.cpp`，合计 **119,561** 个函数；`nfsuc_register.cpp` 里 **119,917** 条 `SetFunction` 注册；`nfsuc_init.cpp` 约 31.7 万条映射记录。

### 2.2 核心坑：0.13.1 的 `bctr` 跳转表生成 bug

现象：Metal 版进入存档后必崩，退出码 133（`SIGTRAP`），`__builtin_trap()`。

排查过程被一个"假现场"带偏了很久：lldb 总是停在 `__imp__sub_82633FD8+348` 的 `strh w10,[x9,#0x10]`，`EXC_BAD_ACCESS`，地址 `0x70bfc86010`。这其实是 Xenos 的**物理页写监视**机制：驱动把某些 guest 物理页 `mprotect` 成只读，靠信号捕获写操作、回收缓存并恢复权限。用条件断点盯 `__mprotect` 就看到了这条 `EnableAccessCallbacks` → `ProtectLocked` 的路径。它可恢复、不致命，真正让进程死掉的是后面另一个信号。

排除驱动因素：同一个 0.13.1 二进制换成 Vulkan/MoltenVK 驱动，同样在 `sub_8275BF88` 处 133 崩溃。

最终定位：把崩溃报告里的宿主 PC 符号化后落在 `sub_8275BF88`；查它对 `bctr` 的处理，0.13.1 生成的 switch 是：

```cpp
switch (ctx.ctr.u32) {
  case 0: goto loc_...; break;
  default: __builtin_trap();   // case 1..4 被丢了
}
```

而 0.16.1 生成的是完整的 5 个 case。两版的函数名集合、映射表（`kPPCFuncMappings`）与 PCH 完全一致，于是采取最小侵入修法：**保留 0.13.1 的 SDK、运行时、PCH、init/register，只把 0.16.1 生成的 243 个 `nfsuc_recomp.N.cpp` 和 243 个 `nfsuc_funcs.N.h` 覆盖进来**，再重跑种子补丁。修复后读档、过场、实际比赛全部稳定。

### 2.3 生成后补丁：SEH / 纤程恢复点

游戏用 `sub_82D335D0` 做非局部上下文切换（360 版的 setjmp/longjmp）：恢复保存的 r1/LR/CR/FPR/VMX 后直接跳到保存的 LR，不返回调用者。ReXGlue 的 `RtlUnwind` / `__C_specific_handler` 是桩，所以 ReX 的 C++ 调用栈和 guest 的 PPCContext 会对不上。

方案（`metal/src/game_fibers.cpp`）：把这种切换包装成宿主 C++ 异常，在最外层 guest 入口帧捕获；中间所有重编译帧正常展开，再用恢复后的上下文进入目标 guest 函数。目标地址是一个"函数中间的标签"而不是 `PPCFunc` 时，`sub_82AC8730` 需要额外入口 —— 这就是 `metal/patch_generated.py` 做的事：

1. 把 `sub_82AC8730` 改成 `sub_82AC8730_impl(ctx, base, resume_at_82AC8784)`；
2. 在序言（栈帧分配 `-2112(r1)`）**之后**插入 try/catch 循环，避免恢复上下文时重复分配栈导致 256 KiB guest 栈耗尽；
3. 导出 `sub_82AC8730_resume_82AC8784`，让纤程钩子能按地址找到入口。

脚本是幂等的，重复跑不会破坏已补丁的树。

### 2.4 编译瓶颈：119,917 条注册

`nfsuc_register.cpp` 是一个函数里 11.99 万行 `registrar->SetFunction(0x82xxxxxx, &sub_82xxxxxx)`，clang -O2 单文件编译要 28 分钟以上（且 -O0/-O1 会与 PCH 的 `__OPTIMIZE__` 定义冲突）。

办法：`metal/tools_split_register.py` 把它按行切成 N 个 `src/register_chunks/nfsuc_register_chunk_i.cpp`，原文件改写成只调用这 N 个分片的调度器；`CMakeLists.txt` 用 `file(GLOB ...)` 把分片纳入 `nfsuc_recompiled` 目标。8 核 `-j8` 全量构建 2 分 10 秒。

### 2.5 宿主对 ReX 内核的补丁

- `metal/src/game_fixes.cpp`：拦截 `XQueryInformationFile` 的若干 class（ReX 内核没实现），返回正确结构避免游戏读未初始化缓冲；提供 `NFSUC_PAD_FILE` 按键注入、若干菜单/存档兼容钩子与挂钩跟踪。
- `metal/src/game_fibers.cpp`：上面的纤程/SEH 机制，并安装最外层 guest 入口的异常捕获点。
- `metal/src/main.cpp`：设置语言/地区（`kernel.user_language=8`、`kernel.user_country=103`）、`game_root`、`app.root`/缓存路径、Metal 选项、信号诊断（`SIGSEGV/SIGBUS/SIGABRT/SIGTRAP/SIGILL` 符号化打印 PC + 调用栈）、RSS 监控。

## 3. 图形：Xenos → Metal

- **命令流**：游戏向 GPU 提交的是 Xbox 360 的 PM4 命令包（绘制、同步、常量、纹理、EDRAM 写回），而不是 Vulkan/D3D 调用。`librexgpu-xenos-metal.dylib` 解析这些包并转换成 Metal 编码器调用：创建纹理/缓冲、渲染管线状态（MRT、混合、深度、模板、采样状态）、render pass、以及 EDRAM 模拟。
- **着色器**：Xenos 使用非标准 GPU 微码（顶点/像素着色器各一套 ISA）。驱动把微码反汇编并翻译成 Metal 着色器（AIR），首次使用时编译；宿主用 `--metal_prebuild_stored_pipelines=true --async_shader_compilation=true`（对齐 XeniOS 2.4.12 默认）预建已存管线，新着色器后台异步编译，避免比赛中途阻塞。
- **tiling / EDRAM**：360 的 10 MB EDRAM 与 32×32 tile 在 Metal 上用 offscreen target + resolve 模拟。日志里的 `Strip merge: tiling session 0 of the frame failed 4 times in a row (a strip-own resolve not from one strip-merged render target)` 就是遇到无法合并的 tiling 组合时退回常规路径，属于预期行为。
- **呈现**：guest 输出 1280×720 → `metal_presenter_use_metalfx=true` 做 MetalFX 空间超分到请求尺寸（2560×1440 窗口/全屏）→ `postprocess_antialiasing=fxaa` → `CAMetalLayer` 上屏。
- **帧节奏**：驱动的 `metal_allow_tearing` 选项描述是 "Disable CAMetalLayer vsync…"。最初宿主按 NFS16 配方写死 `--metal_allow_tearing=false`（严格垂直同步）；后来排查复杂场景掉帧时发现这会和 XeniOS 的表现不一致，已改为 XeniOS 2.4.12 默认组合 `--metal_allow_tearing=true --framerate_limit=60 --framerate_limit_screen=true`（详见第 13 节）。
- **系统 Metal HUD**：`MTL_HUD_ENABLED=1` 环境变量让 Metal 框架自己画性能叠加层（不需要游戏/驱动支持），实测显示 FPS、Frame Interval、GPU ms、MetalFX 缩放来源。

## 4. 内存与访存异常

- guest 物理内存是一整块 `mmap` 的虚拟区间，guest 的 32 位物理地址经固定基址（如 `0x7000000000` 量级）翻译后由宿主直接访问，因此重编译代码里的 `REX_LOAD_*`/`REX_STORE_*` 就是一次带偏移的普通访存。
- 驱动需要知道 GPU 何时写了某块内存（片元/纹理写回），于是对相关页调用 `EnableAccessCallbacks`：`mprotect(PROT_READ)`，捕获 `SIGSEGV` → 在 `HandleAccessViolation` 里触发回调、恢复权限、再执行那条指令。这就是为什么 lldb 里常见 `sub_82633FD8` 里的写只读页异常 —— 它是正常的、可恢复的。
- ReX 在宿主里注册信号处理器链，把 `SIGSEGV/SIGBUS` 先交给内存回调处理，未处理才会走宿主自己的崩溃诊断（`NFSUC_METAL_SIGNAL=` / `NFSUC_METAL_CRASH_PC=` 输出）。

## 5. 排查与验证工具

- `NFSUC_TRACE_EXIT=1`：`main.cpp` 拦截 `exit/_exit` 并打印 `NFSUC_METAL _EXIT`；`NFSUC_TRACE_FILES=1` 打印打开的文件（用来确认读档/缓存路径）。
- `NFSUC_METAL_DUMP_MOUNTS=1`：打印虚拟文件系统挂载点，确认 `game_root`（ISO）与 `cache:` 指向正确。
- 崩溃/信号：宿主打印 `NFSUC_METAL_SIGNAL=n`、`NFSUC_METAL_CRASH_PC`、`NFSUC_METAL_FRAME[i]`，可直接喂给 `nm`/`lldb` 符号化。
- 自动化：`NFSUC_PAD_FILE` 指向一个文本文件，内容是 4 位十六进制 16-bit 按键掩码（`0010` START、`1000` A、`2000` B、`4000` X、`8000` Y、低位是方向/扳机），配合定时 `printf` 即可无人值守地过标题、读档、跳片头；本次通关验证就是这样跑的。
- 诊断开关：`NFSUC_GPU_DRIVER=vulkan` 切换驱动做 A/B 对照（本次靠它确认 `bctr` bug 与 Metal 无关）。

## 6. 打包与代码签名注意点

- `launch.sh` 首次运行把 `guest_cache` **拷贝**到 `~/Library/Application Support/NFSUndercoverMetal/cache/guest_cache`。早期用 `cp -al`（硬链接）会指向 `.app` 内的文件，游戏写缓存就把签名包的封签弄坏。
- 驱动会按可执行文件目录写自己的 `rexgpu-xenos-metal.log`。这是第三方 dylib 内部行为，`codesign` 也拒绝把它做成符号链接引出（`invalid destination for symbolic link in bundle`）。因此把支持目录设为工作目录、并用 `--log_file=` 另存一份完整日志到 `~/Library/Application Support/NFSUndercoverMetal/logs/`；`.app/Contents/MacOS/` 里那份几 KB 的日志在首次运行后才出现，属于参考成品同样存在的已知现象。
- 保存路径未改（`app.root` 逻辑沿用 0.13.1 默认/旧版），因此旧存档可直接读。

## 7. 复现清单（生成物 vs 入库物）

| 生成物 | 如何产生 | 是否入库 |
| --- | --- | --- |
| `game/`（GOD 解包） | `tools/god_extract.py` | 否（含版权内容） |
| `game/default.xex.plain` | `tools/xex_unpack` | 否 |
| `nfsuc_zh.iso` | `tools/make_iso.py` | 否 |
| `metal/generated/default/*` | `rexglue codegen` | 否（由 XEX 派生） |
| `ref016/` | 0.16.1 `rexglue codegen` | 否 |
| `metal/src/register_chunks/*` | `tools_split_register.py` | 否（由注册表派生） |
| `metal/build/nfsuc` | `ninja` | 否 |
| `runtime/*.dylib` | XeniOS 0.13.1 / 参考成品 | 否 |
| `build_assets/AppIcon.icns` | `make_icon.swift` | 否（仅 `.swift` 入库） |
| `.app` | `package_app.py` | 否 |

## 8. Windows / 全屏 / 游戏模式

- ReX UI 默认用 SDL3 创建铺满屏幕的窗口（`ui.fullscreen`），macOS 不把这种"无边框满屏"当作 full screen，因此 Game Mode 永远不亮。宿主在 `LockSettings()` 里设 `ui.fullscreen=false`，再用 `CFRunLoopTimer`（主 RunLoop，2 s 后）通过 ObjC runtime 调 `-[NSWindow toggleFullScreen:]`，把窗口送进原生全屏 Space。`NSWindow.isFullScreen` 在 macOS 27 SDK 已不存在，只能用 `styleMask & (1<<14)` 判断。
- `CFBundleExecutable` 改为直接指向 `nfsuc`：原先 `launch.sh`（shell 脚本）`exec nfsuc` 的结构与 Apple 论坛所说"launcher app 启动另一个二进制时 Game Mode 不生效"一致；脚本里的职责（缓存播种、HUD 环境变量、日志重定向、ISO 查找）已搬进 `PrepareHostEnvironment()` / `ResolveGameRoot()`。
- 游戏模式实测对照（macOS 27.3, M4）：最小样板 App（普通 NSWindow + MTKView 渲染 + 三个 plist 键 + toggleFullScreen）立刻出现 `Game Mode: On`，证明机器能力没问题；同一份 NFS UC `.app` 复制到 `/tmp` 或其他新路径也是 `Game Mode: On`；只有位于 `/Applications` 的 adhoc 副本始终 `Game Mode: Off`。过程中还验证了：中文 `CFBundleName` 会导致不亮（改成 ASCII 后中文目录名/中文 `CFBundleDisplayName` 都没问题）、`/Applications` 内换成全 ASCII 名称/全 ASCII 显示名/删除测试副本均无效、`lsregister -u/-f` 刷新注册无效、`spctl` 因本机 `override=security disabled` 不做实际拦截。结论是系统对 `/Applications` 下 adhoc 应用的额外 GamePolicy 判定，应用侧条件已全部满足。

## 9. 鼠标光标自动隐藏

ReX 的 SDL3 UI 从不隐藏系统指针，全屏游戏时箭头停在画面中间很碍事。宿主在 `ScheduleCursorAutoHide()` / `CursorAutoHideTimer`（主 RunLoop，150 ms 周期）里检查 `NSApp.isActive`：前台时调用 `SDL_HideCursor()`（对 SDL 状态幂等，多次调用安全），切到其他应用时调用 `SDL_ShowCursor()`，再切回来会重新隐藏；若取不到 SDL 符号则回退到平衡的 `[NSCursor hide]` / `[NSCursor unhide]`。`NFSUC_HIDE_CURSOR=0` 可关闭。日志会打印 `NFSUC_CURSOR=hidden` / `visible`。

## 10. 驱动日志移出签名包

驱动的 `MetalDriver::Initialize` 会调用 `xe::InitializeLogging("rexgpu-xenos-metal")`，在该函数里优先读取导出变量 `cvars::log_file`（`_ZN5cvars8log_fileE`，std::string）；为空才回落到 `<可执行文件目录>/{app_name}.log`。它读这个变量发生在解析 `REX_METAL_OPTIONS` 之前，所以靠选项/命令行无法改落点。

宿主在 `PrepareHostEnvironment()` 中先 `dlopen` 本包的 `librexgpu-xenos-metal.dylib`，通过 `dlsym("_ZN5cvars8log_fileE")` 取得该 `std::string` 并写入 `~/Library/Application Support/NFSUndercoverMetal/logs/rexgpu-xenos-metal.log`，之后 `app.Init` 才真正初始化 GPU 驱动。效果：驱动日志不再写进 `.app/Contents/MacOS/`，应用运行后 `codesign --verify --deep --strict` 仍通过（此前每次运行都会因新增 `rexgpu-xenos-metal.log` 导致 `a sealed resource is missing or invalid`）。

## 11. 应用与窗口名称（最终定为 ASCII）

- 应用包名、`CFBundleName`、`CFBundleDisplayName` 与窗口标题统一为 ASCII 的 `NFS Undercover`（`CFBundleIdentifier` 保持 `com.native.nfsuc.undercover.metal`，存档/支持目录路径不变）。菜单栏、Dock、LaunchServices 显示名与窗口标题因此都是英文。
- 窗口标题在宿主 `CursorAutoHideTimer` 里通过 AppKit `-[NSWindow setTitle:]`（`NSString stringWithUTF8String:`）设为 `NFS Undercover`，取代 ReX UI 默认的 `<app_name> [rexglue-v0.13.1-Release]`；每次 tick 比较当前标题，被重置会自动改回。
- 曾把包名、`CFBundleName`、`CFBundleDisplayName` 与窗口标题改为中文 `极品飞车12：无间风云`，但复测确认：非 ASCII 的 `CFBundleName` 会阻止 macOS 点亮游戏模式（`/tmp` 克隆测试里中文名 Game Mode Off、ASCII 名 On），而 `/Applications` 内 adhoc 副本即使全 ASCII 也仍是 Off。
- 最终决定：全部改回 ASCII（`NFS Undercover.app`），用户接受英文游戏名与标题栏，换取在非 `/Applications` 路径或未来正式签名后能正常点亮游戏模式。改名后已复测：签名有效、无包内日志、`NFSUC_WINDOW_TITLE=set`、60 fps 稳定、`/Applications` 内 Game Mode 仍为 Off（与预期一致）。

## 12. 发布 DMG

- `tools/make_dmg.sh`：临时目录里放 `NFS Undercover.app`（`cp -Rc` APFS clone）、`Applications -> /Applications` 符号链接、`assets/使用说明.txt`，用 `hdiutil create -volname "NFS Undercover" -fs HFS+ -format UDBZ` 一步生成 UDBZ（bzip2 -9）只读镜像；`hdiutil create` 在 macOS 27 会提示改用 `diskutil image create`，但仍可用。
- 结果 7,243,407,047 字节（约 6.75 GB），SHA-256 `dae00494b9c799b8f6e1536bfcc3f5f488a47547626e2ef66148a328e470ad8e`。压缩率有限（8.8 GB → 6.75 GB）是因为主体是已压缩的游戏资源（ISO + 3.6 GB 高清缓存）。
- 验证：`hdiutil verify` 通过；挂载为只读卷后 `codesign --verify --deep --strict` 通过；把 `.app` 从挂载卷 `ditto` 到模拟的新机器 Applications 目录（5 分 45 秒），以全新空 `HOME` 启动，缓存自动播种 3.6 GB、进入载入画面 60 fps，应用目录无新增文件，签名保持有效。
- UDBZ 的代价是读取慢（顺序读约 17–25 MB/s，bzip2 解压单线程），只影响首次拖拽安装时间（5–6 分钟）；如更在意安装速度可把脚本里的 `UDBZ` 换成 `UDZO`（zlib -9）或 `ULFO`（LZFSE，最快，体积略大）。

## 13. 复杂场景掉帧修复（对齐 XeniOS 默认）

用户反馈同一场比赛复杂场景下本 app 比 XeniOS 2.4.12 掉帧严重。对照运行日志（`~/Library/Application Support/NFSUndercoverMetal/logs/nfsuc_metal_stderr.log`）与 XeniOS 默认配置定位到三点：

- **vsync 阶梯**：旧基线写死 `--metal_allow_tearing=false` 且没有 `framerate_limit`。重场景每帧 GPU 约 22 ms（日志 `GPU busy 78–87%`、`longest 37 ms`、`0 over 50 ms`），严格 vsync 下错过一个 vblank 就直接变成 33 ms 一帧（日志 fps 36–46 抖动）；XeniOS 用 `metal_allow_tearing=true` + `framerate_limit=60` 立即呈现，同样 GPU 负载下平滑出 45–55 fps。
- **遮挡查询 strict**：驱动 cvar `occlusion_query` 默认 `"strict"`（CPU 等 GPU 返回真实结果），XeniOS 2.4.12 默认 `"fast"`（写缓存结果不等待）。重场景 `waited on GPU 65–70%`，改为 fast 后菜单场景同一 GPU 负载下 `waited on GPU` 降为 0%。
- **同步着色器编译**：旧基线 `--async_shader_compilation=false`；XeniOS 默认 true（`async_shader_skip_draws`/`async_shader_vs_interpreter` 也是 true）。本次重场景稳态 0 compiles，但首次出现新特效会同步编译卡顿。

最终基线：`--async_shader_compilation=true --metal_prebuild_stored_pipelines=true --metal_presenter_use_metalfx=true --postprocess_antialiasing=fxaa --anisotropic_override=5 --occlusion_query=fast --metal_allow_tearing=true --framerate_limit=60 --framerate_limit_screen=true`。实测启动后 `Metal: renderer options` 回显一致，菜单 GPU busy 72–79% 时 60.0 fps、`longest 18 ms`、`waited on GPU 0%`（改前同场景 `waited on GPU 53–61%`）。画质选项（MetalFX、FXAA、16x AF）未变。
