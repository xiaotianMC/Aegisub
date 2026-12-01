<div align="center">

# Aegisub-Native

**让字幕打轴、样式调整与特效制作更顺手。**

熟悉的 Aegisub 工作流，配上更直观的绘图、版本比较和现代桌面界面。

**Windows 桌面增强版 · ASS 字幕制作 · Lua 自动化**

[获取本版](#获取本版) · [功能亮点](#功能亮点) · [开始制作](#开始制作) · [完整改动](本版与原版差异清单.md)

</div>

---

Aegisub-Native 基于 [TypesettingTools/Aegisub](https://github.com/TypesettingTools/Aegisub) 3.5.1，在原生字幕编辑器中加入日常制作所需的编辑工具。你可以在视频上直接画图形、让多行字幕联动编辑，或并排检查两个版本的变化，继续使用熟悉的音视频预览与 Automation 脚本。

## 获取本版

**当前主要面向 Windows 桌面端。**

[查看构建指南](docs/building.md) · [查看 CI 构建](https://github.com/xiaotianMC/Aegisub/actions) · [浏览源码](https://github.com/xiaotianMC/Aegisub)

本仓库目前尚未发布 GitHub Release，可从源码构建。CI 产物是否可下载，以对应工作流的运行结果为准。

Linux、macOS 保留构建支持，本版增强功能尚未完成这两个平台的全面适配验证。目前没有移动端编辑器。

## 功能亮点

### 在画面上直接完成形状设计

在视频上绘制矩形、椭圆、三角形和多边形，自动生成标准 ASS 矢量绘图字幕。选中图形后，可继续调整尺寸、位置、填充颜色与透明度，实时查看效果，每一步都能撤销。

[了解形状绘图 →](docs/rectangle-drawing.md)

### 把常用样式调整放到手边

通过侧边面板调整字体、颜色、描边、阴影及动画属性，配合 ASS 标签补全处理细节。滚动字幕和横幅效果也有可视化入口，减少反复手写参数的操作。

[样式与动画面板 →](docs/style-panel.md) · [滚动特效 →](docs/scroll-effect.md)

### 两个字幕版本，并排看清变化

在主窗口中打开双栏差异编辑器，查看文本、时间、样式与说话人的变化。按行、按字段或批量选择需要的修改，确认后一次写入当前字幕，并支持撤销。

[了解字幕版本比较 →](docs/subtitle-compare-ui.md)

### 让多行字幕一起编辑

将相关字幕绑定成组，选中任一成员即可选中整组，沿用原有多选编辑操作。绑定关系随 ASS 文件保存，适合需要一起调整的多行文字与图形。

[了解字幕绑定 →](docs/subtitle-binding.md)

### 让时间轴贴合镜头节奏

从视频中检测画面切换，将字幕起止时间吸附到附近切换点，结合原有音频波形与关键帧工具继续微调。也可连接另行安装的 MagiaTimeline，为硬字幕生成时间轴。

[画面切换检测 →](docs/scene-detection.md) · [MagiaTimeline 集成说明 →](docs/magiatimeline.md)

### 熟悉的编辑器，更清晰的界面

支持跟随系统、浅色与深色外观，提供单色或经典图标。通过 **Ctrl+Shift+P** 查找命令，首选项支持搜索，中文名称也可用拼音查找。

[主题外观 →](docs/theme.md) · [命令面板 →](docs/command-palette.md)

此外，还包括长样式名显示、逐行隐藏、反向移动路径、视频拖动预览，以及保留原有 Lua 自动化能力的编辑流程。

## 开始制作

1. **打开编辑器**：启动后选择“字幕编辑器”，也可直接打开字幕文件进入编辑。
2. **载入素材**：打开或新建字幕，再载入视频与音频。
3. **调整内容与效果**：编辑文本和时间，使用侧边样式面板或视频绘图工具查看效果。
4. **保存作品**：按 **Ctrl+S** 保存；使用绑定、绘图等功能时，建议使用 **ASS** 格式。

| 想做什么 | 从这里开始 |
| --- | --- |
| 查找命令 | **Ctrl+Shift+P** |
| 调整设置 | **Alt+O**，或“首选项”菜单 |
| 切换语言 | “首选项 → 语言…” |
| 切换深色模式 | “首选项 → 界面 → 外观 → 主题” |
| 创建图形 | “视频 → 绘制矩形”，或视频旁的形状工具 |
| 编辑图形 | 选中图形字幕后右键“编辑图形…” |
| 绑定多行 | 多选至少两行，右键“绑定字幕” |
| 比较版本 | “文件 → 与字幕文件比较…” |

## 使用前了解

<details>
<summary>展开查看兼容性与功能范围</summary>

- **项目看板**目前提供页面入口与编辑器切换，尚未实现项目创建、打开、保存或素材管理。
- **绑定关系**保存在 ASS 附加数据中，经不保留这些数据的软件另存或导出后可能丢失；逐行隐藏也需要使用保留注释行的格式。
- **版本比较**在点击“写入工程”时才应用修改，随后仍需保存字幕文件。
- **图形属性面板**对混合文字与绘图、运动及变换等复杂内容有限制，详见[形状绘图文档](docs/rectangle-drawing.md)。
- **MagiaTimeline**需要自行安装，仅生成时间轴，不识别文字；真实程序集成仍有待验证项，详见[集成说明](docs/magiatimeline.md)。

</details>

## 文档与反馈

[完整改动与验证状态](本版与原版差异清单.md) · [构建指南](docs/building.md) · [开发与发布](docs/developer_docs.md)

遇到问题时，请在[本版仓库](https://github.com/xiaotianMC/Aegisub)反馈，并附上系统版本、构建提交、复现步骤及可公开的示例字幕或日志。

[Aegisub 官网](https://aegisub.org) · [上游仓库](https://github.com/TypesettingTools/Aegisub) · [上游问题跟踪](https://github.com/TypesettingTools/Aegisub/issues) · [上游 Discord](https://discord.com/invite/AZaVyPr)

## 开源与致谢

感谢 Aegisub 原作者、TypesettingTools 维护者及相关开源项目。

项目沿用 Aegisub 的 BSD 风格许可证，详见 [LICENCE](LICENCE) 与各源文件声明。第三方依赖和资源遵循各自许可证；包含 FFTW3 的官方 Windows 与 macOS 构建按 GPLv2 分发。Lucide 图标许可见 [LICENSE.lucide](src/libresrc/LICENSE.lucide)。
