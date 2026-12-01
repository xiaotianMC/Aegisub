# 从源码构建 Aegisub-Native

项目使用 **C++20、wxWidgets、Meson 和 Ninja**。Meson 声明的最低版本为 **0.60.0**，wxWidgets 最低版本默认为 **3.3.4**。首次配置可能通过 Meson subprojects 下载并构建依赖，需要可用的网络连接。

获取本版源码：

```bash
git clone https://github.com/xiaotianMC/Aegisub.git
cd Aegisub
```

以上检出远端默认分支；如需构建某个功能分支或特定提交，请先切换到对应版本。已在本地检出本项目时，直接在仓库根目录执行后续命令。

### Windows

准备以下工具，并确保命令行可以找到 Python、Meson、Ninja 和 CMake：

- Visual Studio，安装“使用 C++ 的桌面开发”工作负载及 Windows SDK。
- Python 3。
- Meson、Ninja、CMake。
- 可选：`msgfmt`（构建翻译）、Inno Setup 的 `iscc.exe` 和 7-Zip 的 `7z.exe`（制作安装包）。

在 Visual Studio 的 **x64 Native Tools Command Prompt** 中执行：

```bat
meson setup build -Ddefault_library=static --buildtype=release
meson compile -C build
```

默认生成的程序为 `build\aegisub.exe`。需要与 CI 保持一致的依赖选项时，参考 [CI 配置](../.github/workflows/ci.yml) 中的 Windows MSVC Release 配置。

构建成功后可生成安装包或便携包：

```bat
meson compile -C build win-installer
meson compile -C build win-portable
```

打包工具与流程见 [Windows 打包脚本](../tools/win-installer-setup.ps1)。安装包构建还需要网络连接。

### Linux

需准备 C++20 编译器、Meson、Ninja、CMake、pkg-config，以及 libass、Boost、ICU、zlib、FFMS2 等依赖。以下为 Debian／Ubuntu 系的依赖安装示例，包名以所用发行版为准：

```bash
sudo apt install build-essential pkg-config meson ninja-build cmake \
  gettext intltool libfontconfig1-dev libass-dev \
  libboost-chrono-dev libboost-locale-dev libboost-regex-dev \
  libboost-system-dev libboost-thread-dev zlib1g-dev \
  libwxgtk3.2-dev libgtk-3-dev icu-devtools libicu-dev \
  libpulse-dev libasound2-dev libopenal-dev libffms2-dev \
  libfftw3-dev libhunspell-dev libuchardet-dev libcurl4-gnutls-dev \
  libgl1-mesa-dev libgtest-dev libgmock-dev libportal-gtk3-dev
```

上面的系统 wxWidgets 3.2 包不满足本版最低版本；Meson 会尝试使用仓库声明的 wxWidgets 3.3.4 后备依赖，需要 CMake 和 GTK 开发库。也可自行安装符合版本要求的 wxWidgets。

```bash
meson setup build --prefix=/usr/local --buildtype=release \
  -Dsystem_luajit=false -Ddefault_library=static
meson compile -C build
meson install -C build --skip-subprojects luajit
```

安装到系统目录时按实际目录权限执行。LuaJIT 必须启用 Lua 5.2 兼容模式，默认使用仓库配置的后备依赖；发行版打包时请同时检查该选项。

### macOS

需要 Xcode Command Line Tools、Python 3 和 Homebrew。基础依赖可参考：

```bash
python3 -m pip install meson
brew install cmake ninja pkg-config libass boost zlib ffms2 fftw hunspell uchardet icu4c wxwidgets
export PKG_CONFIG_PATH="$(brew --prefix icu4c)/lib/pkgconfig:$(brew --prefix zlib)/lib/pkgconfig"
meson setup build -Ddefault_library=static --force-fallback-for=boost
meson compile -C build
```

系统 wxWidgets 需满足 3.3.4 的最低版本，否则使用后备依赖。若 Homebrew 库的最低系统版本高于项目默认的 macOS 13.0，配置时添加 `-Dmacos_deployment_target="$(sw_vers -productVersion)"`，以当前系统版本为目标。

本地开发 DMG 可按以下流程构建（使用临时签名，仅供本机开发使用）：

```bash
meson setup build_static -Ddefault_library=static --buildtype=debugoptimized \
  -Dbuild_osx_bundle=true \
  -Dmacos_deployment_target="$(sw_vers -productVersion)" \
  --force-fallback-for=boost
meson compile -C build_static
meson test -C build_static --verbose --suite Aegisub
export AEGISUB_BUNDLE_SIGNATURE=-
meson compile -C build_static osx-bundle
meson compile -C build_static osx-build-dmg
```

正式签名与公证流程见[开发文档](developer_docs.md#macos-release-signing)。

### 运行测试

测试默认启用。完成配置与构建后执行：

```bash
meson test -C build --verbose --suite Aegisub
```

Lua 自动化测试还需要 Busted，安装方式可参考 CI。Linux 下涉及窗口的集成测试需要图形显示环境；无显示环境时可使用 Xvfb。

## 目录结构

```text
src/          桌面界面、字幕编辑器与功能实现
libaegisub/   底层工具与通用库
automation/   Lua 自动化脚本、模块及测试
tests/        单元测试与集成测试
docs/         功能说明、设计与验证记录
po/           界面翻译
packages/     各平台打包配置
subprojects/  Meson 依赖定义与补丁
tools/        构建、版本、图标及发布辅助工具
```

[返回项目首页](../README.md)
