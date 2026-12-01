# Aegisub-Native

基于 [TypesettingTools/Aegisub](https://github.com/TypesettingTools/Aegisub) 的原生桌面字幕编辑增强版，面向字幕打轴、样式调整与 ASS 特效制作。在保留 Aegisub 编辑流程、音视频预览和 Lua 自动化能力的基础上，加入形状绘制、字幕绑定、版本比较、样式面板和深色外观等功能。

本版以 Aegisub 3.5.1 为基线，当前主要面向 **Windows 桌面端**。仓库保留 Linux、macOS 的构建支持，但本版增强功能尚未完成这两个平台的全面适配验证；目前没有移动端编辑器。

## 功能概览

| 功能 | 说明 |
| --- | --- |
| 字幕编辑与打轴 | 编辑字幕文本、时间、样式与层级，结合视频预览、音频波形和关键帧调整时间轴 |
| 视频内形状绘制 | 直接绘制矩形、椭圆、三角形和多边形，生成标准 ASS 矢量绘图字幕 |
| 图形属性编辑 | 调整图形尺寸、位置、填充颜色和透明度，实时预览并支持撤销 |
| 样式与动画面板 | 在侧边面板调整文字样式、颜色、描边、阴影、动画及时间属性 |
| 字幕绑定 | 将多行绑定为持久多选组，选中成员即可联动编辑整组 |
| 字幕版本比较 | 在主窗口标签页中并排查看两份字幕，按行或字段处理差异，支持批量操作和撤销 |
| 画面切换检测 | 从视频中检测镜头切换，并将字幕起止时间吸附到附近切换点 |
| 滚动特效 | 可视化调整 ASS 滚动字幕与横幅效果 |
| 编辑辅助 | 长样式名显示、逐行隐藏、反向移动路径、ASS 标签补全及视频拖动预览 |
| 界面与操作 | 跟随系统／浅色／深色主题、单色或经典图标、可搜索首选项及命令面板 |
| Lua 自动化 | 沿用 Aegisub Automation 脚本机制 |
| 外部打轴工具 | 可调用另行安装的 MagiaTimeline，为视频中的硬字幕生成时间轴 |

完整改动与各项验证状态见[本版与原版差异清单](本版与原版差异清单.md)。

## 快速开始

1. 启动程序，在启动页选择“字幕编辑器”；通过文件关联或命令行直接打开字幕文件时，会直接进入编辑器。
2. 打开已有字幕，或新建字幕文档，再载入视频与音频。
3. 在字幕列表与文本编辑区修改内容，结合视频和音频波形调整时间、样式及特效。
4. 使用 **Ctrl+S** 保存。使用本版绑定、绘图等功能时，建议保存为 **ASS** 格式，以保留相应信息。

常用入口：

| 操作 | 入口 |
| --- | --- |
| 查找并执行命令 | **Ctrl+Shift+P**，或“视图 → 命令面板” |
| 打开首选项 | **Alt+O**，或“首选项”菜单 |
| 切换界面语言 | “首选项 → 语言…” |
| 切换主题 | “首选项 → 界面 → 外观 → 主题” |
| 创建形状字幕 | “视频 → 绘制矩形”，或视频旁的形状工具 |
| 编辑图形属性 | 选中图形字幕后右键“编辑图形…”，也可按 Enter 或双击 |
| 绑定字幕 | 多选至少两行，右键“绑定字幕” |
| 比较字幕版本 | “文件 → 与字幕文件比较…” |
| 检测镜头切换 | “视频 → 检测画面切换…” |
| 对齐镜头切换 | “时间 → 吸附到附近的画面切换” |

## 使用范围与限制

- **项目看板**：当前提供启动页、看板页面及编辑器之间的切换，尚未实现项目创建、打开、保存或素材管理。字幕文件继续使用原有保存机制。
- **字幕绑定**：绑定关系保存在 ASS 附加数据中。经不保留这些数据的软件另存或导出后，绑定关系可能丢失。
- **逐行隐藏**：复用 ASS 注释行状态；保存时需选用保留注释行的格式。
- **版本比较**：比较期间当前字幕被冻结；浏览和选择差异不会直接修改字幕，点击“写入工程”才一次性应用，之后仍需保存文件。
- **图形属性**：静态属性面板对混合文字与绘图、多个独立绘图块及运动／变换等复杂内容有限制，详见[形状绘图文档](docs/rectangle-drawing.md)。
- **MagiaTimeline**：需要自行安装外部程序，仅生成时间轴，不识别字幕文字。仓库文档仍列有真实程序集成待验证项，详见[集成说明](docs/magiatimeline.md)。

## 从源码构建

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

默认生成的程序为 `build\aegisub.exe`。需要与 CI 保持一致的依赖选项时，参考 [CI 配置](.github/workflows/ci.yml) 中的 Windows MSVC Release 配置。

构建成功后可生成安装包或便携包：

```bat
meson compile -C build win-installer
meson compile -C build win-portable
```

打包工具与流程见 [Windows 打包脚本](tools/win-installer-setup.ps1)。安装包构建还需要网络连接。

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

正式签名与公证流程见[开发文档](docs/developer_docs.md#macos-release-signing)。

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

## 文档导航

- [本版与原版差异清单](本版与原版差异清单.md)
- [启动页与项目看板](docs/startup-page.md)
- [形状绘图](docs/rectangle-drawing.md)、[字幕绑定](docs/subtitle-binding.md)、[反向移动路径](docs/reverse-move.md)
- [样式面板](docs/style-panel.md)、[ASS 标签补全](docs/ass-completion.md)、[滚动特效](docs/scroll-effect.md)
- [字幕版本比较](docs/subtitle-version-compare.md)、[双栏差异编辑器](docs/subtitle-compare-ui.md)
- [画面切换检测](docs/scene-detection.md)、[MagiaTimeline 集成](docs/magiatimeline.md)
- [主题外观](docs/theme.md)、[命令面板](docs/command-palette.md)、[图标与工具栏](docs/icons.md)
- [开发与发布文档](docs/developer_docs.md)

## 反馈与上游

反馈本版问题时，请提供系统版本、构建提交、复现步骤，以及可公开的示例字幕或日志。涉及媒体的问题请补充媒体格式和相关参数。

- [本版仓库](https://github.com/xiaotianMC/Aegisub)
- [上游仓库与问题跟踪](https://github.com/TypesettingTools/Aegisub/issues)
- [Aegisub 官网](https://aegisub.org)
- [上游 Discord 社区](https://discord.com/invite/AZaVyPr)

## 许可证与致谢

项目沿用 Aegisub 的 BSD 风格许可证，详见 [LICENCE](LICENCE) 及各源文件中的声明。第三方依赖和资源遵循各自许可证；包含 FFTW3 的官方 Windows 与 macOS 构建按 GPLv2 分发。重新打包时应根据实际包含的依赖核对许可证。

感谢 Aegisub 原作者、TypesettingTools 维护者及相关开源项目。Lucide 图标的许可见 [LICENSE.lucide](src/libresrc/LICENSE.lucide)。
