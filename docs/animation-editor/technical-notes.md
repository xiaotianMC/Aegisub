# 字幕动画编辑器：技术附录与实现边界

更新日期：2026-12-12。原始源码调查基线：`codex/compare-tab` / `73f63a4`；原生组操作证据见 [group-operation-results.json](s0/group-operation-results.json)，基础预设闭环见 [basic-fade-results.json](s0/basic-fade-results.json)，窗口与轨道见 [native-window-results.json](s0/native-window-results.json)。

本文是 [UI 设计交接](README.md) 的技术附录，说明参考页结构、原生复用入口、保存格式候选和测试边界。UI 设计者先读主文档，需要接代码或核对实现限制时再查本文。

## 1. 项目背景与当前状态

本仓库是基于 Aegisub 的桌面字幕编辑器，原生界面使用 C++ / wxWidgets，构建使用 Meson / Ninja。已有 ASS 编辑、音视频预览、音频波形、卡拉 OK、Lua Automation、局部动画标签编辑、字体收集及本地语音识别等能力。

目标是在这些能力上增加完整的字幕动画创作窗口，覆盖基础动画、歌词动画和复杂特效，支持预设、关键帧和自定义模板。产品命名倾向包含 FX，最终名称尚未确定；`fx.animation.*` 是候选数据命名空间，不是品牌定案。

| 层次 | 当前状态 | 接手用途 |
| --- | --- | --- |
| 原生已有能力 | 已有生产代码，边界见第 6 节 | 优先复用，不另造字幕、撤销、音视频和脚本基础设施 |
| 新窗口 HTML | 已有可交互参考页，AE 风格、按时间重叠自动分轨 | 用于评审布局和交互，不是原生实现 |
| S0 技术调查 | 完成源码调查、候选格式样本、数据验证及原生存储探针 | 用于设计原生模型；格式尚未冻结，见 S0 报告的原生持久化补验 |
| 新动画组原生实现 | 已实现迁移、禁用、复制及一个基础预设的生成 / 重生成 / 重新启用 | [动画组操作](group-operations.md)、[基础预设闭环](basic-fade-preset.md)；完整模板库和兼容矩阵仍待开发 |
| S2 原生窗口 | 共享字幕轨道、选择展开、视频联动及真实基础预设操作 | [窗口说明](native-window.md)；参数当前只读，关键帧、曲线和路径仍待 S3 |

早期 HTML 设计与后续原生实现的证据分别记录。源码基线中已有的切镜时间微调是另一项工作，见[切镜微调说明](../scene-refinement.md)。旧的“按画面切换生成时间轴”“检测画面切换”“吸附到附近的画面切换”入口已经移除，不要因动画窗口开发重新加回；相关底层算法仍可能被其他功能复用。

## 2. 最新界面决定：以此为准

界面先参考过 Premiere，随后实际观察了用户电脑上的 After Effects 2022，最终改为 **AE 风格**。经过两轮时间轴调整，最新决定如下：

1. **不需要“项目”栏目。** 左侧是当前字幕的效果控件，中间是合成预览，右侧是预览、效果和预设、字符、对齐等折叠面板。
2. 底部是全宽时间轴，包含时间刻度、播放头和媒体参考行。
3. **不按每句字幕固定占一行。** 按开始时间排列，时间不重叠的共用一轨；重叠时使用其他轨道，后续字幕继续复用空闲轨道。
4. 每个字幕块是独立入口。默认收起；点击后在所属轨道下展开该句的属性、效果和关键帧，再次点击可收起。
5. 同轨不表示共享参数。每句分别保留预设、参数、曲线、路径和关键帧，切换时恢复对应状态。
6. 字幕选择与预览时间、画布对象及效果控件联动。曲线编辑器在底部时间区域切换，保持 AE 式工作方式。

![连续字幕共用一轨](reference/fx-animation-editor-ae-tracks.png)

重叠时间示例：第一、第三句共用轨道 1；第二句与第一句重叠，进入轨道 2。

![有重叠时自动分轨](reference/fx-animation-editor-ae-tracks-overlap.png)

展开状态另见[截图](reference/fx-animation-editor-ae-tracks-expanded.png)。

### 分轨规则与边界

参考页使用半开区间 `[start, end)`：前一句结束等于后一句开始时可共轨。先按开始时间、原输入顺序排序，再放入第一条已空闲的轨道，没有空闲轨道才新增。该规则得到当前时间区间所需的最少轨道数，不修改字幕实际时间。

**当前仅依据字幕起止时间分轨**，未分析画面中文字包围盒碰撞，也未把提前入场、延后退场或粒子尾迹计入占用。原生阶段需增加明确的“可见时间范围”计算，再决定越界动画如何参与分轨；不能把现有参考算法描述为已经解决这些问题。

UI 展示轨道、ASS 的 `Layer`、模板内部效果层是不同概念。自动整理 UI 轨道不能擅自改写 ASS 渲染层级或源字幕物理行顺序。

## 3. 已确认的功能范围

以下是已明确提出的方向，并非全部已实现。

| 方面 | 需求 |
| --- | --- |
| 预设库 | 基础动画、歌词 / 卡拉 OK、复杂特效都要；支持搜索、预览、应用和保存自定义模板 |
| 编辑方式 | 预设与关键帧结合，参数、缓动曲线、画面路径和控制点可编辑 |
| 时间关系 | 动画允许超出字幕起止时间；整套动画可以一起前移后移；源字幕边界与效果偏移分开保存 |
| 文本粒度 | 支持整句、字词及段落 / 跨句模板 |
| 自动对齐 | 尽量复用语音识别、时间戳和波形；可手动修正，支持锁定字词、整句和整段 |
| 随机效果 | 固定种子可复现，也能主动换一组；算法与版本进入保存格式 |
| 自定义模板 | 可视化结构模板和代码模板并存；内置和外部编辑器均支持 |
| 外部效果 | 可复用他人代码；优先既有 Lua / Karaoke Templater，可选 Python / PyonFX，Python 可按需安装 |
| 模板资源 | 接受配套资源目录，需要一键打包；支持字体检查、收集及资源缺失提示 |
| 模板来源 | 内置、个人模板、精选目录、自定义 GitHub / 其他模板源 |
| 预览 | 视频、纯色、棋盘格背景；按工程分辨率与帧率工作；草稿 / 完整模式可切换 |
| 使用规模 | 整首歌、整集字幕，不只几句演示 |
| 输出兼容 | 考虑常用播放器及 FFmpeg 压制，具体引擎和版本必须实际验收 |

参考页目前列出 12 个演示预设：浮光逐字、光晕脉冲、轻盈滑入、弹跳高亮、星尘环绕、柔和淡入、波浪排列、模糊进出、碎片聚合、逐字填色、流光拖影、轻弹缩放。它们不是 12 个独立完整的生产特效引擎。

早期讨论有“1A / 2C / 都要”这样的选项回复。本文只把能够从明文需求和现存产物确认的内容列为已定要求，不脱离当时问题猜测字母含义。详细首发效果清单、模板升级冲突界面和性能门槛仍需在对应阶段形成规格。

## 4. 打开、修改和测试 HTML

### 文件与生成关系

必要文件已放入仓库，不依赖原来的用户临时图片、可视化目录或正在运行的本地服务器。

| 文件 | 用途 |
| --- | --- |
| [reference/fx-animation-editor-ae.html](reference/fx-animation-editor-ae.html) | **最新参考页，先打开这个** |
| [reference/build-ae-reference.py](reference/build-ae-reference.py) | AE 布局、共享轨道、分轨和逐句编辑生成脚本 |
| [reference/fx-animation-editor-pr.html](reference/fx-animation-editor-pr.html) | AE 生成器的中间输入，不代表当前设计方向 |
| [reference/build-pr-reference.py](reference/build-pr-reference.py) | 复用基础参考页构造中间输入 |
| [reference/fx-animation-editor.html](reference/fx-animation-editor.html) | 基础参考页，含共享预览、控件和弹窗逻辑 |
| [reference/check-fx-ae-tracks.js](reference/check-fx-ae-tracks.js) | 最新共享轨道版浏览器检查 |
| [reference/qa-ae-tracks-results.json](reference/qa-ae-tracks-results.json) | 最新已记录的 78 项检查结果 |

生成链：

```text
fx-animation-editor.html
  → build-pr-reference.py → fx-animation-editor-pr.html
  → build-ae-reference.py → fx-animation-editor-ae.html
```

主要修改 `build-ae-reference.py`；要改基础预览行为时再检查上游输入。不要只修改最终 HTML 后忘记生成器，否则下次生成会丢失变更。生成器通过字符串替换拼装参考页；基础输入结构变化后必须检查替换命中、DOM ID 唯一性和交互。

从仓库根目录启动：

```powershell
Set-Location docs/animation-editor/reference
python build-pr-reference.py
python build-ae-reference.py
python -m http.server 8892 --bind 127.0.0.1
```

访问 `http://127.0.0.1:8892/fx-animation-editor-ae.html`。端口被占用时更换；服务器占用当前终端。双击最终 HTML 也可查看，测试使用 HTTP。这里是独立 HTML，不是 MiriaGo，不适用 MiriaGo 专用服务器要求。

原先本机预览可能仍在 `http://127.0.0.1:8891/fx-animation-editor-ae.html`；这是本机进程地址，不是可发给他人的公开预览。别人应启动自己的服务器。

### 浏览器检查

检查脚本是 Playwright CLI 的 `run-code` 函数文件，不是 `@playwright/test` 测试套件。另开终端，在 `reference` 目录执行：

```powershell
# 先确认 Node.js / npx 和浏览器存在。
npx.cmd --offline --package @playwright/cli playwright-cli -s=fx-handoff open http://127.0.0.1:8892/fx-animation-editor-ae.html --browser msedge --headed
npx.cmd --offline --package @playwright/cli playwright-cli -s=fx-handoff run-code --filename=check-fx-ae-tracks.js
```

`--offline` 仅适合 CLI 已缓存的机器；其他机器需先安装相应 CLI，并选择实际安装的浏览器。当前机器使用缓存 CLI 和 Edge，参考页没有新增运行时依赖。

测试操作演示数据、重载页面，并覆盖本目录三张截图，不修改原生字幕工程。

### 关键代码入口

- 基础预览：`state`、`cues`、`defaults`、`createCaption()`、`renderFrame()`、`selectPreset()`、`bindKeyframe()`。
- 逐句状态：`captureCueEdit()`、`saveCueEdit()`、`loadCueEdit()`。
- 分轨：`packSubtitleTracks()`；轨道重建：`buildCueTracks()`。
- 选择与展开：`chooseTimelineCue()`、`openCueDetails()`、`closeCueDetails()`。
- 搜索与选中：`filterCueTracks()`、`syncCueTimeline()`。
- 图表：`graphMode()`、`drawGraph()`；路径：`curvePoints`、`updatePath()`。
- 调试入口：`window.fxReference.seek()`、`packTracks()`、`setTrackExample()`；时间轴下拉框切换连续 / 重叠示例。

实现采用一套共享编辑控件，换句时存取状态并移动编辑区，而非复制一整套同 ID 控件。继续开发时保持 ID 唯一，尤其注意动态控件绑定、图表切换及关键帧拖动的时间基准。

## 5. 演示做到哪里、没有做到哪里

**已有演示行为：** 共享轨道、时间重叠分轨、选择展开、逐句参数 / 曲线 / 路径 / 关键帧恢复、播放跳转联动、参数与画布联动、路径拖动、背景和草稿模式切换，以及有限自定义模板保存。

**以下不能当成原生已完成功能：**

- 固定三句演示字幕、1920 × 1080 SVG、42–49.6 秒范围；“视频”是 SVG 风景，不是真正的视频解码。
- 重叠示例验证分轨，预览仍主要显示选中 / 活动的一句，不是多条字幕同时合成的渲染器。
- 逐句编辑状态在页面内存中，刷新不恢复完整工程。`localStorage` 的 `fx-editor-reference-templates-v1` 只存有限模板参数，不含完整路径、关键帧、字体、代码、资源及工程模型。
- 代码、外部编辑器、在线模板源、部分菜单、独奏和段落按钮仍有占位交互；“速度图表”不是完整速度求导。
- 导出弹窗不执行真正 ASS 烘焙、FFmpeg 压制或资源打包；代码模板没有在页面实际执行。
- 任意 ASS / 脚本不能无损反向转为可视化模板。模板输入校验、执行隔离和错误恢复不能照搬演示代码。

## 6. 原生代码优先复用清单

| 领域 | 入口 | 能力和边界 |
| --- | --- | --- |
| 原生动画属性 | [animation_page](../../src/animation_page.cpp)、[animation_tags](../../src/animation_tags.h)、[style_panel](../../src/style_panel.cpp) | 已有局部时间轴、属性写入及选择联动；支持 `\move`、`\fad` / `\fade`、`\org`、位置及首覆盖块 `\t`；不是通用 ASS AST |
| 写入和撤销 | [subtitle_project_access](../../src/subtitle_project_access.h)、AnimationPage 的 `Write()` / `WriteEffect()` | 复用快照、修订检查、门禁、事务与提交；比较会话期间拒绝不安全修改，禁止绕过访问层获取 live AssFile 可变指针 |
| ASS 保存 | [ass_file](../../src/ass_file.cpp)、[ass_dialogue](../../src/ass_dialogue.cpp)、[subtitle_format_ass](../../src/subtitle_format_ass.cpp) | 已有附加数据与普通保存路径；动画组已加入所有权、持久身份和恢复事务，继续复用 |
| 歌词与字词 | [audio_karaoke](../../src/audio_karaoke.cpp)、[audio_timing_karaoke](../../src/audio_timing_karaoke.cpp)、[ass_karaoke](../../src/ass_karaoke.cpp) | 复用音节边界编辑、波形交互及解析，不另造音频时间编辑器 |
| 自动听写 | [speech_transcribe](../../src/speech_transcribe.cpp)、[transcribe_local](../../src/transcribe_local.cpp)、[speech_lines](../../src/speech_lines.cpp)、[transcribe_models](../../src/transcribe_models.cpp) | 复用模型、时间戳、词结果及音频路径；Whisper 不等于可靠歌曲强制对齐或音素 / 注音推导 |
| 人声及切镜 | [scene_refine](../../src/scene_refine.cpp)、[dialog_scene_refine](../../src/dialog_scene_refine.cpp) | 可参考局部分析、取消、缓存和陈旧结果拒绝；VAD 不是歌词字边界 |
| 画面编辑 | [visual_tool_drag](../../src/visual_tool_drag.cpp)、[visual_tool_scale](../../src/visual_tool_scale.cpp)、[visual_tool_rotatez](../../src/visual_tool_rotatez.cpp)、[visual_tool_vector_clip](../../src/visual_tool_vector_clip.cpp) | 沿用坐标换算、拖动和刷新约定；新路径模型仍需设计 |
| 视频与渲染 | [video_display](../../src/video_display.cpp)、[video_controller](../../src/video_controller.cpp)，现有 libass 路径 | 接真实媒体、尺寸、时间码和渲染，不把 SVG 演示器当生产内核 |
| Lua 特效 | [kara-templater.lua](../../automation/autoload/kara-templater.lua)、[karaskel-auto4.lua](../../automation/include/karaskel-auto4.lua) | 复用句 / 音节 / 字符 / 注音、文字度量和效果代码；不要照搬按通用 Effect 字段删除生成行的策略 |
| 外部工具 | [workbench_process](../../src/workbench_process.h) | 已有无 shell argv、取消、超时、进程树回收、有界输出；不等于 OS 文件 / 网络沙箱 |
| 字体与资源 | [dialog_fonts_collector](../../src/dialog_fonts_collector.cpp)、[font_file_lister](../../src/font_file_lister.h) | 检测、枚举、拷贝可复用；许可、哈希固定及跨机器替代仍需补齐 |

`AnimationPage` 已通过 `StylePanel` 挂载。新完整窗口的宿主方式及与旧动画页的关系应在原生阶段明确，不要把“已有动画页”等同于“新窗口已经接好”。

## 7. 保存恢复与 S0 候选格式

详见 [S0 报告](s0/S0-report.md)，附带 [JSON](s0/contract-v1.sample.json)、[ASS](s0/source-and-generated.sample.ass) 和[验证器](s0/validate_contract.py)。

### 已核对的底层事实

- `AssDialogue::Id` 是运行时 ID，不会作为稳定身份写入 ASS。
- 普通 ASS 保存写附加数据，导出会剥离创作附加数据；区分“可编辑源文件”与“烘焙交付文件”。
- 未被事件引用的 extradata 会被清理，不能只存悬空的动画组注册表。
- ASS 时间写出为厘秒；精确毫秒和锚点应保留在 JSON，交付检查量化影响。

### 候选 v1，尚未冻结

1. 主源行的 `fx.animation.group` 保存完整组 JSON，其他源行用 `fx.animation.source` 引用，生成行带 `fx.animation.output` 所有权。
2. 组 / 源 / 输出采用持久 UUID，组内句子实例 / 图层 / 文本单位使用稳定局部 ID；模板节点和属性也有稳定 ID。
3. 保留原始行全部字段和无关附加数据。动画开启时源行转 Comment，生成 Dialogue 可见；禁用时恢复原状态。
4. 重新生成 / 删除只操作明确属于该组的输出，绝不按通用 `Effect=fx` 清除其他内容。
5. 支持多源句段落组与跨句锚点；删主源先原子迁移 JSON，部分选择不得偷偷截断依赖。
6. 时间内部用整数毫秒；锚点为源行 / 文本单位起止加有符号偏移。文本跨度按原 UTF-8 字节记录，不擅自归一化。
7. 保存模板内容快照、引擎 / 算法版本、实例覆盖、资源相对路径和哈希、随机种子、锁定及对齐来源。
8. 升级比较旧基础、新基础和实例覆盖；属性删除或类型 / 单位 / 语义改变时形成待处理冲突，不静默浅合并。
9. 未知未来主版本保留原数据并只读；损坏引用进入恢复状态，不猜 ID、不自动生成；迁移先在独立副本验证再替换。
10. 固定随机效果需冻结算法与迭代顺序。S0 候选 `pcg32-v1` 的 64 位种子 / 流用十进制字符串表达，避免 JS 浮点截断。

整组复制必须重映射完整身份和引用。不完整片段保持为普通内容或待修复状态。字体 / 资源缺失时保留已烘焙结果和原数据，阻止不可靠的重生成。

现已有原生 v1 → v2 显式迁移、禁用恢复和整组复制，详见[动画组操作说明](group-operations.md)。v2 增加启用 / 禁用状态及各源行的无关附加数据快照；未来版本拒绝组操作。[基础淡入淡出预设](basic-fade-preset.md) 已补生成、重生成和重新启用；完整参数 schema 仍未冻结。

数据验证器不测试原生保存：

```powershell
python docs/animation-editor/s0/validate_contract.py
```

S0 报告中的工具不可用、PR 查询失败和 PATH 未发现播放器等描述是当时进程记录，不代表当前机器持续处于该状态。

## 8. 建议实施顺序与验收标准

以下为接手建议，先完成可测试的最小闭环，再逐步扩大。

| 阶段 | 实施内容 | 完成标准 |
| --- | --- | --- |
| S0 补齐并冻结 | 已补保存重开、禁用恢复、复制身份及 v1 → v2 迁移验证；后续明确完整 schema 与删主源恢复 | 新组保存重开、禁用恢复、复制身份、删主源、迁移失败有证据；样本通过不等于格式冻结 |
| S1 原生最小闭环 | 已加入结构化淡入淡出预设、组模型、生成 / 重生成 / 禁用 / 重新启用 / 撤销 | 源文无损恢复，不累积重复输出；一次操作一次撤销；取消 / 失败 / 过期不污染文档；见本阶段证据 |
| S2 窗口与轨道 | 原生模态窗口、真实共享字幕轨道、选择展开、视频时间联动与基础预设操作，见[窗口说明](native-window.md) | 连续 / 重叠 / 同时开始 / 嵌套 / 首尾相接正确；参数不串；UI 轨道与 ASS Layer 分离；验收结果见本阶段证据 |
| S3 参数与关键帧 | 参数绑定、缓动、关键帧增删拖动、路径、整套偏移 | 拖动 / 输入 / 重开一致；帧吸附用工程时间码；越界动画占用范围有定义和测试 |
| S4 歌词与段落 | 波形 / 字词复用、对齐建议、注音、锁字 / 句 / 段、跨句模板 | 中日英、长音、快唱和手动修正可保存；重对齐不覆盖锁定字段；低置信可回退人工 |
| S5 自定义与脚本 | 可视化 / 代码模板、Lua 与可选 Python 适配、依赖版本固定 | 工具缺失、安装失败、超时、取消、脚本错误、非法输出可诊断；只承诺声明支持子集的可视化 |
| S6 资源与分发 | 字体收集、资源包、模板源、升级冲突 | 换机器能定位缺失资源；路径不能逃逸；许可证可追溯；更新不静默覆盖用户实例 |
| S7 规模与兼容 | 整歌 / 整集、草稿 / 完整、缓存、导出、播放器矩阵 | 记录规模、耗时、内存、输出体积与引擎版本；实测后才声明兼容和性能 |

### 最低验收样本

- 文本：中文标点、英文缩写 / 组合字符、日文汉字 / 假名 / 注音、双语、emoji / 非 BMP；不支持的 RTL 等情况明确说明。
- 时间：相接、同时开始、包含、跨句、负偏移 / 尾迹、空行 / 注释、极短 / 长字幕；拒绝非法区间。
- 媒体：1080p / 4K，`24000/1001`、25、`60000/1001` CFR，另有 VFR；VFR 用真实时间戳而非标称 FPS 乘除。
- 保存：普通重开、烘焙导出、撤销重做、源文 / 样式变化、资源缺失、复制冲突、未知版本。
- 播放器：mpv / libass、FFmpeg subtitles filter / libass、VLC、PotPlayer；记录具体版本、引擎、字体提供者和比较帧。共享 libass 来源不等于实测一致。

首发性能阈值和全部效果逐项清单尚未定量。三句 HTML 的响应速度不是整集性能证据。

## 9. 测试证据适用范围

| 证据 | 记录结果 | 能证明什么 / 不能证明什么 |
| --- | --- | --- |
| [最新 HTML 检查](reference/qa-ae-tracks-results.json) | 78 项通过，脚本错误 0 | 分轨、逐句编辑、重叠选择、曲线 / 关键帧、预设列表 / 预览与筛选应用、参考图尺寸、秒表间距、字幕轨道可视性与重分轨状态、重复控件及父级 / 模式入口移除；1600 / 1280 / 1164 / 980 / 879 / 760 / 390 宽度无横向溢出；不是原生验收 |
| 分轨算法，已含于 78 项 | 相接、嵌套、同时开始、100 组随机样本 | 无同轨时间冲突且轨道数等于最大同时占用数，不含画面碰撞判断 |
| [S0 数据验证](s0/contract-validation-results.json) | v1 / v2 及禁用样本通过，34 个非法变体拒绝 | 候选版本、状态、快照、引用、所有权、参数类型、时间、资源路径 / 哈希、随机范围和 UTF-8 码点边界；不是完整 schema 或 grapheme 分割 |
| [原生动画组操作](s0/group-operation-results.json) | 24 项动画测试、89 项相关回归、21 项禁止访问编译检查通过；Windows 链接完成 | 真实迁移 / 禁用 / 复制及重开、撤销、取消、过期、损坏引用、未来版本、命令和普通粘贴；不证明动画生成和主源删除恢复 |
| [基础淡入淡出闭环](s0/basic-fade-results.json) | 31 项动画测试、136 项相关回归通过；Windows 构建和实际 FFmpeg/libass 渲染通过 | 生成 / 重生成 / 禁用 / 重新启用、身份、撤销、精确毫秒、尾随空格、短行、复制独立性、取消和冲突；外部渲染仅认证所测样本与引擎 |
| [S2 原生窗口与轨道](s0/native-window-results.json) | 148 项组合测试通过、1 项手动预览跳过；单独预览和桌面操作通过，21 项模型访问检查通过；Windows 链接完成 | 真实共享轨道、源 / 输出映射、选择展开、逐句参数、视频时间联动、基础操作、撤销重做、重载及关闭恢复；参数只读，尚无关键帧 / 曲线 / 路径；macOS / Linux 未实机验收 |
| [S0 原生持久化](s0/native-persistence-results.json) | 新增 9 项、相关回归 67 项通过；Windows 程序链接完成 | 动画样本经过真实 SubsController 保存、重开和历史；覆盖未知 JSON 保留、失败 / 门禁、导出及删主源行为。不证明动画生成、禁用恢复、复制重映射或迁移 |
| [S0 旧路径回归](s0/regression-results.json) | 33 项通过 | 缓存程序验证既有保存 / 历史 / 标签 / Lua 路径，程序可能早于核对 HEAD，不是新动画组测试 |

旧 PR 风格和“一句固定一行”的截图 / 测试仅作历史材料。继续维护应更新 `check-fx-ae-tracks.js`，不能拿旧数字代替当前验收。

## 10. 构建缓存、协作与接手路线

### 复用构建

当前机器已有 `build/preview`、依赖和模型 / 测试缓存；核对配置为 release、static、`whisper=enabled`。它们是本机文件，不随文档分发。

现存 `build/preview-build.ps1` 配置 MSVC 环境，加 `-Compile` 可增量编译：

```powershell
# 本机路径专用；先阅读脚本，确认工具链仍存在。
powershell -ExecutionPolicy Bypass -File build/preview-build.ps1 -Compile
```

原生预览程序是 `build/preview/aegisub.exe`。脚本、native ini、Python / Visual Studio 路径应在接手机器重新检查；其他机器按[构建说明](../../README.md#building-aegisub)配置，不照抄盘符。

只改 HTML / 文档无需重编 C++。原生改动优先增量构建，不无故删除 build、重下载模型或升级全部依赖。

### 协作约定

- 开发前读取有效用户约定 / AGENTS.md，检查开放 PR、分支、工作区和远端，保留其他人的未提交文件。
- 本次原有未跟踪项为 `dist/`、`subprojects/checkasm.wrap`，不属于交接资料，不顺手删除或提交。
- 本地分支 `codex/compare-tab`；上游 `origin` 是 `TypesettingTools/Aegisub`，fork 是 `xiaotianMC/Aegisub`。这些是快照，操作前重查。
- 按完整功能阶段提交，格式 `<type>(<scope>): <description>`；遵循用户提交后同步远程的约定，不强推或混入无关修改。
- 用户要求尽量复用功能、依赖和构建缓存。新子代理未指定模型时先询问；此前 S0 指定过 `gpt-6.1-sol`，不是以后所有代理的通用授权。
- 复用外部效果前记录出处、固定版本、依赖、许可证和资源许可。能执行不等于能再分发或可视化编辑；任意 Lua / Python 不得被称为已有安全沙箱。
- 交接本身不表示开始实施全部原生阶段，按用户当前授权推进。

### 接手后的第一步

1. 阅读第 1、2、5 节，确认 **AE 风格 + 无项目栏目 + 按时间重叠共享轨道**。
2. 打开最新版 HTML，试连续 / 重叠示例，展开、改参数、切曲线，并运行当前检查。
3. 阅读复用入口和 S0 报告，再设计原生新增模块。
4. 在原生窗口与基础预设上继续 S3 参数绑定及关键帧；先定义精确毫秒与帧吸附、动画越界占用和保存语义，不从大量复杂预设或在线市场起步。
5. 每阶段更新本文的状态、证据、接口决定和未解问题，让下一位不必重翻整段聊天。
