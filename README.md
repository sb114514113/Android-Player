# AOSP13 X86 Player · 源码说明

> ⚠️ 本目录全部代码与文档由 AI 生成（AI-generated），仅供学习研究。
>
> ⚠️ All code and documentation in this directory are AI-generated. They are provided
> for study and research purposes only, with no warranty of any kind.
>
> 📖 中文部分在前，English section begins at 【ENGLISH】 below.
> The Chinese part comes first; the English part starts at 【ENGLISH】.

---

# 中文

## 一、项目总览

一个用纯 Win32 C 写的安卓模拟器启动器，不依赖 MSVC、.NET、Qt，一个 ziglang
交叉工具链就能编出单文件 Windows x64 程序。

它不调用 `emulator -avd`，而是自己拼 `qemu-system-x86_64.exe` 的命令行，自己管
AVD 目录、分区、硬件参数、adb 会话。

核心设计概念是**一个实例 = 一套独立分区**：每个实例有自己的 `userdata`、`cache`、
快照和硬件参数，`system.img` 只读共享，所以一个 4 GB 的镜像能被任意多个实例复用。
点「新建实例…」可以建任意多个，一个跑 Android 13、一个跑 Android 15，互不干扰。

## 二、两个发行版

主程序二进制（`AospX86Player.exe`，283,136 字节，md5 `addea6986bf183ecd0c10cf4911782a1`）
在两个发行版里**完全相同**。区别只在两处：带哪些系统镜像、安装器里写死的几个常量。

### 2.1 x86 完整版

| 项 | 值 |
|---|---|
| 安装包 | `AOSP13-X86-Player-Setup-v137.exe`，1.61 GB |
| 系统镜像 | Android 13（API 33）+ Android 15（API 35），x86_64 |
| 能跑 | x86_64 原生应用 |
| 不能跑 | 任何 ARM 应用 |
| 装完占用 | 约 6.4 GB |
| 默认目录 | `C:\AOSP13-X86-Player` |
| 卸载项 | AOSP13 X86 Player |
| 安装器源码 | `installer/installer.c` |

另有一个补丁版安装器 `installer/installer_img.c`（1.12 GB），不含主程序，
只往已有安装里补一套镜像，靠读注册表 `InstallLocation` 自动定位目录。

### 2.2 ARM32 独立版

| 项 | 值 |
|---|---|
| 安装包 | `AOSP13-X86-Player-ARM32-Setup.exe`，1.39 GB |
| 系统镜像 | Android 11（API 30），x86 32 位，**原生自带 ARM32 转译** |
| 能跑 | 32 位 ARM 应用（`armeabi-v7a` / `armeabi`）+ x86 原生 |
| 不能跑 | 纯 `arm64-v8a` 的包 |
| 装完占用 | 约 3.9 GB |
| 默认目录 | `C:\AOSP13-ARM32` |
| 卸载项 | AOSP13 X86 Player ARM32 |
| 安装器源码 | `installer/installer_arm.c` |

### 2.3 安装器的四个常量差异

`installer_arm.c` 由 `installer.c` 改四处而来，其余是界面文案：

| 宏 | x86 版 | ARM32 版 |
|---|---|---|
| `APP_NAME` | `L"AOSP13 X86 Player"` | `L"AOSP13 X86 Player ARM32"` |
| `APP_VER` | `L"1.3.0"` | `L"1.3.7"` |
| `REG_KEY` | `...\Uninstall\AOSP13X86Player` | `...\Uninstall\AOSP13X86PlayerARM32` |
| 默认目录 | `C:\AOSP13-X86-Player` | `C:\AOSP13-ARM32` |

`REG_KEY` 换成不同的键，两个版本才能同时安装：控制面板里两条独立条目，
卸载一个不会带走另一个。

## 三、目录结构

```
src/
  aosp13_player.c                      主程序 v1.3.7，约 2400 行
  aosp13_player.c.bak_arm              移除 ARM 注入模块之前的完整快照
  aosp13_player_v1.0_dual-engine.c     历史版本：双引擎尝试，已废弃
  aosp13_player_v1.1.2_single-image.c  历史版本：单镜像时代

build.sh                               编译主程序 → AospX86Player.exe
tools/patch_subsystem.py               PE 子系统 2(Console) → 3(GUI)
tools/make_resources.py                生成 .rc / 图标资源
assets/app.ico                         程序图标
AospX86Player.exe.manifest             Vista+ 视觉样式

installer/
  installer.c                          x86 完整版安装器
  installer_arm.c                      ARM32 独立版安装器
  installer_img.c                      补丁版安装器（只补镜像）
  pack.py                              目录 → payload → 追加到 stub.exe 尾部
  verify.py                            逐条解压比对长度与 CRC32
  zlib/                                zlib 1.3.1 的解压部分
  README.md                            安装程序文件格式说明
```

## 四、编译

依赖只有 Python 3 和 ziglang，不需要 Visual Studio。

```bash
pip install ziglang

# 1) 主程序
./build.sh
#    → AospX86Player.exe，PE 子系统自动改成 GUI

# 2) 安装程序 stub（三个版本各编一次，换源文件名即可）
cd installer
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -finput-charset=UTF-8 -Izlib \
    -o stub.exe installer.c \
    zlib/inflate.c zlib/inftrees.c zlib/inffast.c zlib/adler32.c zlib/crc32.c zlib/zutil.c \
    -lcomctl32 -lole32 -luuid -lshell32 -lshlwapi -luser32 -lgdi32
python3 ../tools/patch_subsystem.py stub.exe

# 3) 打包
#    先把要装的文件按目标相对路径摆进 stage/
python3 pack.py stage stub.exe setup.exe 6      # 末位是 zlib 压缩级别
python3 verify.py setup.exe stage               # 逐条校验长度与 CRC32
```

`-finput-charset=UTF-8` 是必须的：源码里的中文注释是 UTF-8，若被存成 GBK，
zig 会直接报编码错误，先 `iconv -f GBK -t UTF-8` 转一遍。

## 五、关键实现

### 5.1 实例 = 分区

`CreateInstance()` 在 `instances\AOSP13_<名>.avd` 下建目录，写 `config.ini`
（`abi.type` 和 `hw.cpu.arch` 跟实例的 ABI 走），然后 `EnsureAvdOf()` 生成
`userdata-qemu.img`、`cache.img` 和独立的快照目录。

### 5.2 多 ABI 扫描

`ScanImages()` 用 `kAbi[] = { L"x86_64", L"x86", L"arm64-v8a" }` 三路探测
`system-images\<api>\<tag>\<abi>\system.img`。标签里对 x86 追加「自带 ARM32 转译」，
因为那套镜像的 `armeabi-v7a` 是原生 ABI。

### 5.3 快照默认关闭

`BuildCmd()` 里是 `it->quickboot ? L"" : L" -no-snapshot"`。
加载 quickboot 快照恢复的是保存那一刻的内存状态——属性表、mount 表、渲染 surface
全是旧的。结果是 `build.prop` 改了 `getprop` 读不到、remount 效果丢失、gfxstream
恢复后画面全黑。所以默认冷启动，要快的人自己勾「快速启动（快照）」。

### 5.4 ARM 注入模块已停用

`src/aosp13_player.c` 里有一整块 `#if 0 ... #endif`，包住约 400 行代码：

```
PushTree()           递归 push 目录
AdbSh()              跑一条 adb shell 并取返回码
SystemRwTest()       touch /system/.rwtest 实测是否真可写
WaitBootCompleted()  等 sys.boot_completed=1
EnsureSystemRw()     root → 四种 remount 依次试
DoInjectArm()        主流程：备份 build.prop → 推库 → 改六组 abilist
DoRemoveArm()        卸载：还原 build.prop.orig 或 sed 删属性
```

**为什么停用**：Android 13 / 14 / 15 的 x86_64 官方镜像里没有任何 native bridge，
推进去的 `libndk_translation.so` 在 linker 阶段就加载不了；改 `build.prop` 会被 init
用 `ro.<分区>.product.cpu.abilist` 重新合成覆盖；再加 quickboot 快照会吃掉写入。
三条叠在一起，实测结果就是「每个文件都 push 成功、开机卡死」。

**怎么恢复**：删掉那对 `#if 0` / `#endif`，再把两个按钮（`ID_BTN_ARM` /
`ID_BTN_ARM_OFF`）的创建、布局、`WM_COMMAND` 分支加回去。对照
`src/aosp13_player.c.bak_arm` 直接 diff 就能看到所有被拿掉的行。

## 六、ARM 为什么只到 32 位

这套 emulator（37.4.3）的 `qemu/windows-x86_64/` 目录里只有一个引擎：

```
qemu-system-x86_64.exe    67,128,984 字节
```

对它做字符串检索：

```
aarch64               0 次命中
qemu-system-aarch64   0 次命中
target/arm            0 次命中
arm64                 5 次命中  ← 全部来自 breakpad 崩溃上报结构体
                                 StackwalkerARM64 / MDRawContextARM64
```

那 5 处只用于崩溃转储解析，不是模拟后端。也就是说这套引擎没有 aarch64 代码生成器，
任何 arm64 系统镜像都起不来——不是镜像的问题，是引擎根本没编那个后端。

另一方面 Google 从 Android 12 起，把官方 x86_64 镜像里的 ARM 转译也全删了。
所以「跑 ARM 应用」这条路只剩一个选择：**原生就带 `armeabi-v7a` 的 x86 32 位镜像**。

它为什么能跑：镜像的 `build.prop` 原样就写着

```
ro.product.cpu.abilist=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist32=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist64=
```

`armeabi-v7a` 是它自己的原生 ABI。系统启动时就把 NDK Translation 挂成默认 bridge，
arm 指令在运行时翻译成 x86 执行。所以不需要注入库、不需要 `-writable-system`、
不需要改属性，重启和快照都不会让它失效。设备名是 `generic_x86_arm`。

它的天花板就是 32 位——不是配置项，是物理边界。

## 七、已知问题

1. 开着「快速启动（快照）」时，对系统的写入会在下次启动被快照覆盖，快照恢复偶发黑屏。默认不勾。
2. `netsimd.exe` 异常退出会占着 5554 端口，导致下次启动失败。`DoStart()` 前会自动 `taskkill`。
3. 显卡选 `host` 在部分老驱动上会黑屏但 adb 正常，换 `swiftshader_indirect` 即可。
4. 未做数字签名，SmartScreen 会拦一次，点「更多信息 → 仍要运行」。
5. ARM32 版系统本身是 32 位，比 Android 13 x86_64 慢，单进程内存上限低，别同开一堆应用。

## 八、镜像来源

`system.img` 单个 3~4 GB，没法塞进源码包，全在安装程序里。
来源是 Google 官方 SDK 仓库 `dl.google.com/android/repository/sys-img/...`，
未做任何修改。ARM32 版那套的 `source.properties` 里写着
`SystemImage.TagId=google_apis`、`Pkg.Desc=System Image x86 with Google APIs.`，
带 GMS 框架，但不含 Play 商店客户端。

---

# 【ENGLISH】

## 1. Overview

A hand-written Android emulator launcher in pure Win32 C. No MSVC, no .NET, no Qt —
a single ziglang cross toolchain produces a single-file Windows x64 binary.

It does not invoke `emulator -avd`. It assembles the `qemu-system-x86_64.exe` command line
itself, and manages AVD directories, partitions, hardware parameters and adb sessions on
its own.

Core design: **one instance = one isolated partition set**. Each instance owns its own
userdata, cache, snapshots and hardware parameters, while `system.img` is shared read-only —
so one 4 GB image can back any number of instances. Create as many as you like: one running
Android 13, another running Android 15, completely independent.

## 2. The two builds

The launcher binary (`AospX86Player.exe`, 283,136 bytes, md5
`addea6986bf183ecd0c10cf4911782a1`) is **identical** in both builds. They differ in exactly
two things: which system images are bundled, and a handful of constants hard-coded into the
installer.

### 2.1 x86 full build

| Item | Value |
|---|---|
| Package | `AOSP13-X86-Player-Setup-v137.exe`, 1.61 GB |
| Images | Android 13 (API 33) + Android 15 (API 35), x86_64 |
| Runs | native x86_64 apps |
| Does not run | any ARM app |
| Installed size | ~6.4 GB |
| Default dir | `C:\AOSP13-X86-Player` |
| Uninstall entry | AOSP13 X86 Player |
| Installer source | `installer/installer.c` |

There is also an image-only patch installer, `installer/installer_img.c` (1.12 GB). It ships
no launcher; it reads `InstallLocation` from the registry to find an existing installation
and drops one extra image into it.

### 2.2 ARM32 standalone build

| Item | Value |
|---|---|
| Package | `AOSP13-X86-Player-ARM32-Setup.exe`, 1.39 GB |
| Image | Android 11 (API 30), 32-bit x86, **native ARM32 translation** |
| Runs | 32-bit ARM apps (`armeabi-v7a` / `armeabi`) plus native x86 |
| Does not run | `arm64-v8a`-only packages |
| Installed size | ~3.9 GB |
| Default dir | `C:\AOSP13-ARM32` |
| Uninstall entry | AOSP13 X86 Player ARM32 |
| Installer source | `installer/installer_arm.c` |

### 2.3 Four constants differ

`installer_arm.c` is `installer.c` with four constants changed; everything else is copy:

| Macro | x86 build | ARM32 build |
|---|---|---|
| `APP_NAME` | `L"AOSP13 X86 Player"` | `L"AOSP13 X86 Player ARM32"` |
| `APP_VER` | `L"1.3.0"` | `L"1.3.7"` |
| `REG_KEY` | `...\Uninstall\AOSP13X86Player` | `...\Uninstall\AOSP13X86PlayerARM32` |
| Default dir | `C:\AOSP13-X86-Player` | `C:\AOSP13-ARM32` |

A distinct `REG_KEY` is what lets both builds coexist: two separate entries in Apps &
Features, and uninstalling one leaves the other untouched.

## 3. Layout

```
src/
  aosp13_player.c                      launcher, v1.3.7, ~2400 lines
  aosp13_player.c.bak_arm              full snapshot from before the ARM block was disabled
  aosp13_player_v1.0_dual-engine.c     legacy dual-engine attempt, abandoned
  aosp13_player_v1.1.2_single-image.c  legacy single-image era

build.sh                               builds the launcher → AospX86Player.exe
tools/patch_subsystem.py               PE subsystem 2 (Console) → 3 (GUI)
tools/make_resources.py                generates .rc and icon resources
assets/app.ico                         application icon
AospX86Player.exe.manifest             Vista+ visual styles

installer/
  installer.c                          installer stub for the x86 full build
  installer_arm.c                      installer stub for the ARM32 build
  installer_img.c                      image-only patch installer
  pack.py                              packs a tree into a payload appended to the stub
  verify.py                            inflates every entry, checks size + CRC32
  zlib/                                the inflate half of zlib 1.3.1
  README.md                            setup.exe file format reference
```

## 4. Build

Only Python 3 and ziglang are required. No Visual Studio.

```bash
pip install ziglang

# 1) launcher
./build.sh
#    → AospX86Player.exe with the PE subsystem patched to GUI

# 2) installer stub (compile once per variant, just swap the source name)
cd installer
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -finput-charset=UTF-8 -Izlib \
    -o stub.exe installer.c \
    zlib/inflate.c zlib/inftrees.c zlib/inffast.c zlib/adler32.c zlib/crc32.c zlib/zutil.c \
    -lcomctl32 -lole32 -luuid -lshell32 -lshlwapi -luser32 -lgdi32
python3 ../tools/patch_subsystem.py stub.exe

# 3) pack
#    stage/ mirrors the target install tree
python3 pack.py stage stub.exe setup.exe 6      # last argument is the zlib level
python3 verify.py setup.exe stage               # verify size and CRC32 of every entry
```

`-finput-charset=UTF-8` is mandatory: the comments are UTF-8, and if the file gets saved as
GBK on Windows, zig fails outright with an encoding error. Run `iconv -f GBK -t UTF-8` first.

## 5. Implementation notes

### 5.1 Instance = partition set

`CreateInstance()` creates `instances\AOSP13_<name>.avd`, writes `config.ini` with
`abi.type` and `hw.cpu.arch` taken from the instance, then `EnsureAvdOf()` materialises
`userdata-qemu.img`, `cache.img` and a private snapshot directory.

### 5.2 Multi-ABI scanning

`ScanImages()` probes three ABI directories in turn via
`kAbi[] = { L"x86_64", L"x86", L"arm64-v8a" }`. Images found under `x86` carry the UI label
"自带 ARM32 转译" ("ships its own ARM32 translation"), because `armeabi-v7a` is a native ABI
of those images.

### 5.3 Snapshots off by default

`BuildCmd()` emits `-no-snapshot` unless quickboot is enabled. A restored snapshot carries
the property table, mount table and render surface from the moment it was saved, which means
`build.prop` edits stay invisible to `getprop`, remounts are lost, and gfxstream sometimes
comes back with a black surface. Cold boot by default; opt in for speed.

### 5.4 The ARM injection block is disabled

`src/aosp13_player.c` contains one `#if 0 ... #endif` block wrapping roughly 400 lines:

```
PushTree()           recursive directory push
AdbSh()              run one adb shell command, return its exit code
SystemRwTest()       touch /system/.rwtest to probe real writability
WaitBootCompleted()  wait for sys.boot_completed=1
EnsureSystemRw()     root, then try four remount strategies in order
DoInjectArm()        main flow: back up build.prop, push libs, rewrite six abilist groups
DoRemoveArm()        uninstall: restore build.prop.orig or sed the properties away
```

**Why disabled**: official Android 13/14/15 x86_64 images ship no native bridge at all, so
a pushed `libndk_translation.so` cannot even be loaded by the linker; `init` re-synthesises
`ro.product.cpu.abilist` from the per-partition properties and overwrites the edit; and
quickboot snapshot restore discards writes anyway. Every file pushes successfully, and the
device then hangs at boot.

**To restore**: delete the `#if 0` / `#endif` pair and re-add the creation, layout and
`WM_COMMAND` cases for `ID_BTN_ARM` / `ID_BTN_ARM_OFF`. Diff against
`src/aosp13_player.c.bak_arm` to see exactly which lines were removed.

## 6. Why ARM stops at 32-bit

This emulator build (37.4.3) ships exactly one engine under `qemu/windows-x86_64/`:

```
qemu-system-x86_64.exe    67,128,984 bytes
```

Searching it for ARM back-end symbols:

```
aarch64               0 hits
qemu-system-aarch64   0 hits
target/arm            0 hits
arm64                 5 hits  ← all from breakpad crash-dump structs
                                StackwalkerARM64 / MDRawContextARM64
```

Those 5 hits only parse crash dumps; there is no code generator for aarch64. No arm64 system
image can boot here — not because of the image, but because the engine never compiled that
back end.

Separately, Google removed ARM translation from official x86_64 images starting with
Android 12. That leaves exactly one option for running ARM apps: a **32-bit x86 image with
`armeabi-v7a` as a native ABI**.

Why it works at all: the image's own `build.prop` reads

```
ro.product.cpu.abilist=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist32=x86,armeabi-v7a,armeabi
ro.product.cpu.abilist64=
```

`armeabi-v7a` is a native ABI of that image. At boot the system mounts NDK Translation as
the default native bridge, translating ARM instructions to x86 at run time. No library
injection, no `-writable-system`, no property edits — and neither reboots nor snapshots can
undo it. The device reports as `generic_x86_arm`.

Its ceiling is 32-bit. That is not a setting; it is a physical boundary.

## 7. Known issues

1. With quickboot enabled, writes to the system are discarded on the next restore, and the
   surface occasionally comes back black. Off by default.
2. A crashed `netsimd.exe` keeps port 5554 and blocks the next launch; `DoStart()` kills it first.
3. With `host` GPU on some old drivers you get a black screen while adb still works;
   switch to `swiftshader_indirect`.
4. Unsigned binary; SmartScreen will warn once.
5. The ARM32 build's system is itself 32-bit: slower than Android 13 x86_64 and with a lower
   per-process memory ceiling. Do not keep many apps resident.

## 8. Image provenance

A single `system.img` is 3–4 GB and cannot live in a source archive; the images ship inside
the installers. They come unmodified from Google's official SDK repository,
`dl.google.com/android/repository/sys-img/...`. The ARM32 build's `source.properties`
declares `SystemImage.TagId=google_apis` and
`Pkg.Desc=System Image x86 with Google APIs.` — GMS framework included, Play Store client not.
#（注：内容由AI生成）
