# C1-C1 公共可变 API：源码调查与架构设计

调查日期：2026-11-01。状态：**仅调查，等待负责人确认；没有修改生产代码，没有提交或推送。**

## 1. 结论及本轮边界

当前代码完成了指定普通编辑、音频、视觉和长生命周期对话框的入口授权，但尚未建立封闭的活动工程所有权边界。`Context::ass`、Selection 的可变行指针、AssFile 的公共容器以及 Lua/加载保存链均能到达当前可变模型。旧 Commit 只推进修订，不能阻止已经发生的字段赋值，也不是授权凭证。

建议保留独立 `AssFile` 的通用可变能力，将活动文件的唯一拥有者隐藏于工程访问层，业务只持只读视图、值快照及稳定 ID，通过现有 WriteLease/Interaction 的受控值操作修改当前工程。不能只把 `Context::ass` 声明为 const：旧 Selection getter/通知仍会泄漏可变行，而 `const unique_ptr<AssFile>` 本身也不使 pointee const。

实施依赖与原建议的 a/b/c 次序不同：先补齐受控能力、迁移已有授权写调用者，再处理选择泄漏及 Lua/加载保存依赖，最后撤掉公开 owning pointer。中间批次必须明确标注尚未封闭；不得用一个返回 `AssFile&` 的兼容入口制造“已经收口”的假象。第 9 节给出可独立构建的拆分及需要确认的范围。

本轮允许的唯一新增文件是本文。没有改历史报告、signal.h、测试夹具、第三方依赖、工程配置；没有运行 setup、reset、clean、stash、切换分支或同步上游。

## 2. 环境、历史及保护

| 检查 | 实际结果 |
| --- | --- |
| 当前分支 | `codex/style-name-width` |
| HEAD | `034f7c695e1f5d6c7f7f01f7db7cf903384c8adb` |
| 最新提交名称 | `refactor(compare): gate long-lived editor dialogs` |
| 跟踪分支 | `fork/codex/style-name-width`，本地跟踪引用与 HEAD 相同 |
| 实时远端 | GitHub branch API 及 `git ls-remote` 均返回上述完整哈希 |
| 历史 | `74480ae`、`d039e6a`、`c2bd7a0`、`875f593`、`a9b4e3a`、`506d5c5`、`be08d44`、`034f7c6` 全部为 HEAD 祖先 |
| 暂存区 | 空 |
| 已跟踪用户修改 | `本版与原版差异清单.md`，保持原状 |
| 未跟踪用户文件 | `subprojects/checkasm.wrap`，保持原状 |
| 账号及权限 | 实时查询 `xiaotianMC`；`TypesettingTools/Aegisub permissions.push=false`，`xiaotianMC/Aegisub permissions.push=true`；不使用提交署名判断权限 |
| fork 开放 PR | 0 |
| 上游开放 PR | 已查询全部第一页（少于 100 项）；相关 #744 沙箱字幕、#760 编辑器、#756 加载媒体、#748 定时器、#676 Karaoke extra、#769 Lua 缓存、#765 lpeg、#693 工程格式、#766 映射/span；本轮不合入 |
| 远程操作 | 只读查询；没有 fetch/merge/push，不改变 fork 或 upstream |

保护文件开始和结束时均核对 SHA256：

- `本版与原版差异清单.md`：`5CE9B8077D0C83938BF5A4F9E8944586A0879D66049C44C0E62B840CE109127B`。
- `subprojects/checkasm.wrap`：`CE07862593607282739E118A1F94306E79AAFB0D9100C8C51C6517804017FA39`。

已完整核对六份阶段文档及当前实现：`subtitle-edit-isolation.md`、`subtitle-edit-migration-c1a.md`、`subtitle-edit-migration-c1b.md`、`subtitle-edit-migration-c1b1.md`、`subtitle-edit-migration-c1b2.md`、`subtitle-edit-migration-c1b3.md`。旧章节保留当时状态，B1/B2/B3 是否完成以各最终章节和源码为准，不能把 C1-A 的历史“30 个后续入口”当作现在的全局缺口数量。

## 3. Context::ass 的所有权和真实调用链

定义为 `src/include/aegisub/context.h:50` 的公开 `std::unique_ptr<AssFile> ass`（具体声明行以附录定位为准）。`src/context.cpp` 构造 AssFile，然后把同一对象传给 SubtitleProjectAccess，SelectionController 也借用它。Context 析构先 Close access/gate，再由成员逆序析构。公开 owning pointer 除了可变 dereference，还允许调用者 reset/release/swap 整个拥有者；当前没有发现生产调用者这样重新绑定 owner，但 API 允许这种破坏 access/selection 内部借用的操作。

调用分类：ReadOnly 只读；AuthorizedWrite 由已核实的外层 scope 或 Interaction 覆盖；IndependentWrite 的修改对象为独立模型；UnauthorizedWrite 是当前数据写入而无对应前置授权；DeferredWrite 表示存在跨回调/后台/关闭时处理，是否写模型在行为列另说；Unknown 为尚不能确定。UI Properties 单列说明，不把它们误计成字幕写越权。分类可以组合，例如先只读复制、再修改独立文件；源码索引与调用链表共同构成清单。

### 3.1 调用链及各模块责任

| 文件 | 类/函数及访问表达式 | 实际行为及授权证据 | 分类 | 是否需要迁移 |
| --- | --- | --- | --- | --- |
| context.cpp、selection_controller.cpp | 构造 `*ass` / `*c->ass` | 建立唯一 owner 和两个借用者，不是字幕编辑；公开 owner 可被外部替换 | ReadOnly（绑定） | 私有 owner，只给访问层和选择实现受控绑定 |
| base_grid.cpp | UpdateMaps/SetColumnWidths 等读取 Events、binding；RowsForWrite；注释点击 Commit | 缓存为 const 行；RowsForWrite 是私有 helper，检查 lease 后临时返回可变行表；注释点击先 TryWrite。滚动写 Properties 属 UI | ReadOnly / AuthorizedWrite / UI 状态写 | 读视图；注释按 ID patch；选择不再依赖可变行表 |
| command/edit.cpp | paste_lines/update_lines/change_color/delete_lines/duplicate_lines/combine_lines/paste/split/recombine/revert/clear/insert_original/PasteSubtitleLines | 33 个 operator 加 PasteSubtitleLines 的 scope 覆盖私有 helpers；颜色回调处于同步外层 scope。Validate/binding/style 查询只读。不能只统计 Commit 行 | AuthorizedWrite / ReadOnly | 迁移值 patch、结构操作、样式只读查找及 ID 选择 |
| command/grid.cpp | next/create、12 个 sort、move/up/down、swap | 各 operator 先 TryWrite；直接容器/节点操作仍公开 | AuthorizedWrite | 受控排序/重排/插入；纯导航保持 UI |
| command/subtitle.cpp | insert helper/4 个 insert operator；select_all/select_visible | 插入入口有 scope；后两者遍历模型组建 UI 选择，不改字幕 | AuthorizedWrite / ReadOnly | 插入受控；选择 IDs |
| command/time.cpp | adjoin_lines、shift frame、snap helpers | 17 个入口先 scope；时间与 LinkAdjacentLine 由外层覆盖；纯 Validate 只读 | AuthorizedWrite / ReadOnly | patch + 邻行验证；不改变毫秒/合并规则 |
| command/tool.cpp、resolution_resampler.cpp | tool_resampleres -> `ResampleResolution(c->ass.get(),settings)` | 当前工程的普通入口有 scope；算法也用于 B3 独立计算 | AuthorizedWrite / IndependentWrite | 保留独立算法；当前写回封装，勿让公共算法获得 live raw pointer |
| subs_edit_box.cpp | OnCommit/UpdateFields/PopulateList/OnStyleChange；Commit/CommitTimes/SetSelectedRows | 样式缓存 const；行/time 写入入口先 TryWrite；单行 Commit 合并与邻行联动仍走旧 file API | ReadOnly / AuthorizedWrite | 只读样式 overload、ID patch、受控 Commit |
| search_replace_engine.cpp | FindReplace(replace)、ReplaceAll、Replace、GetMatcher | replace 分支先 scope，find 不写；遍历 iterator 兼供定位与替换，NFC 在副本 | ReadOnly / AuthorizedWrite | 读遍历与 ID 写回分离，保留 UTF-8 范围映射 |
| subtitle_binding.cpp | BindSelectedSubtitles/UnbindSelectedSubtitles -> `auto& file=*c->ass` | 两个公开入口 scope；AddExtradata、ExtradataIds、全组清除都在同一 scope；ExpandBoundSelection/GetSubtitleBinding 只读 | AuthorizedWrite / ReadOnly | 受控附加数据和引用共同更新，UI 扩展不需字幕 lease |
| dialog_properties.cpp | 构造/AddProperty 读取；OnOK -> SetInfoIfDifferent | OnOK scope 覆盖 SetScriptInfo；UI 预填不写 | ReadOnly / AuthorizedWrite | Info patch |
| dialog_attachments.cpp | UpdateList/OnExtract；AttachFile/OnDelete | 提取附件只写外部文件，不改当前字幕；插入删除有 scope | ReadOnly / AuthorizedWrite | 附件值批次及受控增删 |
| dialog_shift_times.cpp | Process | scope 覆盖全行循环、Commit 和日志行号读取 | AuthorizedWrite | ID 时间 patch，保留日志 |
| dialog_timing_processor.cpp | 构造样式读取；OnApply -> SortDialogues/Process | OnApply scope 覆盖保存的临时排序指针、时间循环及 Commit | ReadOnly / AuthorizedWrite | 临时副本计算、一次值更新 |
| dialog_spellchecker.cpp | FindNext -> CheckLine；Replace | FindNext/Replace scope；CheckLine 传入 lease 并重新定位当前行；拼写窗口保留 const 缓存 | AuthorizedWrite / DeferredWrite（只读缓存） | 保留验证，写回 ID；不把对话框打开等同持写任务 |
| dialog_style_editor.cpp | Apply -> StyleRenamer::Walk/Replace | scope + revision；原目标 const，以修订令牌及当前集合中的指针身份重新定位；批量改 Style 与 `\r` 引用；独立 Store 分支改样式库 | AuthorizedWrite / IndependentWrite | 当前样式及依赖同批受控；独立样式库保持接口 |
| dialog_style_manager.cpp | LoadCurrentStyles/LoadCatalog；OnCopyToCurrent/PasteToCurrent/OnCurrentDelete/OnCurrentImport/MoveStyles(false) | 当前样式列表 const；5 写分支有 scope；OnCurrentCopy 的 getter lambda 是同步样式编辑定位，实际 Apply 另有 scope；temp 导入独立；OnChangeCatalog 写 Properties.style_storage 没有字幕 lease | ReadOnly / AuthorizedWrite / IndependentWrite；catalog 为工程元数据写 | 样式操作受控，元数据单独入口，勿误改独立 Store |
| audio_karaoke.cpp、audio_timing_dialogue.cpp | AddCommitListener | Context::ass 的直接使用只为订阅；最终模型更新经 AudioEditSession/Interaction | ReadOnly（订阅） | const 订阅；不回退 B1 快照 |
| visual_tool.cpp | 构造订阅/SetResolutions/GetLinePosition/Rotation/Scale；SelectLine/SelectFeature/DeselectFeature/InsertDrawing | 样式/分辨率只读；选择 bridge 临时按 ID 找 live row，改变 UI 选择；插入经 Interaction::InsertBefore 后定位新选择 | ReadOnly / AuthorizedWrite（真正插入） | 样式 const 查询、选择 ID 消除 bridge；保留渲染副本 |
| dialog_rectangle.cpp、dialog_styling_assistant.cpp、dialog_translation.cpp、dialog_kara_timing_copy.cpp、dialog_video_properties.cpp | AddCommitListener；Translation line_count | 直接 ass 使用为监听和计数；修改经 SubtitleDialogEdit -> Interaction；Video Properties 的 calculated 是独立文件 | ReadOnly / AuthorizedWrite / IndependentWrite | const 订阅，沿用 B3 授权 |
| dialog_resample.cpp、subs_edit_ctrl.cpp、grid_column.cpp、frame_main.cpp、video_box.cpp | 配置读取、样式名、列宽、binding 和 Commit 监听 | 只读，不应因为旧 API 类型可变而一律标越权 | ReadOnly | 读视图、const 订阅 |
| dialog_selection.cpp | Process -> process(...,con->ass.get()) | process 返回 mutable pointers，但 matcher 只读；仅安装 UI 选择 | ReadOnly（泄漏可变能力） | const 参数和 ID 选择，不加字幕写锁 |
| ass_exporter.cpp | Export -> `AssFile subs(*c->ass)` -> filters -> ExportFile | 在调用线程先复制；filters/格式转换写独立 subs；LoadSettings 另写当前 Properties | ReadOnly -> IndependentWrite；元数据另列 | 保留独立模型；元数据受控入口 |
| dialog_export.cpp | 构造读 filters/encoding；OnProcess；析构 | OnProcess 写 export_encoding；析构 clear/append export_filters。改的是当前工程元数据，不是字幕行；关闭/取消也可能保存偏好 | UnauthorizedWrite（元数据） / DeferredWrite | 明确元数据持久化策略，不能假称析构无写；不扩大为字幕行租约 |
| auto4_base.cpp | ExportFilter::GetConfigDialogWindow/LoadSettings；LocalScriptManager::Reload/SaveLoadedList | `automation_settings[key]` 在“读取”时会插入缺省项；LoadSettings 写 map；保存脚本列表写 Properties；Reload 读 | UnauthorizedWrite（元数据） / ReadOnly / DeferredWrite | find 只读查询，受控更新；核实后台和 UpdateProperties 回调 |
| auto4_lua.cpp | Validate/IsActive/GenerateConfigDialog -> LuaAssFile(live,false)；run -> LuaAssFile(live,true,true) -> LuaThreadedCall -> ProcessingComplete | 校验/配置禁止显式修改但 parse_karaoke_data 仍可 AddExtradata；run 跨线程使用借用的 live rows，完成后重新安装容器再 Commit；没有任务 lease | UnauthorizedWrite / DeferredWrite；普通查数 ReadOnly | 独立 Lua 数据、启动登记、主线程受控发布、取消/异常；只读 Lua 不能分配 live extra |
| auto4_lua.cpp | LuaExportFilter::ProcessSubs(subs) | 从 AssExporter 传入独立副本；同一 LuaAssFile 类因此有两种所有权，不可统一禁止可变 | IndependentWrite | 保留独立处理；不能沿类名误判为当前工程 |
| subs_controller.cpp | UndoInfo 构造；Undo/Redo -> Apply；OnCommit | 快照构造只读；Undo/Redo scope 在移动历史前取得；Apply 内部重建/Commit/选择恢复；OnCommit scope 覆盖补缺省样式/行与历史维护 | ReadOnly / AuthorizedWrite | 私有历史恢复能力，不向业务公开 live 文件或节点；保留 Undo 格式 |
| subs_controller.cpp、project.cpp | Project::DoLoadSubtitles -> SubsController::Load；CloseSubtitles -> Close | reader 写 temp 独立；live swap/LoadDefault/Commit 前没有 scope。FileOpen 和恢复选择晚于模型安装 | IndependentWrite -> UnauthorizedWrite / DeferredWrite | 解析独立、主线程授权安装；授权拒绝必须在 swap 前，加载队列另审 |
| subs_controller.cpp | Save -> SetSubtitlesFilename -> UpdateRelativePaths；CleanExtradata -> WriteFile | 清理会同时改 Extra 和行引用，没有前置 scope；外层 OnCommit 自动 Save 时恰好可共享 scope，不代表手动 Save 安全 | UnauthorizedWrite（模型及元数据）；有授权调用情形 | 保存快照/清理策略需确认，不能只把 writer 参数改 const 就宣布无写 |
| subs_controller.cpp | AutoSave timer -> copy -> worker -> Main().Async(frame) | 当前模型在主线程复制；后台只写独立 subs，不是后台写 live；裸 frame 返回回调存在生命周期风险 | ReadOnly -> IndependentWrite / DeferredWrite | 快照继续独立；弱窗口/关闭排队，不能给 worker 当前模型写能力 |
| project.cpp | UpdateRelativePaths/SetPath/SetSubtitlesFilename；CloseVideo | 前者写四个关联路径；CloseVideo 写 AR/position 为显示状态；B3 UpdateVideoProperties 另经授权 | UnauthorizedWrite（工程关联元数据）；UI 状态写 | 元数据专门方法与 UI 状态分离；不为缩放/播放加入字幕 lease |
| video_controller.cpp、video_display.cpp | OnSubtitlesCommit -> LoadSubtitles；OnSeek/SetAspectRatio/SetZoom 等 | 复制到 renderer 后异步只写独立模型；位置/AR/zoom 是 UI，直接 Properties 写不是字幕行编辑 | ReadOnly / IndependentWrite / UI 状态写 | const 读；UI state 专用访问，不误计字幕事务 |
| dialog_fonts_collector.cpp | 构造 `subs(c->ass.get())` -> OnStart -> FontsCollectorThread -> FontCollector::GetFontPaths | 持有 live AssFile* 并送 worker；GetFontPaths 实现实际只读 Styles/Events，未发现模型赋值，但生命周期与主线程读取规则不符 | DeferredWrite 分类中的延迟访问，实际 ReadOnly | 主线程提取独立字体输入或快照；不需要字幕 WriteLease 来读取副本 |
| main.cpp | UnhandledException 的 `if(!c&#124;&#124;!c->ass...)` -> SubsController::Save | 检查本身只读，间接进入有副作用的 Save；崩溃恢复不能被普通 UI 检查遗漏 | ReadOnly -> UnauthorizedWrite / DeferredWrite | 独立恢复快照路径，与正常保存边界一起审 |

逐行表达式、定位、分类及迁移方向在附录 A；测试调用在附录 B 单列，测试中故意直接破坏模型不视为已授权生产代码。声明、构造时的未限定 `ass` 也已检查，不仅搜索 `c->ass`。

## 4. AssFile 公共 API、行、样式和附加数据

### 4.1 接口性质及建议

下表定义位置均指 `src/ass_file.h/.cpp`，精确调用点数量和每个调用者的所有权在附录 C；数量是静态源调用点，不是运行次数或简单 grep 命中数。容器每个 receiver 使用点可同时经 iterator/reference/节点 hook 产生多个后续写入，不能把行数当作风险数。

| 接口 | 定义位置 | 当前工程调用 | 独立文件调用 | 绕过风险 | 建议处理 |
| --- | --- | --- | --- | --- | --- |
| Info | ass_file.h public | Properties 对话框、Undo、Lua、layout | parser、writer、renderer | vector 的非 const 引用、SetValue、clear/assign/swap 全可写 | live 只读；受控 Script Info 值变更 |
| Events | 同上 | commands、selection、Undo、Lua、access | readers/export/preview | intrusive 迭代器、front/back、iterator_to、splice/swap_nodes、erase/delete；行字段全公开 | live 不暴露 mutable 节点；按 ID patch/增删/重排 |
| Styles | 同上 | StyleEditor/Manager、Undo、Lua、access | parser、预览、导出、catalog | 可变查找、字段赋值、delete 自动 unlink；重命名影响引用 | live const 查询；样式值与引用一起更新 |
| Attachments | 同上 | 附件窗口、Undo | parser/writer | vector 引用/索引/erase/assign | 受控附件值操作；Extract 保持只读 |
| Extradata、next_extradata_id | 同上 | binding、Lua、Save、Undo | parser、复制、比较投影 | map-like 值和引用分离，counter 可直接覆盖；AddExtradata 的 uint32++ 无耗尽检查 | 数据和行引用共同验证；counter 只归 owner，增加耗尽/重复防御 |
| Properties | 同上 | UI、关联媒体、Automation、导出偏好 | parser/ASS writer/swap | 混合 UI 与持久工程元数据，map[] 隐式写 | 逻辑分离 UiState 与 ProjectMetadata；ASS 格式暂不改 |
| iterator_to(AssDialogue&) | .cpp:96 | commands/find/spelling/selection/access | 无必要独立外部调用；容器静态 iterator_to 另算 | 检查 hook 是否 linked，不确认属于本文件；其他文件节点也可能通过 | live 内部查 ID；独立保留并考虑 owner 检查，禁止旧行跨修订使用 |
| LoadDefault | .cpp:43 | Close（未授权）；OnCommit 补默认项另为手写插入 | readers/preview | 可向 live 追加任意行/样式/Info | 独立保留；live 用授权安装默认状态 |
| InsertAttachment | .cpp:102 | AttachFile 有 scope | parser 用 vector，不调用此方法 | 函数自身没有 gate 校验 | live 由 access 执行；独立不需 Context |
| GetStyle(name) | .cpp:185 | 大量只读 + 已授权 style writes | storage replacement、导出查询 | 无 const overload；只读调用者被迫取得 mutable 指针；大小写不敏感返回首个 | 增加 const overload 并迁移读取；mutable 仅独立 owner/内部能力；同名冲突保持显式处理 |
| swap / operator= | .cpp:81/91 | Load/Close 无前置授权；Undo 只换 Events | 独立复制/安装 | 一次替换全部容器及 Properties，edit_gate/通知不交换；没有自动修订检查 | 私有 live 安装入口要求 lease；独立保持；不要仅公开换节点回调 |
| SetScriptInfo | .cpp:125 | OnOK scope；重采样入口 scope | Video Properties calculated、preview | vector 添加/删除/SetValue，无授权 | live Info patch，独立算法不变 |
| AddExtradata | .cpp:285 | binding scope；Lua 转换无 scope，可能在 worker | 独立 Lua export | 立即 append/counter++，取消 Lua 也不撤销这些 extra | 独立转换自带数据池；live 批次 remap 和引用完整性 |
| CleanExtradata | .cpp:330 | Save，无稳定前置授权 | 本源码未发现独立生产调用点 | 不是纯清理缓存；修改行 ExtradataIds 并 erase Extra；不 Commit | 选择主线程授权清理或仅清理保存副本；策略需确认 |
| Commit | .cpp:193 | C1-A scopes、Interaction；Lua/Load/Close 先写后 Commit | 重采样 calculated、独立模型允许 Commit | 重新写 Row、PushState、通知；NoteLegacyCommit 不检查合法写任务；不 Commit 的裸写更无检测 | live Commit 仅由带验证能力的访问层调用；独立保留 |
| LinkAdjacentLine | .cpp:221 | C1-A time/subs_edit_box；B1 Interaction 全集合授权 | 无独立生产 caller | 间接写邻行，不能只授权活动行 | 复用 Interaction 验证全依赖，保持 exact_milliseconds 语义 |
| Sort member/static | .cpp:259/263 | grid 的 12 个排序 operator 有 scope | 六个格式转换的副本；member 委托 static | intrusive sort/splice 改顺序，无前置 gate | live 排序/重排 ID 受控；独立保持原算法 |
| 构造/复制/析构 | .cpp:36–94 | Context owner；快照来源 | readers/export/renderer | public owner 可析构当前文件；普通深复制新建行 ID，不能随意拿来原地替换 | 隐藏 live owner；保留复制语义/ID 空洞；独立不附 gate |
| GetScriptInfo/AsInt、GetResolution/Layout/EffectiveLayout、GetStyles、GetYCbCrMatrix、GetExtradata、comparators | .h/.cpp | 只读查询 | 读取、导出、比较 | 返回 string_view/const 引用不是跨修订快照；EffectiveLayout 读 Project 视频状态 | 保留同步只读；跨回调用值或 revision；比较不能依赖 UI Context |
| AddCommitListener/AddUndoManager、IsNotifying | .h signal adders | 构造各观察者、SubsController | calculated 重采样监听 | 订阅本身非模型写；public AddUndoManager 可在 PushState 插入任意回调；payload 含 mutable single_line/commit_id | const 可订阅 Commit；Undo manager 注册限历史实现，payload 只读/ID，历史维护单独阶段 |

### 4.2 行和样式的直接写入面

`AssDialogueBase` 的 Id、Row、Comment、Layer、Margin[3]、Start、End、Style、Actor、Effect、ExtradataIds、Text 均为 public。Start/End 是可赋值的 `agi::Time`，字符串和引用数组是 flyweight；共享底层值不等于只读字段，给字段赋另一个值仍修改节点。`AssDialogue(AssDialogue const&)` 分配新 ID，而 `AssDialogue(AssDialogueBase const&)` 保留 ID；不能把两种复制混淆。StripTags、UpdateText、整对象/Base 赋值同样可修改 Text，不能只搜 `.Text =`。

`AssDialogue`/`AssStyle` 公开继承 `AssEntryListHook`（auto_unlink）。持 mutable 节点可 `delete`、unlink 或交换 hook，绕过容器包装。所有 public 字段无需分别改成 setter：先保证业务拿不到 live mutable 节点，独立值继续可写；禁止公开 callback(AssDialogue&) 作为替代漏洞。

`AssStyle` public 字段包括 name/font/fontsize、四种颜色、bold/italic/underline/strikeout、scalex/scaley/spacing/angle、borderstyle/outline_w/shadow_w/alignment/Margin/encoding。UpdateData 改内部序列化缓存，SwapData 改全部值但保持 hook；默认赋值也可覆盖名称。名字不敏感查找取首个，不提供稳定样式 ID。live 重命名必须同时处理行 Style 和覆盖标签 `\r`，不能通过 SetStyleField(name) 偷改 name。独立 StyleStorage 拥有自己的 unique_ptr，不属于工程门禁。

`AssInfo::SetValue`、Info vector 的替换，附件 vector 的 mutable 引用/赋值，ExtradataEntry 的 id/key/value、`next_extradata_id`、行 ExtradataIds 与 binding key 都是入口。绑定的组扩展仅遍历数据；Bind/Unbind 才是模型写。未知 extra 要保持原语义，不借收口清洗用户数据。

## 5. SelectionController：选择状态与可变能力分开

| 接口 | 实际作用 | 是否修改字幕 | 是否需要 WriteLease | 迁移方案 |
| --- | --- | --- | --- | --- |
| 构造(AssFile&,gate)/Context 构造 | 借用当前模型，保存 mutable file* | 否 | 初始化绑定不等于编辑 | 只给内部生命周期建立绑定，不公开当前 file* |
| ReadActiveLine/ReadSelectedLines，无 token | 检查 owner thread，返回 const 指针/值 vector | 否 | 否 | 同步读可保留；不是永久快照，也没有自动检查关闭 token |
| 上述带 RevisionToken overload | gate 身份/修订验证后读取 | 否 | 否 | 跨回调用 token 或保存 ID/值 |
| GetActiveLine | const getter 返回 AssDialogue* | getter 不写，但调用者可任意改字段 | 读取不需；后续模型写必须 | 删除公开 mutable getter，改 Read/ActiveID |
| GetSelectedSet | 返回 `set<AssDialogue*> const&`，pointee 可写 | 同上 | 同上 | 只读指针值集合或 ID，不能只给 set 加 const |
| GetSortedSelection | 分配 vector<AssDialogue*> 并按 Row 排序 | 仅临时 vector，不改模型 | 否 | const/ID 有序视图，保留文件顺序 |
| SetActiveLine | 安装活动指针、写 Properties.active_row，发活动通知 | 不改字幕行、样式、ID；写 UI | 不因选择本身增加字幕 lease | SetActiveID；主线程/存活/成员归属验证 |
| SetSelectedSet | 可选 ExpandBoundSelection，再整体替换 selection；即使相同也通知 | 不改字幕，只读 binding | 否 | ID 安装，保留可禁用绑定扩展；明确 no-op 通知策略 |
| SetSelectionAndActive | 同时赋两个状态，写 active_row，然后先 selection 通知、后 active 通知 | 不改字幕 | 否 | ID；通知次序需确认，不能静默按头文件修正 |
| NextLine/PrevLine | 用 iterator_to 定位相邻节点并安装选择 | 不改字幕及 ID | 否 | 按当前 ID 安全导航，旧/异文件节点拒绝，不读悬空 Row |
| AddSelectionListener | 同步通知，无模型写 payload | 本身不写；回调可能写 | 注册不需；回调写需授权 | 选择 dispatch 的重入政策独立于 Commit 通知 |
| AddActiveLineListener | payload 为 mutable AssDialogue* | 间接泄漏 live 写能力 | 注册不需 | const payload 或 ID；普通显示观察者不能取得写指针 |
| PrepareSilent | ComparisonSession 下验证当前模型 ID 并预分配 set；去重所选 ID | 不改模型/选择，不分配行 ID | 用 comparison session，不用 WriteLease | 保留，不能混同 ordinary UI 选择接口 |
| InstallSilent | 验证线程/owner/修订/session，再无分配 swap + active/UI row；不通知、不扩组 | 不改字幕 | ComparisonSession | 保留为受控内部安装，未来需基于最终模型重新 Prepare |
| PreparedSelection | move-only，保存旧模型节点指针和 owner/revision | 否 | 凭 comparison/session 使用 | 禁止跨模型替换复用；发布顺序另设计 |

旧 setters 不检查 owner thread、gate、指针成员归属或是否已经失效；GetActiveLine 等旧 getters 也没有新 Read 的线程检查。选择控制器本身不分配或改变行 ID。PrepareSilent 检查 live 重复 ID，但重复 requested IDs 被 set 去重，不是重复请求拒绝；不能把 Interaction 的重复目标拒绝语义套到选择集合上。

UndoInfo::Apply 先保留旧 Events，重建当前模型、COMMIT_NEW 通知，再安装新选择。旧选择暂时指向保留的旧节点；B1 已为此防御。这个局部顺序不等于比较候选发布安全：Styles 及其他观察者生命周期、显式确认、最终模型的 PreparedSelection、必要观察者清单仍未接入 SubtitleRebindBatch。C0 的 silent 安装是基础能力，不是现成的原子发布流水线。

## 6. 已证实的旁路及与历史说明的差异

1. **公开 owner/节点**：任意业务 `c->ass->Events.front().Text=...` 或 `selectionController->GetActiveLine()->Text=...`，无需 gate。甚至 `const Context*` 也可。当前 C1-A 入口受控，不等于底层不能被其他入口调用；本轮不把未执行的示例称作已运行漏洞测试。
2. **加载/关闭**：Project -> SubsController::Load/Close -> swap/LoadDefault -> Commit。没有前置 scope，比较期间 NoteLegacyCommit 只推进修订；到 OnCommit 尝试 TryWrite 时，live 模型可能已经替换。失败不构成回滚。旧文件关联 gate 保留在原 AssFile 对象，但不能因此认为新字幕快照属于旧任务。
3. **保存清理**：手动 subtitle/save -> Save -> CleanExtradata，修改 Extra 和行引用；没有 Commit，因此仅靠 revision token 也发现不了。AutoSave 则先复制再后台写，二者不能统一标成“后台修改当前工程”。
4. **Lua 工作期间**：LuaCommand::operator() -> LuaAssFile(live) -> LuaThreadedCall/BackgroundScriptRunner -> ObjectIndexWrite/Append/Insert -> LuaToTrackedAssEntry -> LuaToAssEntry -> live AddExtradata。稍后 ProcessingComplete 才安装 Info/Styles/Events 并 Commit。Cancel 只处理 allocated/queued lines，未回滚 Extra；最终 Commit 授权太晚。读取 `aegisub.project_properties` 的宏也经保留 Context 读当前 Properties，不能只修最终 apply_lines。
5. **Lua 只读上下文也有写副作用**：Validate/IsActive/GenerateConfigDialog 使用 can_modify=false，但 LuaParseKaraokeData 直接 LuaToAssEntry(L,ass)，带 extra 表即可经过 AddExtradata；该函数不调用 CheckAllowModify。需要把解析放到独立数据池，不是仅改 can_modify 默认值。普通无 extra 的只读调用本身不应误标成必然写。
6. **元数据隐式/析构写**：ExportFilter::GetConfigDialogWindow 中 map[] 的读取会插入；DialogExport 析构写 export_filters；脚本列表通过 UpdateProperties/SaveLoadedList 写当前 Properties。这些不修改 Text，但 public 模型暴露问题真实存在，必须明确元数据权限和取消语义。
7. **通知期的另一条入口**：TryWrite 检查 IsNotifying，Interaction::Current 同样检查；但公开 `subtitleEditGate.TryBeginWrite()` -> `subtitleAccess.Edit(lease)` -> WriteAccess::Check 只验证 owner/token/thread，未检查 file->IsNotifying。已有 WriteAccess 也可在 AnnounceCommit 回调中调用 setter。它有 lease，不是“无授权”，却能绕过普通入口的通知期拒绝策略。PushState 时 notifying 尚未置位，任意 AddUndoManager callback 也不限于受信历史维护。
8. **后台只读 live 借用**：FontsCollectorThread 持 live file* 读 Styles/Events；不是已发现后台写行，却违反所属线程和生命周期目标。应在主线程提取独立输入；不要给后台 live pointer 套一层 WriteLease 就宣称修好。
9. **全容器/节点替换**：swap/赋值、Lua apply_lines、Undo 恢复、intrusive hook/delete 均可越过仅包装字段 setter 的方案。Undo/Redo 的已授权路径要保留，并将其能力变成受信内部接口；不另造 Undo 格式。

历史文档差异明确记录：

- C0 所谓“默认 const 读取”确实由 Read() 实现，但不涵盖公开 Context owner 与 Selection；历史文档也将它们列为缺口，不能把 C0 解读为完整隔离。
- C1-A 的“AnnounceCommit 拒绝新的普通写操作”只在 TryWrite/相应业务入口成立，不能推广为 WriteAccess 或任意 gate 注册也受同样检查。需要新增测试而非引用现有通知测试作全局证明。
- SelectionController 头文件声称 SetSelectionAndActive 先活动行通知再选择通知，`.cpp:108–110` 实际相反；SetSelectedSet 的 no-op 不通知说明与实现也不一致。本文不修改实现或通知契约，需单独决策。
- C1-A 早期表格把 StyleEditor 的当前样式定位描述为“按名称”，实际 Apply（dialog_style_editor.cpp:430–440）先验证 revision，再按旧 const 指针与当前集合成员的身份相等定位，以保留重复名称行为；不是仅按名称查找。收口时应保留这项防歧义语义。
- C1-B 前置调查将 Translation 写作 modeless，实际构造/调用使用 modal；B3 最终报告已按 modal 说明。Styling 才是 modeless。纯视频/缩放仍为 UI，不因 C1-C1 调查而扩大字幕门禁。
- B3 及普通入口报告没有承诺全工程 API 收口；本轮发现的 Lua/保存/加载旁路属于已声明的 C1-C 缺口，不据此回退或覆盖先前迁移。

其他共享入口已沿当前 caller 确认：`SubtitleFormat::StripTags/StripComments/ConvertNewlines/RecombineOverlaps/MergeIdentical` 修改传入的文件，但当前格式 writer 先创建 copy；`AssFixStylesFilter::ProcessSubs` 和 `AssTransformFramerateFilter::ProcessSubs/TransformFrameRate` 从 AssExporter 接收独立 subs，属于 IndependentWrite；`SubtitlesProvider::LoadSubtitles(AssFile*,time)` 虽签名非 const，实际只序列化 Info/Styles/Attachments/Events，当前 caller 为 renderer/preview 自有副本，属于 ReadOnly，可增加 const 签名而无需字幕 lease。不能仅按参数含 `AssFile*` 判定为越权；同样不能保留可把 live 传给 mutable transformer 的公开路径。

Context 的其他 public 服务也需审查可达性：`subsController` 的 Load/Close/Save 已列为间接修改入口；`project` 的媒体/字幕生命周期会触发它们；`subtitleAccess`、`subtitleEditGate` 为 public owning service/gate，可直接绕过 TryWrite 策略（见通知期路径），目标应公开受控服务引用而非可 reset 的业务 owning pointer。门禁可申请 lease 本身是合法能力，最终修改入口必须独立验证线程、工程、通知阶段和数据依赖。未发现主线程之外的已迁移 B1/B2/B3 当前模型写回，不能把 Lua 的混合 live 使用与独立 renderer 混同。

## 7. 独立模型兼容性与目标所有权

| 对象 | 当前流向 | 目标权限 |
| --- | --- | --- |
| 活动工程 AssFile | Context 唯一 owner，access/selection/controllers 借用 | 必须工程授权；owner 私有，公共同步 Read 只给 const |
| 比较基线 | ReadBaseline 的独立文件 -> ProjectDocument/AnalyzeDependencies | 不依赖当前工程 WriteLease，读取取消/字段能力保持 |
| 独立读取/导入 | SubsController::Load 的 temp、格式 reader、AssParser、MKV target | 普通 mutable AssFile；安装到 live 前才需工程授权 |
| 临时预览 | SubtitlesPreview 自有 sub_file；AsyncVideoProvider 主线程复制后 worker 自有 subs；Drawing 独立行 | 独立可写，不引入 Context 或 live lock |
| 候选模型 | 比较应用尚未实现 | 独立构造；发布需自身事务及目标工程授权，C1-C1 不实现应用引擎 |
| 导出 | AssExporter::Export 的 subs -> filters/format copies | 保留 mutable 处理，不能要求当前工程 lease；当前 export metadata 另处理 |
| 独立样式库 | AssStyleStorage 自有 unique_ptr，parser/catalog 默认加载 | 保留 mutable；导入当前样式时走工程能力 |
| UndoInfo/历史临时 old | 值快照保留 IDs；Apply 暂留旧 Events | 读取历史不需模型写能力；恢复当前模型需受控授权与通知顺序 |
| 单元测试独立模型 | 本地 AssFile、自己的 gate/access 测试对象 | 保留直接赋值用于构造数据；生产 owner 不能因测试提供公共解锁后门 |

不全局私有化 AssDialogueBase/AssStyle 的每个字段，不把每个 AssFile 都变成 Context 子对象，不把独立文件自动绑定当前工程。可以保留 AssFile 作为自由可变的数据容器类型，封闭的是**到当前实例的可变可达性**。独立对象一旦作为 live owner 接管，所有来源 alias 必须失效/不能继续保留；安装采用唯一拥有的数据移动/受控节点转移，不允许仍被外部 mutable 引用指向同一批节点。

## 8. 最小目标接口

### 8.1 只读面与所有权

- 将拥有者移入 Context 私有成员或 SubtitleProjectAccess 私有 owned state；选择其中一种，不双重拥有。Context 不公开 mutable unique_ptr、AssFile*、AssFile&，也不返回 mutable controller 所持的 file。
- 保留 `Read()`/`Read(token)`；为 AssFile 增加 `GetStyle(name) const -> AssStyle const*`。Commit 订阅通过只读 facade 转发或 const signal adders，不为订阅暴露文件所有者；AddUndoManager 仅历史实现可用。
- Read 的 const 引用限所属线程同步使用。跨回调存 ID/值/RevisionToken；只读后台用独立快照/专用输入。不能声称 const 引用自动冻结文件。
- Selection 的公开读/通知输出 const/ID，普通设置输入 IDs（包括禁用绑定扩展），内部才临时解析节点。普通 UI 选择不申请字幕 WriteLease，但必须验证所属线程、生命周期、成员归属和通知重入策略。

### 8.2 授权写面

复用 WriteScope、WriteAccess、Interaction，不另建全局锁。只在**实际需要的操作族**补齐能力：

| 操作族 | 复用/最小补齐 | 禁止的简化 |
| --- | --- | --- |
| 行值更新 | 共用 UpdateRows 的完整 ID/重复/Row 检查；普通 scope 与 Interaction 入口共用内部实现；必要字段 mask 避免覆盖未编辑字段 | 一字段一个新 wrapper；将过期整行无条件覆盖 |
| 行插入/删除/重排 | 保留 Drawing InsertBefore 窄语义；按实际 commands 提取值输入/ID 顺序，在内部创建或删除节点；prepare/validate 再修改 | 向业务返回 list& 或 live iterator；每次键入复制全部工程 |
| 样式/引用 | 复用 Apply/StyleRenamer 算法，在独立值上计算；内部批次处理同名覆盖、删除、顺序、Style/\r 依赖 | 公开 RenameField 或裸 AssStyle*，忽略引用 |
| Info/附件/Extra | 值批次、合法 counter、目标引用验证；绑定沿用既有 key 规则 | 清理未知 extra；暴露 allocator/counter；每条记录一个 boilerplate API |
| Commit/Undo 恢复 | 现有历史存储与 amend id 不变；受信内部在有效授权下重建/提交，普通观察者只读 | callback(AssFile&)；无条件私有 friend 整个业务模块；仅在 Commit 之后检查 |
| 完整 live 安装 | 专门受控的内部 install，验证工程/revision，先准备数据，安装前授权；独立读取过程无 gate | 公共 Replace(AssFile&) 作为任意人可保存 raw alias 的后门 |

每次实际写入检查 owner 活着、线程正确、lease 属本工程且有效、允许的通知阶段；Interaction 另检查 revision/目标和原字段依赖。WriteLease 表示任务生命周期，不保证内容新鲜，不替代 Interaction；外部无关写会推进代数，不能让旧快照自动重绑。

通知阶段要区分：受信 PushState 历史维护（补默认行/历史快照）与普通 AnnounceCommit。前者需要狭窄内部能力，后者拒绝所有对 live 的受控写，包括已创建 WriteAccess。选择通知的重入策略独立决定；不能用一个“正在通知”的全局布尔量代替工程身份、任务与阶段验证。保留现有 Signal 异常传播，本轮不设计原子发布。

### 8.3 Properties 的边界

建议将逻辑访问分为 `UiState`（active_row/scroll/video_position/zoom/AR）与 `ProjectMetadata`（关联媒体/脚本/导出偏好/样式库/automation_settings），可先保留原存储结构和 ASS header，不做文件格式迁移。UI 通过专门方法更新，无字幕 revision/WriteLease；需要保存的元数据由 owner-thread 的显式接口更新，是否参与比较的修订域、拒绝策略和脏标志由负责人确认。不能让 UI setters 接受任意 ProjectProperties member pointer，从而顺带修改 subtitle metadata。

## 9. 渐进实施计划与预计文件

不能机械地先 private Context::ass、留待后两批再改 Selection/containers：它会使几乎所有旧写模块无法构建，或迫使添加同样可绕过的 GetMutableAss。建议按依赖调整 a/b/c 的具体内容，保持每批明确的未完成边界。

| 批次 | 可构建交付范围 | 预计生产文件 | 验收及提交边界 |
| --- | --- | --- | --- |
| C1-C1a：受控值能力和读取迁移 | const 样式查找/Commit 订阅；统一普通写与 Interaction 的验证；补实际需要的行/结构/样式/Info/Extra/附件操作，分功能迁移 C1-A/B 已授权 caller；明确中间态 ass 尚未最终私有化 | subtitle_project_access.h/.cpp、ass_file.h/.cpp；command/edit/grid/subtitle/time/tool.cpp；subs_edit_box.cpp；base_grid.cpp；subtitle_binding.cpp；search_replace_engine.cpp；dialog_properties/attachments/shift_times/timing_processor/spellchecker/style_editor/style_manager；只读 grid_column/subs_edit_ctrl/dialog_resample/frame_main/video_box；B1/B2/B3 listener 接口调用 | 每个功能族构建/生产入口测试后提交，不把全部业务迁移压成一个超大提交，也不为一个 getter 单独提交；中间态不得宣布 API 已封闭 |
| C1-C1b：选择能力收口 | mutable getters、mutable signal payload 改 const/ID；普通选择 setters 按 ID；Undo/Redo 选择恢复及绑定行为；UI state 访问分离 | selection_controller.h/.cpp；base_grid、command/*、subs_controller、project、search_replace_engine、initial_line_state、subs_edit_box、video_controller、visual_tool、dialog_selection/style_manager/styling/translation、audio_* 监听签名；context 相关 UI state facade | 编译期拒绝通过选择 getter/通知修改 live；选择仍能在无写租约时工作；通知次序单独确认后测试 |
| C1-C1c：owner 封闭及剩余适配 | 私有唯一 owner；撤掉全部公共 raw mutable live 入口；load/close/save、Lua、metadata 只能通过受控内部能力或独立模型；字体收集输入独立化 | include/aegisub/context.h、context.cpp、project.h/.cpp、subs_controller.h/.cpp、auto4_lua.h/.cpp、auto4_lua_assfile.cpp、auto4_base.h/.cpp、dialog_export.cpp、ass_exporter.cpp、dialog_fonts_collector.cpp、main.cpp、video_controller/display；access、selection 的内部绑定 | owner/Selection 两条通道均 compile-fail；Lua/保存/加载任务尚未解决则本批阻塞，不能用永久 LegacyMutable 适配宣称通过 |

上述 a 中能力提取按行编辑、结构/样式、附加数据/附件等功能阶段提交；每次完成一个完整功能族才提交。具体提交名称在编码确认后拟定 `<type>(<scope>): <description>`，本轮不创建这些提交。实际编码时每批重查 PR、远端与用户文件，不复用本次权限快照作为未来写授权。

**依赖决策**：若希望 C1-C1 仅改公共 API、Lua 和加载保存生命周期另属 C1-C2/C1-C3，则先交付 a/b 的准备性迁移，完成 C2/C3 的受控独立处理后再执行 c 的最终 owner 封闭。若要求 C1-C1 结束时已经不存在当前模型旁路，则必须将这些路径的最小适配纳入本阶段；不能既完全推迟它们又宣称当前工程所有写入已受控。Lua 多 undo point、取消 extra 和后台只读参数不是加一个 scope 即可解决的工作量。

独立格式/解析器默认不需要大规模修改。只有新增 const overload、明确独立参数类型、封闭可误传 live 的公共发布入口等具体需要时再动。预计测试文件：tests/tests/subtitle_project_access.cpp、subtitle_selection.cpp、subtitle_edit_gate.cpp、ordinary_edit.cpp、subtitle_compare.cpp 及现有测试目标配置；必要编译负例由构建 harness 执行，不加第三方依赖。

## 10. 验证计划、风险和完成标准

本轮仅调查，未重新运行构建或功能回归，不把上一轮的 91/436/33 结果写作本轮执行结果；现有测试只能证明其覆盖范围，不能证明本轮发现的旁路均被拒绝。

| 验证层 | 必须新增/保留的检查 | 判定 |
| --- | --- | --- |
| 编译正例 | 独立 AssFile 构造/解析/修改/导出/预览；独立基线投影；候选值构建；const live 阅读及订阅 | 不需 Context，独立可变能力保留 |
| 编译负例 | Context owner reset/get/deref 取得 mutable、Read().Events/Styles/Info/Extra 写入、Selection getters/notification 写字段、非法 live parser/format mutable target、保存跨回调 mutable live 引用的公共接口 | 真正的 expect-compile-failure/类型约束检查，不只靠 grep 为零；成员不存在或返回 const 类型均验证 |
| 有效写授权 | 同工程 lease/scope 正常写；嵌套普通编辑复用租约；Interaction 更新目标；正常结束/异常释放 | 保持 C0 行为；无任务泄漏 |
| 拒绝写入 | 无 lease、lease 过期、异工程、关闭、错误线程、comparison 活动、stale interaction；重复/缺失/异文件 ID、1ms 原字段变化、重排、未知 extra、同名样式冲突 | 检查整个模型/历史/选择/任务计数，无前几行已写；不是只检查 Commit 返回值 |
| 通知 | AnnounceCommit 中新 scope、已创建 WriteAccess、直接 gate+Edit 均拒绝；PushState 只有受信历史能力；选择回调重入按确认政策 | 不扩大历史回调能力，不改 signal.h |
| 普通/结构编辑 | 71 commands、编辑框、网格、查找替换、插删/排序/绑定/附件/样式及重命名引用 | 原功能、Undo amend、顺序/ID/标签/附加数据不变 |
| B1/B2/B3 | 全部现有真实 wx 事件/生产入口测试；音频、视觉、Drawing、Styling、Translation、Kanji、Video Properties 的确认取消、外部改动、销毁和异常 | 不把直接调用 Commit 冒充真实对话框测试 |
| 历史及发布边界 | Undo/Redo 旧节点保留、样式缓存、选择恢复、observer 异常；Prepare/Install 错误工程/修订/重复请求去重/最终模型 | C0 silent 选择测试继续通过，不假装原子发布已实现 |
| I/O/独立模型 | ASS 全字段保存重开、手动 Save 清理、副本 AutoSave、所有现有 reader/export，基线 whitespace/cancellation/fields；parser 与样式库 | 保存策略确认后才改行为；隔离目录，禁止旧 setup |
| Lua | run/Validate/IsActive/config/parse_karaoke_data 的 extra；cancel/error/multiple undo point；后台和主线程边界；项目切换；独立导出 Lua | 输入独立、取消无 live extra、发布前授权、无跨工程旧结果 |
| 后台与 UI | 字体收集独立输入；autosave 返回回调在关闭后；Properties metadata/UI；选择、播放、缩放无字幕租约仍工作 | UI 不污染字幕修订；无悬空 live/frame |
| 构建 | 每批 Windows x64 Release 主程序及 3 测试目标；已有基础/模型/应用全回归；条件允许 macOS/Linux | 本轮不承诺未执行平台通过 |

主要风险：intrusive hook 自动解绑和节点所有权；普通复制新 ID 与历史复制保留 ID；mutable payload/旧借用遗漏；只读 metadata 的 map[]；Save 与 OnCommit 嵌套；Lua 多历史点及后台参数；ASS 保存语义和 UI Properties 的混合；选择通知次序和绑定扩展；新 API 对一万行字幕的复制/验证开销。高频单行编辑只准备目标值，不每次 deep-copy 全工程。所有 batch 首先构造候选值和验证完整集合，再写入；这不等于承诺任意 observer 异常的全工程原子回滚。

人工清单保留：实体键盘/鼠标/焦点、音频设备/真实视频、复杂 Karaoke、HiDPI/多显示器、完整主窗口关闭和加载重入、脚本进度对话框取消。自动事件测试、接口探针、编译测试分别报告，不互相冒充。当前原生桌面项目没有移动端实现，本轮没有新增需要另验持久化的功能。

完成标准：可达当前模型的全部写入口均有工程授权、独立模型可变不受损、旧 mutable getter/payload/owner 无公开旁路、运行时通知/线程/失效拒绝及全部回归通过、人工项目明确记录后，才可宣布 C1-C1 API 收口完成；不因此宣布 C1-C 的异步生命周期、比较 UI 或原子发布已经完成。

## 11. 需要负责人确认

1. 是否接受按依赖调整 a/b/c：先受控值操作和业务迁移，再选择收口，最后 owner 私有化；中间交付明确仍不完整？还是要求首批就同时迁移全部直接写 caller，以兑现“Context 完整收口”？
2. Lua、load/close/save 的最小隔离适配纳入 C1-C1c，还是 C1-C2/C1-C3 完成后再回来封闭 owner？不能保留公开 LegacyMutable 作为永久兼容。
3. Properties 按 UI state 与持久 metadata 分开访问是否可行？元数据是否参与比较修订域、写拒绝及脏标志？建议 UI 不参与字幕 lease；ASS header/保存格式先保持不变。
4. CleanExtradata 保留“保存时修改 live”并授权，还是改为只清理保存副本？后者改变当前数据及 Undo/保存重开关系，未经确认不采用。
5. Selection 通知暂保留实际“先 selection 后 active”和相同选择仍通知，另修头文件；还是明确改变行为并逐观察者回归？建议此次收口优先保持实际行为，不顺带改交互。

依据本次任务“完成报告后，等待项目负责人确认，再开始 C1-C1a 编码”，到此仅交付报告。确认前不修改生产代码、不创建功能提交、不推送。

## 附录 A. Context::ass 完整生产调用索引

每条表格行覆盖一条源代码行中的全部 Context::ass 表达式；不把扩展名字符串算成访问。分类经正文调用链核对，既有授权不会因 API 类型可变就被改称越权。`PUSH_FIELD` 宏定义只有一条源码行，展开字段另列；中间 alias 的后续行为见正文与附录 C/D。

| 文件:行 | 类/函数 | 访问表达式（整条源语句） | 实际行为 | 分类 | 是否需要迁移 |
| --- | --- | --- | --- | --- | --- |
| src/ass_exporter.cpp:84 | AssExporter::Export | `AssFile subs(*c->ass);` | 先复制当前模型；后续写独立对象 | ReadOnly → IndependentWrite | 只读来源，保留独立写 |
| src/audio_karaoke.cpp:61 | AudioKaraoke::AudioKaraoke | `, file_changed(c->ass->AddCommitListener(&AudioKaraoke::OnFileChanged, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/audio_timing_dialogue.cpp:428 | AudioTimingControllerDialogue::AudioTimingControllerDialogue | `, commit_connection(c->ass->AddCommitListener(&AudioTimingControllerDialogue::OnFileChanged, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/auto4_base.cpp:188 | ExportFilter::GetConfigDialogWindow | `std::string const& val = c->ass->Properties.automation_settings[GetScriptSettingsIdentifier()];` | map[] 可能插入 / 写脚本或导出配置 | UnauthorizedWrite（工程元数据） | 显式 metadata 查询与更新 |
| src/auto4_base.cpp:199 | ExportFilter::LoadSettings | `c->ass->Properties.automation_settings[GetScriptSettingsIdentifier()] = config_dialog->Serialise();` | map[] 可能插入 / 写脚本或导出配置 | UnauthorizedWrite（工程元数据） | 显式 metadata 查询与更新 |
| src/auto4_base.cpp:373 | LocalScriptManager::Reload | `auto const& local_scripts = context->ass->Properties.automation_scripts;` | 读取已加载脚本列表 | ReadOnly | 只读 metadata |
| src/auto4_base.cpp:474 | LocalScriptManager::SaveLoadedList | `context->ass->Properties.automation_scripts = std::move(scripts_string);` | map[] 可能插入 / 写脚本或导出配置 | UnauthorizedWrite（工程元数据） | 显式 metadata 查询与更新 |
| src/auto4_lua.cpp:340 | project_properties | `#define PUSH_FIELD(name) set_field(L, #name, c->ass->Properties.name)` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:352 | project_properties | `set_field(L, "audio_file", c->path->MakeAbsolute(c->ass->Properties.audio_file, "?script"));` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:353 | project_properties | `set_field(L, "video_file", c->path->MakeAbsolute(c->ass->Properties.video_file, "?script"));` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:354 | project_properties | `set_field(L, "timecodes_file", c->path->MakeAbsolute(c->ass->Properties.timecodes_file, "?script"));` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:355 | project_properties | `set_field(L, "keyframes_file", c->path->MakeAbsolute(c->ass->Properties.keyframes_file, "?script"));` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:820 | selected_rows | `int offset = c->ass->Info.size() + c->ass->Styles.size();` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:839 | LuaCommand::Validate | `auto subsobj = new LuaAssFile(L, c->ass.get());` | Lua 只读 wrapper；parse_karaoke_data extra 仍可写 live | ReadOnly / UnauthorizedWrite（间接） | 独立 Lua 输入，消除解析副作用 |
| src/auto4_lua.cpp:843 | LuaCommand::Validate | `push_value(L, active_line->Row + c->ass->Info.size() + c->ass->Styles.size() + 1);` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:876 | LuaCommand::operator() | `auto subsobj = new LuaAssFile(L, c->ass.get(), true, true);` | live Lua wrapper 跨后台至 ProcessingComplete | DeferredWrite / UnauthorizedWrite | 任务登记 + 独立工作数据 + 主线程授权写回 |
| src/auto4_lua.cpp:878 | LuaCommand::operator() | `int original_offset = c->ass->Info.size() + c->ass->Styles.size() + 1;` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:951 | LuaCommand::operator() | `auto it = c->ass->Events.begin();` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:953 | LuaCommand::operator() | `while (row > prev && it != c->ass->Events.end()) {` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:957 | LuaCommand::operator() | `if (it == c->ass->Events.end()) break;` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:963 | LuaCommand::operator() | `if (new_sel.empty() && !c->ass->Events.empty())` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:964 | LuaCommand::operator() | `new_sel.insert(&c->ass->Events.front());` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:983 | LuaCommand::IsActive | `auto subsobj = new LuaAssFile(L, c->ass.get());` | Lua 只读 wrapper；parse_karaoke_data extra 仍可写 live | ReadOnly / UnauthorizedWrite（间接） | 独立 Lua 输入，消除解析副作用 |
| src/auto4_lua.cpp:986 | LuaCommand::IsActive | `push_value(L, active_line->Row + c->ass->Info.size() + c->ass->Styles.size() + 1);` | 读属性/计数/结果行，或为 UI 选择定位 | ReadOnly（跨线程风险另见正文） | 只读/ID；Lua 输入独立 |
| src/auto4_lua.cpp:1090 | LuaExportFilter::GenerateConfigDialog | `auto subsobj = new LuaAssFile(L, c->ass.get());` | Lua 只读 wrapper；parse_karaoke_data extra 仍可写 live | ReadOnly / UnauthorizedWrite（间接） | 独立 Lua 输入，消除解析副作用 |
| src/base_grid.cpp:94 | BaseGrid::BaseGrid | `context->ass->AddCommitListener(&BaseGrid::OnSubtitlesCommit, this),` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/base_grid.cpp:141 | BaseGrid::OnSubtitlesCommit | `bool bound = std::any_of(context->ass->Events.begin(), context->ass->Events.end(), [&](auto const& line) {` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/base_grid.cpp:142 | BaseGrid::OnSubtitlesCommit | `return !GetSubtitleBinding(*context->ass, line).empty();` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/base_grid.cpp:221 | BaseGrid::UpdateMaps | `for (auto& curdiag : context->ass->Events)` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/base_grid.cpp:451 | BaseGrid::OnScroll | `context->ass->Properties.scroll_position = yPos = newPos;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/base_grid.cpp:490 | BaseGrid::OnMouseEvent | `context->ass->Commit(_("comment change"), AssFile::COMMIT_DIAG_META, -1, target);` | 注释写或私有授权行表 | AuthorizedWrite | 行 ID patch/选择 ID |
| src/base_grid.cpp:544 | BaseGrid::OnMouseEvent | `if (!GetSubtitleBinding(*context->ass, *target).empty()) {` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/base_grid.cpp:570 | BaseGrid::OnMouseEvent | `if (!GetSubtitleBinding(*context->ass, *target).empty())` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/base_grid.cpp:642 | BaseGrid::ScrollTo | `context->ass->Properties.scroll_position = yPos = nextY;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/base_grid.cpp:668 | BaseGrid::AdjustScrollbar | `context->ass->Properties.scroll_position = yPos = mid(0, yPos, rows - 1);` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/base_grid.cpp:706 | BaseGrid::RowsForWrite | `for (auto& row : context->ass->Events) rows.push_back(&row);` | 注释写或私有授权行表 | AuthorizedWrite | 行 ID patch/选择 ID |
| src/command/edit.cpp:150 | paste_lines | `c->ass->Commit(_("paste"), paste_over ? AssFile::COMMIT_DIAG_FULL : AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:329 | update_lines | `c->ass->Commit(undo_msg, AssFile::COMMIT_DIAG_TEXT, -1, sel.size() == 1 ? *sel.begin() : nullptr);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:336 | toggle_override_tag | `AssStyle const* const style = c->ass->GetStyle(line->Style);` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/edit.cpp:362 | show_color_picker | `AssStyle const* const style = c->ass->GetStyle(line->Style);` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/edit.cpp:392 | show_color_picker | `commit_id = c->ass->Commit(_("set color"), AssFile::COMMIT_DIAG_TEXT, commit_id, sel.size() == 1 ? *sel.begin() : nullptr);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:531 | edit_font::operator() | `const AssStyle *style = c->ass->GetStyle(line.line->Style);` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/edit.cpp:601 | delete_lines | `for (auto& diag : c->ass->Events) {` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:617 | delete_lines | `c->ass->Events.remove_and_dispose_if([&readonly_selection](AssDialogue const& e) {` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:630 | delete_lines | `c->ass->Events.push_back(*new_active);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:633 | delete_lines | `c->ass->Commit(commit_message, AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:701 | duplicate_lines | `auto start = c->ass->Events.begin();` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:702 | duplicate_lines | `auto end = c->ass->Events.end();` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:718 | duplicate_lines | `c->ass->Events.insert(insert_pos, *new_diag);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:755 | duplicate_lines | `c->ass->Commit(shift ? _("split") : _("duplicate lines"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:814 | combine_lines | `c->ass->Commit(message, AssFile::COMMIT_DIAG_ADDREM &#124; AssFile::COMMIT_DIAG_FULL);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:893 | try_paste_lines | `auto pos = c->ass->iterator_to(*c->selectionController->GetActiveLine());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:894 | try_paste_lines | `c->ass->Events.splice(pos, parsed, parsed.begin(), parsed.end());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:895 | try_paste_lines | `c->ass->Commit(_("paste"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:955 | edit_line_paste_over::operator() | `auto pos = c->ass->iterator_to(*c->selectionController->GetActiveLine());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:958 | edit_line_paste_over::operator() | `if (pos == c->ass->Events.end()) return nullptr;` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1082 | edit_line_recombine::operator() | `boost::copy(c->ass->Events &#124; agi::address_of, inserter(lines, lines.begin()));` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1093 | edit_line_recombine::operator() | `c->ass->Commit(_("combining"), AssFile::COMMIT_DIAG_ADDREM &#124; AssFile::COMMIT_DIAG_FULL);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1126 | edit_line_split_by_karaoke::operator() | `c->ass->Events.insert(c->ass->iterator_to(*line), *new_line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1131 | edit_line_split_by_karaoke::operator() | `c->ass->Events.erase(c->ass->iterator_to(*line));` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1137 | edit_line_split_by_karaoke::operator() | `c->ass->Commit(_("splitting"), AssFile::COMMIT_DIAG_ADDREM &#124; AssFile::COMMIT_DIAG_FULL);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1151 | split_lines | `c->ass->Events.insert(++c->ass->iterator_to(*n1), *n2);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1164 | split_lines | `c->ass->Commit(_("split"), AssFile::COMMIT_DIAG_ADDREM &#124; AssFile::COMMIT_DIAG_FULL);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1314 | edit_line_reverse_move::operator() | `c->ass->Commit(_("reverse move path"), AssFile::COMMIT_DIAG_TEXT, -1, line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1329 | edit_bind_subtitles::Validate | `auto current = GetSubtitleBinding(*c->ass, *line);` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/edit.cpp:1349 | edit_unbind_subtitles::Validate | `return std::any_of(selection.begin(), selection.end(), [&](auto line) { return !GetSubtitleBinding(*c->ass, *line).empty(); });` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/edit.cpp:1367 | edit_revert::operator() | `c->ass->Commit(_("revert line"), AssFile::COMMIT_DIAG_TEXT, -1, line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1382 | edit_clear::operator() | `c->ass->Commit(_("clear line"), AssFile::COMMIT_DIAG_TEXT, -1, line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1403 | edit_clear_text::operator() | `c->ass->Commit(_("clear line"), AssFile::COMMIT_DIAG_TEXT, -1, line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1421 | edit_insert_original::operator() | `c->ass->Commit(_("insert original"), AssFile::COMMIT_DIAG_TEXT, -1, line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1431 | PasteSubtitleLines | `auto pos = c->ass->iterator_to(*c->selectionController->GetActiveLine());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/edit.cpp:1433 | PasteSubtitleLines | `c->ass->Events.insert(pos, *line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:82 | grid_line_next_create::operator() | `auto pos = c->ass->iterator_to(*cur);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:83 | grid_line_next_create::operator() | `c->ass->Events.insert(++pos, *newline);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:84 | grid_line_next_create::operator() | `c->ass->Commit(_("line insertion"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:110 | grid_sort_actor::operator() | `c->ass->Sort(AssFile::CompActor);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:111 | grid_sort_actor::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:132 | grid_sort_actor_selected::operator() | `c->ass->Sort(AssFile::CompActor, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:133 | grid_sort_actor_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:146 | grid_sort_effect::operator() | `c->ass->Sort(AssFile::CompEffect);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:147 | grid_sort_effect::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:160 | grid_sort_effect_selected::operator() | `c->ass->Sort(AssFile::CompEffect, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:161 | grid_sort_effect_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:174 | grid_sort_end::operator() | `c->ass->Sort(AssFile::CompEnd);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:175 | grid_sort_end::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:188 | grid_sort_end_selected::operator() | `c->ass->Sort(AssFile::CompEnd, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:189 | grid_sort_end_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:202 | grid_sort_layer::operator() | `c->ass->Sort(AssFile::CompLayer);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:203 | grid_sort_layer::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:216 | grid_sort_layer_selected::operator() | `c->ass->Sort(AssFile::CompLayer, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:217 | grid_sort_layer_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:230 | grid_sort_start::operator() | `c->ass->Sort();` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:231 | grid_sort_start::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:244 | grid_sort_start_selected::operator() | `c->ass->Sort(AssFile::CompStart, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:245 | grid_sort_start_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:258 | grid_sort_style::operator() | `c->ass->Sort(AssFile::CompStyle);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:259 | grid_sort_style::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:272 | grid_sort_style_selected::operator() | `c->ass->Sort(AssFile::CompStyle, c->selectionController->GetSelectedSet());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:273 | grid_sort_style_selected::operator() | `c->ass->Commit(_("sort"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:386 | grid_move_up::operator() | `if (move_one(c->ass->Events.begin(), c->ass->Events.end(), c->selectionController->GetSelectedSet(), false))` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:387 | grid_move_up::operator() | `c->ass->Commit(_("move lines"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:405 | grid_move_down::operator() | `if (move_one(c->ass->Events.rbegin(), c->ass->Events.rend(), c->selectionController->GetSelectedSet(), true))` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:406 | grid_move_down::operator() | `c->ass->Commit(_("move lines"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/grid.cpp:428 | grid_swap::operator() | `c->ass->Commit(_("swap lines"), AssFile::COMMIT_ORDER);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:124 | insert_subtitle_at_video | `auto pos = c->ass->iterator_to(*c->selectionController->GetActiveLine());` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:127 | insert_subtitle_at_video | `c->ass->Events.insert(pos, *def);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:128 | insert_subtitle_at_video | `c->ass->Commit(_("line insertion"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:149 | subtitle_insert_after::operator() | `for (auto it = c->ass->Events.begin(); it != c->ass->Events.end(); ++it) {` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:159 | subtitle_insert_after::operator() | `c->ass->Events.insert(it, *new_line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:164 | subtitle_insert_after::operator() | `c->ass->Commit(_("line insertion"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:198 | subtitle_insert_before::operator() | `for (auto it = c->ass->Events.begin(); it != c->ass->Events.end(); ++it) {` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:207 | subtitle_insert_before::operator() | `c->ass->Events.insert(it, *new_line);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:210 | subtitle_insert_before::operator() | `c->ass->Commit(_("line insertion"), AssFile::COMMIT_DIAG_ADDREM);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/subtitle.cpp:410 | subtitle_select_all::operator() | `boost::copy(c->ass->Events &#124; agi::address_of, inserter(sel, sel.end()));` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/subtitle.cpp:429 | subtitle_select_visible::operator() | `for (auto& diag : c->ass->Events) {` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/time.cpp:66 | validate_adjoinable::Validate | `if (sel_size == 1 &#124;&#124; sel_size == c->ass->Events.size()) return true;` | 样式/binding 查询、Validate 或 UI 选择 | ReadOnly | const 读/ID |
| src/command/time.cpp:82 | adjoin_lines | `for (auto& diag : c->ass->Events) {` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:102 | adjoin_lines | `c->ass->Commit(_("adjoin"), AssFile::COMMIT_DIAG_TIME);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:154 | time_frame_current::operator() | `c->ass->Commit(_("shift to frame"), AssFile::COMMIT_DIAG_TIME);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:194 | snap_subs_video | `c->ass->LinkAdjacentLine(line, true, old_start, threshold_ms);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:196 | snap_subs_video | `c->ass->LinkAdjacentLine(line, false, old_end, threshold_ms);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:199 | snap_subs_video | `c->ass->Commit(_("timing"), AssFile::COMMIT_DIAG_TIME);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/time.cpp:260 | time_snap_scene::operator() | `c->ass->Commit(_("snap to scene"), AssFile::COMMIT_DIAG_TIME);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/command/tool.cpp:104 | tool_resampleres::operator() | `ResampleResolution(c->ass.get(), settings);` | operator/PasteSubtitleLines 外层 scope 覆盖 helper | AuthorizedWrite | 受控行/结构/Commit |
| src/dialog_attachments.cpp:154 | DialogAttachments::UpdateList | `for (auto& attach : c->ass->Attachments) {` | 枚举/提取附件；提取只写外部文件 | ReadOnly | 只读附件 |
| src/dialog_attachments.cpp:171 | DialogAttachments::AttachFile | `c->ass->InsertAttachment(agi::fs::path(fn.wx_str()));` | AttachFile/OnDelete scope | AuthorizedWrite | 受控附件批次 |
| src/dialog_attachments.cpp:173 | DialogAttachments::AttachFile | `c->ass->Commit(commit_msg, AssFile::COMMIT_ATTACHMENT);` | AttachFile/OnDelete scope | AuthorizedWrite | 受控附件批次 |
| src/dialog_attachments.cpp:208 | DialogAttachments::OnExtract | `auto default_filename = c->ass->Attachments[i].GetFileName();` | 枚举/提取附件；提取只写外部文件 | ReadOnly | 只读附件 |
| src/dialog_attachments.cpp:224 | DialogAttachments::OnExtract | `auto& attach = c->ass->Attachments[i];` | 枚举/提取附件；提取只写外部文件 | ReadOnly | 只读附件 |
| src/dialog_attachments.cpp:251 | DialogAttachments::OnDelete | `c->ass->Attachments.erase(c->ass->Attachments.begin() + i - removed++);` | AttachFile/OnDelete scope | AuthorizedWrite | 受控附件批次 |
| src/dialog_attachments.cpp:253 | DialogAttachments::OnDelete | `c->ass->Commit(_("remove attachment"), AssFile::COMMIT_ATTACHMENT);` | AttachFile/OnDelete scope | AuthorizedWrite | 受控附件批次 |
| src/dialog_export.cpp:118 | DialogExport::DialogExport | `std::string const& selected = c->ass->Properties.export_filters;` | 读取导出偏好 | ReadOnly | 只读 metadata |
| src/dialog_export.cpp:149 | DialogExport::DialogExport | `if (!charset_list->SetStringSelection(to_wx(c->ass->Properties.export_encoding)))` | 读取导出偏好 | ReadOnly | 只读 metadata |
| src/dialog_export.cpp:177 | DialogExport::~DialogExport | `c->ass->Properties.export_filters.clear();` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_export.cpp:180 | DialogExport::~DialogExport | `if (!c->ass->Properties.export_filters.empty())` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_export.cpp:181 | DialogExport::~DialogExport | `c->ass->Properties.export_filters += "&#124;";` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_export.cpp:182 | DialogExport::~DialogExport | `c->ass->Properties.export_filters += from_wx(filter_list->GetString(i));` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_export.cpp:200 | DialogExport::OnProcess | `c->ass->Properties.export_encoding = from_wx(charset_list->GetStringSelection());` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_fonts_collector.cpp:227 | DialogFontsCollector::DialogFontsCollector | `, subs(c->ass.get())` | 保存 live 指针交后台，只读遍历仍有生命周期风险 | DeferredWrite（实际只读） | 主线程创建独立字体输入 |
| src/dialog_kara_timing_copy.cpp:390 | DialogKanjiTimer::DialogKanjiTimer | `, file_changed(c->ass->AddCommitListener([this]{edit.Invalidate();currentSourceLine=currentDestinationLine=0;display->SetInputData(nullptr,nullptr);}))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/dialog_properties.cpp:133 | DialogProperties::DialogProperties | `ResX = new wxTextCtrl(res_box,-1,"",wxDefaultPosition,wxDefaultSize,0,IntValidator(c->ass->GetScriptInfoAsInt("PlayResX")));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:134 | DialogProperties::DialogProperties | `ResY = new wxTextCtrl(res_box,-1,"",wxDefaultPosition,wxDefaultSize,0,IntValidator(c->ass->GetScriptInfoAsInt("PlayResY")));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:136 | DialogProperties::DialogProperties | `LayoutResX = new wxTextCtrl(res_box,-1,"",wxDefaultPosition,wxDefaultSize,0,IntValidator(c->ass->GetScriptInfoAsInt("LayoutResX")));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:137 | DialogProperties::DialogProperties | `LayoutResY = new wxTextCtrl(res_box,-1,"",wxDefaultPosition,wxDefaultSize,0,IntValidator(c->ass->GetScriptInfoAsInt("LayoutResY")));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:167 | DialogProperties::DialogProperties | `YCbCrMatrix = new wxComboBox(res_box, -1, to_wx(c->ass->GetScriptInfo("YCbCr Matrix")),` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:193 | DialogProperties::DialogProperties | `WrapStyle->SetSelection(c->ass->GetScriptInfoAsInt("WrapStyle"));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:199 | DialogProperties::DialogProperties | `ScaleBorder->SetValue(boost::iequals(c->ass->GetScriptInfo("ScaledBorderAndShadow"), "yes"));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:217 | DialogProperties::AddProperty | `wxTextCtrl *ctrl = new wxTextCtrl(parent, -1, to_wx(c->ass->GetScriptInfo(property)));` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:238 | DialogProperties::OnOK | `if (count) c->ass->Commit(_("property changes"), AssFile::COMMIT_SCRIPTINFO);` | OnOK scope 覆盖 SetInfoIfDifferent/Commit | AuthorizedWrite | Info patch |
| src/dialog_properties.cpp:244 | DialogProperties::SetInfoIfDifferent | `if (c->ass->GetScriptInfo(key) != value) {` | 读取 Script Info 预填/比较 | ReadOnly | const 读 |
| src/dialog_properties.cpp:245 | DialogProperties::SetInfoIfDifferent | `c->ass->SetScriptInfo(key, value);` | OnOK scope 覆盖 SetInfoIfDifferent/Commit | AuthorizedWrite | Info patch |
| src/dialog_rectangle.cpp:132 | EditDrawing | `agi::signal::Connection file_changed=c->ass->AddCommitListener([&]{edit.Invalidate();});` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/dialog_resample.cpp:117 | DialogResample::DialogResample | `, script_mat(agi::ycbcr::Header(std::string(c->ass->GetScriptInfo("YCbCr Matrix"))).to_effective())` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/dialog_resample.cpp:121 | DialogResample::DialogResample | `c->ass->GetResolution(script_w, script_h);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/dialog_selection.cpp:196 | DialogSelection::Process | `dialogue_field->GetSelection(), con->ass.get());` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/dialog_shift_times.cpp:397 | DialogShiftTimes::Process | `for (auto& line : context->ass->Events) {` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_shift_times.cpp:418 | DialogShiftTimes::Process | `context->ass->Commit(_("shifting"), AssFile::COMMIT_DIAG_TIME);` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_shift_times.cpp:423 | DialogShiftTimes::Process | `block["end"] = context->ass->Events.back().Row + 1;` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:264 | DialogSpellChecker::FindNext | `auto it = context->ass->iterator_to(*real_active_line);` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:271 | DialogSpellChecker::FindNext | `if (++it == context->ass->Events.end()) {` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:272 | DialogSpellChecker::FindNext | `it = context->ass->Events.begin();` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:325 | DialogSpellChecker::CheckLine | `auto current = std::find_if(context->ass->Events.begin(), context->ass->Events.end(),` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:327 | DialogSpellChecker::CheckLine | `if (current == context->ass->Events.end()) return false;` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:335 | DialogSpellChecker::CheckLine | `*commit_id = context->ass->Commit(_("spell check replace"), AssFile::COMMIT_DIAG_TEXT, *commit_id);` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_spellchecker.cpp:351 | DialogSpellChecker::Replace | `context->ass->Commit(_("spell check replace"), AssFile::COMMIT_DIAG_TEXT);` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_style_editor.cpp:90 | StyleRenamer::Walk | `for (auto& diag : c->ass->Events) {` | Apply scope + revision；Walk 更新引用 | AuthorizedWrite | 样式/依赖同批更新 |
| src/dialog_style_editor.cpp:440 | DialogStyleEditor::Apply | `for (auto& entry : c->ass->Styles) if (&entry == style) target = &entry;` | Apply scope + revision；Walk 更新引用 | AuthorizedWrite | 样式/依赖同批更新 |
| src/dialog_style_editor.cpp:449 | DialogStyleEditor::Apply | `std::vector<std::string> styles = store ? store->GetNames() : c->ass->GetStyles();` | 列举当前样式或独立 Store 名称 | ReadOnly | const 读 |
| src/dialog_style_editor.cpp:452 | DialogStyleEditor::Apply | `AssStyle *existing = store ? store->GetStyle(new_name) : c->ass->GetStyle(new_name);` | Apply scope + revision；Walk 更新引用 | AuthorizedWrite | 样式/依赖同批更新 |
| src/dialog_style_editor.cpp:490 | DialogStyleEditor::Apply | `{ c->ass->Styles.push_back(*pending); pending.release(); }` | Apply scope + revision；Walk 更新引用 | AuthorizedWrite | 样式/依赖同批更新 |
| src/dialog_style_editor.cpp:496 | DialogStyleEditor::Apply | `c->ass->Commit(_("style change"), AssFile::COMMIT_STYLES &#124; (did_rename ? AssFile::COMMIT_DIAG_FULL : 0));` | Apply scope + revision；Walk 更新引用 | AuthorizedWrite | 样式/依赖同批更新 |
| src/dialog_style_manager.cpp:263 | DialogStyleManager::DialogStyleManager | `, commit_connection(c->ass->AddCommitListener(&DialogStyleManager::LoadCurrentStyles, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/dialog_style_manager.cpp:429 | DialogStyleManager::OnChangeCatalog | `c->ass->Properties.style_storage = catalog;` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/dialog_style_manager.cpp:451 | DialogStyleManager::LoadCatalog | `std::string pickStyle = c->ass->Properties.style_storage;` | 读取样式库偏好 | ReadOnly | 只读 metadata |
| src/dialog_style_manager.cpp:545 | DialogStyleManager::OnCopyToCurrent | `if (AssStyle *style = c->ass->GetStyle(from_wx(styleName))) {` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:552 | DialogStyleManager::OnCopyToCurrent | `c->ass->Styles.push_back(*new AssStyle(*Store[selections[i]]));` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:557 | DialogStyleManager::OnCopyToCurrent | `c->ass->Commit(_("style copy"), AssFile::COMMIT_STYLES);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:586 | DialogStyleManager::PasteToCurrent | `[this](std::string const& str) { return c->ass->GetStyle(str); },` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:587 | DialogStyleManager::PasteToCurrent | `[this](AssStyle *s) { c->ass->Styles.push_back(*s); });` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:589 | DialogStyleManager::PasteToCurrent | `c->ass->Commit(_("style paste"), AssFile::COMMIT_STYLES);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:664 | DialogStyleManager::OnCurrentCopy | `[this](std::string const& str) { return c->ass->GetStyle(str); },` | 唯一名称查找，不写样式；编辑器 Apply 自行授权 | ReadOnly | const 样式查询 |
| src/dialog_style_manager.cpp:678 | DialogStyleManager::OnCurrentDelete | `c->ass->Commit(_("style delete"), AssFile::COMMIT_STYLES);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:729 | DialogStyleManager::OnCurrentImport | `if (AssStyle *existing = c->ass->GetStyle(styles[sel])) {` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:743 | DialogStyleManager::OnCurrentImport | `c->ass->Styles.push_back(*new AssStyle(*temp.GetStyle(styles[sel])));` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:748 | DialogStyleManager::OnCurrentImport | `c->ass->Commit(_("style import"), AssFile::COMMIT_STYLES);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:893 | DialogStyleManager::MoveStyles | `for (auto& style : c->ass->Styles) live.emplace(&style, &style);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:898 | DialogStyleManager::MoveStyles | `for (auto it = c->ass->Styles.begin(); it != c->ass->Styles.end(); ++it) {` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:901 | DialogStyleManager::MoveStyles | `auto new_style_at_pos = c->ass->Styles.iterator_to(*found->second);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_style_manager.cpp:907 | DialogStyleManager::MoveStyles | `c->ass->Commit(_("style move"), AssFile::COMMIT_STYLES);` | 当前样式写入口 scope；temp 来源独立 | AuthorizedWrite | 受控样式操作 |
| src/dialog_styling_assistant.cpp:59 | DialogStyling::DialogStyling | `, file_change_connection(context->ass->AddCommitListener([this]{edit->Invalidate();}))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/dialog_timing_processor.cpp:160 | DialogTimingProcessor::DialogTimingProcessor | `StyleList = new wxCheckListBox(LeftSizerBox, -1, wxDefaultPosition, wxSize(150,150), to_wx(c->ass->GetStyles()));` | 读取样式列表 | ReadOnly | const 读 |
| src/dialog_timing_processor.cpp:347 | DialogTimingProcessor::SortDialogues | `sorted.reserve(c->ass->Events.size());` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_timing_processor.cpp:348 | DialogTimingProcessor::SortDialogues | `boost::push_back(sorted, c->ass->Events &#124; agi::address_of &#124; filtered(valid_line));` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_timing_processor.cpp:451 | DialogTimingProcessor::Process | `c->ass->Commit(_("timing processor"), AssFile::COMMIT_DIAG_TIME);` | Process/OnApply/FindNext/Replace scope 覆盖 | AuthorizedWrite | ID 值操作；保留私有 helper |
| src/dialog_translation.cpp:68 | DialogTranslation::DialogTranslation | `, file_change_connection(c->ass->AddCommitListener(&DialogTranslation::OnExternalCommit, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/dialog_translation.cpp:71 | DialogTranslation::DialogTranslation | `, line_count(c->ass->Events.size())` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/dialog_video_properties.cpp:534 | UpdateVideoProperties | `agi::signal::Connection changed=c->ass->AddCommitListener([&]{edit.Invalidate();});` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/frame_main.cpp:114 | FrameMain::FrameMain | `BindConnection(context->ass->AddCommitListener(&FrameMain::UpdateTitle, this));` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/grid_column.cpp:115 | GridColumnLineNumber::Width | `int number_width = c->ass->Events.empty() ? helper("1") : helper(Value(&c->ass->Events.back()));` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:155 | GridColumnLayer::Value | `return d->Layer &#124;&#124; !GetSubtitleBinding(*c->ass, *d).empty() ? wxString(std::to_wstring(d->Layer)) : wxString();` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:159 | GridColumnLayer::Paint | `auto group = GetSubtitleBinding(*c->ass, *d);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:174 | GridColumnLayer::Width | `int max_layer = max_value(&AssDialogue::Layer, c->ass->Events);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:175 | GridColumnLayer::Width | `bool bound = std::any_of(c->ass->Events.begin(), c->ass->Events.end(), [&](auto const& line) {` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:176 | GridColumnLayer::Width | `return !GetSubtitleBinding(*c->ass, line).empty();` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:202 | GridColumnStartTime::Width | `int frame = c->videoController->FrameAtTime(max_value(&AssDialogue::Start, c->ass->Events), agi::vfr::START);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:220 | GridColumnEndTime::Width | `int frame = c->videoController->FrameAtTime(max_value(&AssDialogue::End, c->ass->Events), agi::vfr::END);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:248 | GridColumnStyle::Width | `return max_width(&AssDialogue::Style, c->ass->Events, helper);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:262 | GridColumnEffect::Width | `return max_width(&AssDialogue::Effect, c->ass->Events, helper);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:276 | GridColumnActor::Width | `return max_width(&AssDialogue::Actor, c->ass->Events, helper);` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/grid_column.cpp:292 | GridColumnMargin::Width | `for (AssDialogue const& line : c->ass->Events) {` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/main.cpp:438 | AegisubApp::UnhandledException | `if (!c &#124;&#124; !c->ass &#124;&#124; !c->subsController) continue;` | 检查 owner 后崩溃恢复 Save 会清理 live | ReadOnly → UnauthorizedWrite（间接） | 独立恢复快照 |
| src/project.cpp:70 | Project::UpdateRelativePaths | `context->ass->Properties.audio_file     = context->path->MakeRelative(audio_file, "?script"sv).generic_string();` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/project.cpp:71 | Project::UpdateRelativePaths | `context->ass->Properties.video_file     = context->path->MakeRelative(video_file, "?script"sv).generic_string();` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/project.cpp:72 | Project::UpdateRelativePaths | `context->ass->Properties.timecodes_file = context->path->MakeRelative(timecodes_file, "?script"sv).generic_string();` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/project.cpp:73 | Project::UpdateRelativePaths | `context->ass->Properties.keyframes_file = context->path->MakeRelative(keyframes_file, "?script"sv).generic_string();` | 更新关联路径/导出偏好/样式库；析构路径另见正文 | UnauthorizedWrite（工程元数据） | 显式 metadata 更新与生命周期 |
| src/project.cpp:152 | Project::DoLoadSubtitles | `if (!context->ass->Events.empty()) {` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:153 | Project::DoLoadSubtitles | `int row = mid<int>(0, properties.active_row, context->ass->Events.size() - 1);` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:154 | Project::DoLoadSubtitles | `active_line = &*std::next(context->ass->Events.begin(), row);` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:182 | Project::CloseSubtitles | `LoadUnloadFiles(context->ass->Properties);` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:183 | Project::CloseSubtitles | `auto line = &*context->ass->Events.begin();` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:370 | Project::DoLoadVideo | `video_provider = std::make_unique<AsyncVideoProvider>(path, context->ass->GetYCbCrMatrix(), context->videoController.get(), progress);` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:386 | Project::DoLoadVideo | `video_provider->LoadSubtitles(context->ass.get());` | 读行定位选择/视频元数据，或复制到 renderer | ReadOnly | 只读/ID 选择 |
| src/project.cpp:427 | Project::CloseVideo | `context->ass->Properties.ar_mode = 0;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/project.cpp:428 | Project::CloseVideo | `context->ass->Properties.ar_value = 0.0;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/project.cpp:429 | Project::CloseVideo | `context->ass->Properties.video_position = 0;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/search_replace_engine.cpp:198 | SearchReplaceEngine::FindReplace | `auto it = context->ass->iterator_to(*line);` | Find 只读；Replace 分支 scope 覆盖后续写 | ReadOnly / AuthorizedWrite | 读定位与 ID 写分离 |
| src/search_replace_engine.cpp:214 | SearchReplaceEngine::FindReplace | `context->ass->Commit(_("replace"), AssFile::COMMIT_DIAG_TEXT);` | 替换分支持 scope；循环/Commit | AuthorizedWrite | 值 patch / 受控 Commit |
| src/search_replace_engine.cpp:231 | SearchReplaceEngine::FindReplace | `it = circular_next(it, context->ass->Events);` | Find 只读；Replace 分支 scope 覆盖后续写 | ReadOnly / AuthorizedWrite | 读定位与 ID 写分离 |
| src/search_replace_engine.cpp:252 | SearchReplaceEngine::FindReplace | `} while (pos = 0, &*(it = circular_next(it, context->ass->Events)) != line);` | Find 只读；Replace 分支 scope 覆盖后续写 | ReadOnly / AuthorizedWrite | 读定位与 ID 写分离 |
| src/search_replace_engine.cpp:275 | SearchReplaceEngine::ReplaceAll | `for (auto& diag : context->ass->Events) {` | 替换分支持 scope；循环/Commit | AuthorizedWrite | 值 patch / 受控 Commit |
| src/search_replace_engine.cpp:300 | SearchReplaceEngine::ReplaceAll | `context->ass->Commit(_("replace"), AssFile::COMMIT_DIAG_TEXT);` | 替换分支持 scope；循环/Commit | AuthorizedWrite | 值 patch / 受控 Commit |
| src/selection_controller.cpp:30 | SelectionController::SelectionController | `SelectionController::SelectionController(agi::Context *c) : SelectionController(*c->ass, c->subtitleEditGate) { }` | 借用 owner；不改字幕 | ReadOnly（内部绑定） | 私有绑定 |
| src/subs_controller.cpp:72 | SubsController::UndoInfo::UndoInfo | `, attachments(c->ass->Attachments)` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:73 | SubsController::UndoInfo::UndoInfo | `, extradata(c->ass->Extradata)` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:75 | SubsController::UndoInfo::UndoInfo | `script_info.reserve(c->ass->Info.size());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:76 | SubsController::UndoInfo::UndoInfo | `for (auto const& info : c->ass->Info)` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:79 | SubsController::UndoInfo::UndoInfo | `styles.reserve(c->ass->Styles.size());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:80 | SubsController::UndoInfo::UndoInfo | `styles.assign(c->ass->Styles.begin(), c->ass->Styles.end());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:82 | SubsController::UndoInfo::UndoInfo | `events.reserve(c->ass->Events.size());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:83 | SubsController::UndoInfo::UndoInfo | `events.assign(c->ass->Events.begin(), c->ass->Events.end());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:94 | SubsController::UndoInfo::Apply | `old.Events.swap(c->ass->Events);` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:95 | SubsController::UndoInfo::Apply | `c->ass->Info.clear();` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:96 | SubsController::UndoInfo::Apply | `c->ass->Attachments.clear();` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:97 | SubsController::UndoInfo::Apply | `c->ass->Styles.clear();` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:98 | SubsController::UndoInfo::Apply | `c->ass->Extradata.clear();` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:106 | SubsController::UndoInfo::Apply | `c->ass->Info.push_back(*new AssInfo(info.first, info.second));` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:108 | SubsController::UndoInfo::Apply | `c->ass->Styles.push_back(*new AssStyle(style));` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:109 | SubsController::UndoInfo::Apply | `c->ass->Attachments = attachments;` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:112 | SubsController::UndoInfo::Apply | `c->ass->Events.push_back(*copy);` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:118 | SubsController::UndoInfo::Apply | `c->ass->Extradata = extradata;` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:120 | SubsController::UndoInfo::Apply | `c->ass->Commit("", AssFile::COMMIT_NEW);` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:150 | SubsController::SubsController | `, undo_connection(context->ass->AddUndoManager(&SubsController::OnCommit, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/subs_controller.cpp:175 | SubsController::Load | `context->ass->swap(temp);` | Load/Close 的 live 安装/默认数据/Commit | UnauthorizedWrite | 安装前授权；独立解析 |
| src/subs_controller.cpp:176 | SubsController::Load | `auto props = context->ass->Properties;` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:184 | SubsController::Load | `context->ass->Commit("", AssFile::COMMIT_NEW);` | Load/Close 的 live 安装/默认数据/Commit | UnauthorizedWrite | 安装前授权；独立解析 |
| src/subs_controller.cpp:216 | SubsController::Save | `context->ass->CleanExtradata();` | Save 清理 live extra 和行引用 | UnauthorizedWrite | 确认清理策略后授权或副本处理 |
| src/subs_controller.cpp:217 | SubsController::Save | `writer->WriteFile(context->ass.get(), filename, 0, encoding);` | const writer 读取 live；不是此行自身写模型 | ReadOnly（前置清理另列） | 只读快照/保存边界 |
| src/subs_controller.cpp:235 | SubsController::Close | `blank.swap(*context->ass);` | Load/Close 的 live 安装/默认数据/Commit | UnauthorizedWrite | 安装前授权；独立解析 |
| src/subs_controller.cpp:236 | SubsController::Close | `context->ass->LoadDefault(true, OPT_GET("Subtitle Format/ASS/Default Style Catalog")->GetString());` | Load/Close 的 live 安装/默认数据/Commit | UnauthorizedWrite | 安装前授权；独立解析 |
| src/subs_controller.cpp:237 | SubsController::Close | `context->ass->Commit("", AssFile::COMMIT_NEW);` | Load/Close 的 live 安装/默认数据/Commit | UnauthorizedWrite | 安装前授权；独立解析 |
| src/subs_controller.cpp:271 | SubsController::AutoSave | `auto subs_copy = new AssFile(*context->ass);` | 先复制当前模型；后续写独立对象 | ReadOnly → IndependentWrite | 只读来源，保留独立写 |
| src/subs_controller.cpp:298 | SubsController::CanSave | `return SubtitleFormat::GetWriter(filename)->CanSave(context->ass.get());` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:337 | SubsController::OnCommit | `if (context->ass->Styles.empty())` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:338 | SubsController::OnCommit | `context->ass->Styles.push_back(*new AssStyle);` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:339 | SubsController::OnCommit | `if (context->ass->Events.empty()) {` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:340 | SubsController::OnCommit | `context->ass->Events.push_back(*new AssDialogue);` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:341 | SubsController::OnCommit | `context->ass->Events.back().Row = 0;` | Undo/Redo 或 OnCommit 已有 scope 覆盖 | AuthorizedWrite | 私有历史能力/受控写 |
| src/subs_controller.cpp:374 | SubsController::Undo | `if (undo_stack.size() <= 1 &#124;&#124; history_action &#124;&#124; context->ass->IsNotifying()) return;` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_controller.cpp:389 | SubsController::Redo | `if (redo_stack.empty() &#124;&#124; history_action &#124;&#124; context->ass->IsNotifying()) return;` | 快照/属性/格式能力/历史重入检查 | ReadOnly | 只读访问 |
| src/subs_edit_box.cpp:256 | SubsEditBox::SubsEditBox | `file_changed_slot = c->ass->AddCommitListener(&SubsEditBox::OnCommit, this);` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/subs_edit_box.cpp:348 | SubsEditBox::OnCommit | `style_box->Append(to_wx(c->ass->GetStyles()));` | 样式缓存和枚举均只读 | ReadOnly | const 样式/行读 |
| src/subs_edit_box.cpp:350 | SubsEditBox::OnCommit | `active_style = line ? c->ass->GetStyle(line->Style) : nullptr;` | 样式缓存和枚举均只读 | ReadOnly | const 样式/行读 |
| src/subs_edit_box.cpp:387 | SubsEditBox::UpdateFields | `active_style = line ? c->ass->GetStyle(line->Style) : nullptr;` | 样式缓存和枚举均只读 | ReadOnly | const 样式/行读 |
| src/subs_edit_box.cpp:404 | SubsEditBox::PopulateList | `for (auto const& line : c->ass->Events) {` | 样式缓存和枚举均只读 | ReadOnly | const 样式/行读 |
| src/subs_edit_box.cpp:476 | SubsEditBox::Commit | `commit_id = c->ass->Commit(desc, type, (amend && desc == last_commit_type) ? commit_id : -1, line);` | SetSelectedRows/CommitTimes scope 覆盖 | AuthorizedWrite | 受控行 patch/Commit |
| src/subs_edit_box.cpp:542 | SubsEditBox::CommitTimes | `linked_neighbor = c->ass->LinkAdjacentLine(d, field == TIME_START, old_boundary, threshold_ms);` | SetSelectedRows/CommitTimes scope 覆盖 | AuthorizedWrite | 受控行 patch/Commit |
| src/subs_edit_box.cpp:557 | SubsEditBox::CommitTimes | `commit_id = c->ass->Commit(_("modify times"), AssFile::COMMIT_DIAG_TIME, commit_id, sel.size() == 1 && !linked_neighbor ? *sel.begin() : nullptr);` | SetSelectedRows/CommitTimes scope 覆盖 | AuthorizedWrite | 受控行 patch/Commit |
| src/subs_edit_box.cpp:650 | SubsEditBox::OnStyleChange | `active_style = c->ass->GetStyle(line->Style);` | 样式缓存和枚举均只读 | ReadOnly | const 样式/行读 |
| src/subs_edit_ctrl.cpp:321 | SubsTextEditCtrl::ShowCompletion | `auto styles = context ? context->ass->GetStyles() : std::vector<std::string>{};` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/subtitle_binding.cpp:67 | BindSelectedSubtitles | `auto& file = *c->ass;` | Bind/Unbind scope 下获取 file alias | AuthorizedWrite | 受控 extra/引用批次 |
| src/subtitle_binding.cpp:102 | UnbindSelectedSubtitles | `auto& file = *c->ass;` | Bind/Unbind scope 下获取 file alias | AuthorizedWrite | 受控 extra/引用批次 |
| src/video_box.cpp:102 | VideoBox::VideoBox | `context->ass->AddCommitListener(&VideoBox::UpdateTimeBoxes, this),` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/video_controller.cpp:53 | VideoController::VideoController | `context->ass->AddCommitListener(&VideoController::OnSubtitlesCommit, this),` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/video_controller.cpp:73 | VideoController::OnSubtitlesCommit | `auto new_matrix = context->ass->GetYCbCrMatrix();` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/video_controller.cpp:81 | VideoController::OnSubtitlesCommit | `provider->LoadSubtitles(context->ass.get());` | 同步读取；调用链见正文对应模块 | ReadOnly | 只读视图/订阅 |
| src/video_controller.cpp:94 | VideoController::RequestFrame | `context->ass->Properties.video_position = frame_n;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_controller.cpp:205 | VideoController::SetAspectRatio | `context->ass->Properties.ar_mode = (int)ar_type;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_controller.cpp:206 | VideoController::SetAspectRatio | `context->ass->Properties.ar_value = ar_value;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_controller.cpp:213 | VideoController::SetAspectRatio | `context->ass->Properties.ar_mode = (int)ar_type;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_controller.cpp:214 | VideoController::SetAspectRatio | `context->ass->Properties.ar_value = ar_value;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_display.cpp:377 | VideoDisplay::PositionVideo | `con->ass->Properties.video_zoom = windowZoomValue;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_display.cpp:641 | VideoDisplay::SetWindowZoom | `con->ass->Properties.video_zoom = windowZoomValue;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/video_display.cpp:694 | VideoDisplay::SetWindowZoomFromBox | `con->ass->Properties.video_zoom = windowZoomValue;` | 记录滚动/播放/缩放/AR | DeferredWrite（UI 状态；非字幕写） | 专用 UI state；不加字幕 lease |
| src/visual_tool.cpp:59 | VisualToolBase::VisualToolBase | `, file_changed_connection(c->ass->AddCommitListener(&VisualToolBase::OnCommit, this))` | 订阅；不写字幕 | ReadOnly | 迁移订阅/限制 Undo 注册 |
| src/visual_tool.cpp:80 | VisualToolBase::SetResolutions | `c->ass->GetResolution(script_w, script_h);` | 查询当前分辨率或样式定义 | ReadOnly | const 查询 |
| src/visual_tool.cpp:81 | VisualToolBase::SetResolutions | `c->ass->GetEffectiveLayoutResolution(c, layout_w, layout_h);` | 查询当前分辨率或样式定义 | ReadOnly | const 查询 |
| src/visual_tool.cpp:282 | VisualToolBase::SelectLine | `for (auto& row : c->ass->Events) if (row.Id == id) { c->selectionController->SetActiveLine(&row); return; }` | 当前行指针仅用于选择；真正插入在 Interaction | ReadOnly（UI 选择定位） | ID 选择消除 mutable bridge |
| src/visual_tool.cpp:289 | VisualToolBase::SelectFeature | `for (auto& row : c->ass->Events) if (row.Id == id) {` | 当前行指针仅用于选择；真正插入在 Interaction | ReadOnly（UI 选择定位） | ID 选择消除 mutable bridge |
| src/visual_tool.cpp:297 | VisualToolBase::DeselectFeature | `for (auto& row : c->ass->Events) if (row.Id == id) selected.erase(&row);` | 当前行指针仅用于选择；真正插入在 Interaction | ReadOnly（UI 选择定位） | ID 选择消除 mutable bridge |
| src/visual_tool.cpp:312 | VisualToolBase::InsertDrawing | `for (auto& row : c->ass->Events) if (row.Id == id) {` | 当前行指针仅用于选择；真正插入在 Interaction | ReadOnly（UI 选择定位） | ID 选择消除 mutable bridge |
| src/visual_tool.cpp:535 | VisualToolBase::GetLinePosition | `if (AssStyle const* style = c->ass->GetStyle(diag->Style)) {` | 查询当前分辨率或样式定义 | ReadOnly | const 查询 |
| src/visual_tool.cpp:600 | VisualToolBase::GetLineRotation | `if (AssStyle const* style = c->ass->GetStyle(diag->Style))` | 查询当前分辨率或样式定义 | ReadOnly | const 查询 |
| src/visual_tool.cpp:629 | VisualToolBase::GetLineScale | `if (AssStyle const* style = c->ass->GetStyle(diag->Style)) {` | 查询当前分辨率或样式定义 | ReadOnly | const 查询 |

核对总计：41 个生产文件，303 条源代码访问行（不是调用次数、写入数或风险数）。Context 自身的 owner 声明/初始化/销毁不含 `->ass`，另为 `context.h` 的 ass 声明、`context.cpp:37–38` 初始化 owner/access、`context.cpp:56–58` Close access/gate；均纳入本次所有权调查。

`auto4_lua.cpp:340` 的 PUSH_FIELD 实际用于 automation_scripts、export_filters、export_encoding、style_storage、video_zoom、ar_value、scroll_position、active_row、ar_mode、video_position；另外四个媒体路径为独立显式读取行。宏展开 10 个字段不能算成 10 个独立函数。

本文是当前源码与已注册调用链的静态调查，没有执行任意用户 Lua 脚本或动态插件；外部脚本实际是否调用这些危险 API 属 Unknown，但可到达的模型能力和副作用已经确认。没有把 Unknown 填成安全，也没有用搜索数量替代上述调用链分析。

## 附录 B. 测试对 Context::ass 的访问

以下按测试/fixture 分组，列出所有访问行。它们包括独立数据构造、授权正例、故意裸写以模拟遗留接口/删行/过期、保存重开及真实 UI 宿主，不将测试破坏入口计为生产已授权。编码时迁移 fixture 的工程安装方式，并保留受信内部破坏探针验证防御；不能新增公共 mutable 测试后门。

| 文件 | 测试/fixture | 所有 Context::ass 访问行 | 分类与迁移 |
| --- | --- | --- | --- |
| tests/native_preview_regression.cpp | fixture/辅助函数 | 158, 159, 162, 206 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | fixture/辅助函数 | 122, 123 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.real_editor_text_event_is_gated_and_preserves_undo_granularity | 137, 139, 140, 142, 145, 148, 149 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.real_metadata_and_millisecond_time_events_share_multiline_write_lifetime | 154, 155, 156, 172, 175 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.grid_number_cell_direct_event_is_gated | 179, 187, 189, 190 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.paste_insert_delete_sort_and_history_restore_ids_order_and_selection | 194, 196, 198, 201, 202, 203, 206, 207, 208, 209, 210 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.binding_and_extradata_survive_undo_redo_and_blocked_public_entry | 215, 216, 217, 218, 220, 221, 222 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.nested_command_reuses_lease_and_commit_observers_cannot_edit_or_undo | 230, 233 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.undo_redo_reject_before_history_move_and_selection_notifications_cannot_reenter_history | 240, 242, 244, 249 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.saved_modified_flag_tracks_ordinary_undo_redo_without_changing_save_policy | 256, 259 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.single_replacement_uses_real_engine_and_comparison_blocks_replace_all | 266, 269, 272, 273 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.canonical_unicode_find_is_readonly_and_returns_original_byte_offsets | 282, 284, 286, 288, 289, 292 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.real_style_editor_apply_is_gated_and_new_styles_keep_undo_redo | 297, 299, 301, 302, 303, 304, 305, 306 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.style_editor_rejects_stale_live_style_after_another_edit | 310, 313 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.script_properties_event_rejects_comparison_and_preserves_undo | 316, 323, 324, 325 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.attachment_delete_event_is_gated_and_undo_restores_content | 329, 330, 341, 342, 343 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.real_style_import_and_delete_preserve_unrelated_data_and_history | 364, 365, 366, 388, 389, 390, 391, 393, 394, 396, 397, 398, 399, 400, 401 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.all_migrated_command_operators_reject_comparison_before_any_model_or_history_change | 406, 484, 485, 489, 505, 507, 515 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.dialogue_manual_drag_cancel_never_writes_or_adds_history | 536 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.dialogue_manual_commit_and_history_preserve_exact_milliseconds_and_identity | 545, 547, 548, 549, 550, 551 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.continuous_autocommit_drag_keeps_marker_borrow_and_coalesces_undo | 563, 564, 566 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.selection_change_invalidates_markers_and_releases_pending_task | 571, 577 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.multiple_selected_rows_share_pending_lifetime_and_undo | 583, 584, 588, 589, 590 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.comparison_rejects_dialogue_and_karaoke_cache_changes | 603 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.karaoke_lead_is_staged_cancelled_then_committed_with_undo | 606, 608, 609, 613, 614, 615, 616, 617 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.karaoke_drag_and_controller_switch_cancel_pending_cache | 620, 624, 626 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.real_wx_audio_drag_release_and_destroyed_controller_borrow | 633, 636 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.real_wx_display_destruction_discards_uncommitted_drag | 648 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.real_wx_drag_exception_releases_task_and_capture | 658 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.stale_revision_missing_target_and_document_change_never_write_back | 663, 664, 666 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.outer_time_command_scope_is_reused_without_spurious_stale_rejection | 675, 677 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.real_karaoke_split_buttons_cancel_apply_and_rebuild_after_history | 695, 697, 699, 702, 703, 704, 705, 706, 707, 710 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.audio_source_close_invalidates_active_drag_and_releases_registration | 719 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.linked_neighbor_is_authorized_and_restored_by_undo | 723, 726, 727, 728, 729, 730, 731 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.real_wx_capture_lost_cancels_pending_drag | 741 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.karaoke_continuous_auto_drag_coalesces_text_undo_without_rounding_row_times | 754, 761, 762, 763, 764, 765, 767 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.inactive_neighbor_cache_survives_undo_node_replacement | 771, 779 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.no_op_navigation_and_boundary_commands_do_not_stale_audio_cache | 787, 788, 797 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.stale_pending_audio_task_stays_rejected_until_explicit_rebuild | 805, 808 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.karaoke_one_millisecond_lead_is_not_lost_to_tag_rounding | 815, 816, 817 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | audio_edit.cancelling_an_untimed_row_cannot_be_committed_later | 822, 823, 827, 828, 843, 845, 871 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.position_drag_previews_without_model_write_then_commits_once_and_undoes | 891, 901 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.all_standard_tools_reject_comparison_writes | 930 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.drawing_finish_inserts_before_source_with_style_and_preserves_identity | 942, 944, 946, 947, 948, 949, 950 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.vector_clip_drag_and_cancel_rebuild_path_without_losing_inverse | 953 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.selection_change_and_delete_cancel_without_writing_other_row | 973, 981 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.multirow_position_changes_preserve_metadata_extras_and_binding | 1012, 1013, 1014, 1015, 1016, 1017, 1018, 1019, 1020, 1022, 1023, 1024, 1025, 1026, 1027 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.selecting_another_visible_line_with_subtitle_sync_keeps_feature_alive | 1031, 1035 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.rectangle_escape_polygon_and_existing_style_are_safe | 1055, 1062, 1064 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.commit_observer_exception_ends_task_and_preserves_normal_undo | 1069 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.rejected_structural_insertion_does_not_add_style_or_row | 1091, 1092, 1093, 1095 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.outside_video_rectangle_click_does_not_leave_a_write_task | 1101 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.cross_double_click_preserves_move_origin_and_unrelated_tags | 1104 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.replacing_document_content_invalidates_old_geometry_and_target_ids | 1110, 1114, 1115, 1116, 1118 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.feature_hit_order_follows_document_order_after_sort | 1123, 1124, 1125, 1128 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.missing_target_without_commit_cannot_partially_write_other_rows | 1133, 1136 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.invalid_preview_batch_changes_neither_renderer_nor_live_model | 1154 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.ten_thousand_rows_keep_mouse_motion_local_to_edited_targets | 1162, 1163, 1170, 1172 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.ass_save_reopen_contains_only_confirmed_visual_edits_and_drawing_style | 1191, 1198, 1204 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.unnotified_metadata_and_one_millisecond_changes_are_not_overwritten | 1217, 1219, 1220 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.drawing_dialog_rejects_changed_target_and_comparison_authorization | 1247, 1250 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.dialog_snapshot_closes_with_parent_and_rejects_duplicate_batch_before_writing | 1259 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.styling_dialog_commits_owned_style_and_rejects_stale_definitions | 1264, 1269, 1270, 1271, 1272, 1273 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.styling_dialog_comparison_denial_and_draft_cancel_do_not_write | 1276 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.translation_dialog_preserves_tags_ids_and_per_line_undo | 1282, 1283, 1286, 1288, 1289, 1290 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.translation_dialog_rejects_stale_row_and_releases_draft_on_close | 1293, 1296, 1297 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.kanji_dialog_validates_all_targets_and_commits_once_or_discards | 1304, 1305, 1306, 1307, 1309, 1321 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.video_properties_prompt_is_detached_and_preserves_resample_undo | 1330, 1331, 1333, 1336, 1337 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | visual_edit.video_properties_denies_comparison_without_changing_script_metadata | 1340, 1342 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.dialog_batch_rejects_reordered_missing_or_invalid_rows_before_any_write | 1346, 1348, 1350, 1351, 1353, 1354 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.translation_dialog_repeated_preview_does_not_reinterpret_inserted_tags_as_blocks | 1357, 1359, 1360 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.dialog_noncontiguous_batch_preserves_unselected_fields_and_releases_on_notification_exception | 1363, 1364, 1365, 1367, 1368 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.translation_dialog_persists_only_confirmed_text_and_keeps_metadata | 1373, 1374, 1376 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.dialog_dependency_changes_and_explicit_hide_release_pending_work | 1382, 1384 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.styling_dialog_notification_exception_releases_interaction_without_partial_state | 1390, 1391 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.video_layout_writeback_rejects_bad_structure_and_keeps_live_nodes_and_other_state | 1395, 1396, 1398, 1400, 1402 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |
| tests/tests/ordinary_edit.cpp | ordinary_edit.video_layout_access_requires_a_current_interaction | 1405, 1407 | 测试：ReadOnly / AuthorizedWrite / 故意 UnauthorizedWrite；按断言目的保留并改用受信 fixture |

测试源码共 302 条访问行；每个行号均保留，不把它们当作生产风险计数。

## 附录 C. AssFile 方法的完整已解析调用点及数量

统计范围为 src 的 C++ 生产源码（含 header template），排除定义/声明、注释、测试及其他类型的同名方法（例如 wxFont::GetStyle、Store.GetStyle、Interaction::Commit、控件 Sort）。按 receiver 类型和调用链确认，列表同时给出直接点数及去重调用函数数；同一 helper 可有多个上层 caller，因此这里不是动态调用图边数。独立/活动双用途 helper 不强拆成两次调用。

| 接口 | 直接调用点数 | 去重调用函数数 | 定义位置 | 当前工程/独立文件调用及处理 |
| --- | ---: | ---: | --- | --- |
| iterator_to | 13 | 12 | ass_file.cpp:96 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| LoadDefault | 7 | 7 | ass_file.cpp:43 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| InsertAttachment | 1 | 1 | ass_file.cpp:102 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| GetStyle | 22 | 19 | ass_file.cpp:185 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| SetScriptInfo | 18 | 6 | ass_file.cpp:125 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| AddExtradata | 2 | 2 | ass_file.cpp:285 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| CleanExtradata | 1 | 1 | ass_file.cpp:330 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| LinkAdjacentLine | 4 | 3 | ass_file.cpp:221 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| Sort | 18 | 18 | ass_file.cpp:259 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| Commit | 65 | 64 | ass_file.cpp:193 | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| AddCommitListener | 15 | 14 | ass_file.h signal adders | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |
| AddUndoManager | 2 | 2 | ass_file.h signal adders | 见下列逐点归属及正文 4.1；独立保留，live 操作受控 |

### C.1 iterator_to 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/command/edit.cpp:893 | try_paste_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:955 | edit_line_paste_over::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1126 | edit_line_split_by_karaoke::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1131 | edit_line_split_by_karaoke::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1151 | split_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1431 | PasteSubtitleLines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:82 | grid_line_next_create::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/subtitle.cpp:124 | insert_subtitle_at_video [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_spellchecker.cpp:264 | DialogSpellChecker::FindNext [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/search_replace_engine.cpp:198 | SearchReplaceEngine::FindReplace [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/selection_controller.cpp:121 | SelectionController::PrevLine [活动工程；仅 UI 导航（不写字幕）] |
| src/selection_controller.cpp:130 | SelectionController::NextLine [活动工程；仅 UI 导航（不写字幕）] |
| src/subtitle_project_access.cpp:145 | SubtitleProjectAccess::Interaction::InsertBefore [活动工程；受控内部] |

### C.2 LoadDefault 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/mkv_wrap.cpp:294 | MatroskaWrapper::GetSubtitles [独立读取/导出/预览] |
| src/subs_controller.cpp:236 | SubsController::Close [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |
| src/subs_preview.cpp:59 | SubtitlesPreview::SubtitlesPreview [独立读取/导出/预览] |
| src/subtitle_format_microdvd.cpp:83 | MicroDVDSubtitleFormat::ReadFile [独立读取/导出/预览] |
| src/subtitle_format_srt.cpp:294 | SRTSubtitleFormat::ReadFile [独立读取/导出/预览] |
| src/subtitle_format_ttxt.cpp:62 | TTXTSubtitleFormat::ReadFile [独立读取/导出/预览] |
| src/subtitle_format_txt.cpp:74 | TXTSubtitleFormat::ReadFile [独立读取/导出/预览] |

### C.3 InsertAttachment 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/dialog_attachments.cpp:171 | DialogAttachments::AttachFile [活动工程；C1-A/B 已授权链，读取分支见正文] |

### C.4 GetStyle 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/ass_style_storage.cpp:117 | AssStyleStorage::ReplaceIntoFile [独立/默认加载；如外部传 live 则是潜在可变入口] |
| src/command/edit.cpp:336 | toggle_override_tag [活动工程；只读样式] |
| src/command/edit.cpp:362 | show_color_picker [活动工程；只读样式] |
| src/command/edit.cpp:531 | edit_font::operator() [活动工程；只读样式] |
| src/dialog_style_editor.cpp:452 | DialogStyleEditor::Apply [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:545 | DialogStyleManager::OnCopyToCurrent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:586 | DialogStyleManager::PasteToCurrent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:664 | DialogStyleManager::OnCurrentCopy [活动工程；只读唯一名查询] |
| src/dialog_style_manager.cpp:729 | DialogStyleManager::OnCurrentImport [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:736 | DialogStyleManager::OnCurrentImport [独立读取/导出/预览] |
| src/dialog_style_manager.cpp:743 | DialogStyleManager::OnCurrentImport [独立读取/导出/预览] |
| src/subs_edit_box.cpp:350 | SubsEditBox::OnCommit [活动工程；只读样式] |
| src/subs_edit_box.cpp:387 | SubsEditBox::UpdateFields [活动工程；只读样式] |
| src/subs_edit_box.cpp:650 | SubsEditBox::OnStyleChange [活动工程；只读样式] |
| src/subtitle_format_ebu3264.cpp:381 | convert_subtitles [独立读取/导出/预览] |
| src/subtitle_format_transtation.cpp:87 | TranStationSubtitleFormat::ConvertLine [独立读取/导出/预览] |
| src/subtitle_project_access.cpp:137 | SubtitleProjectAccess::Interaction::InsertBefore [活动工程；受控内部] |
| src/subtitle_project_access.cpp:139 | SubtitleProjectAccess::Interaction::InsertBefore [活动工程；受控内部] |
| src/subtitle_project_access.h:83 | SetStyleField [活动工程；受控内部] |
| src/visual_tool.cpp:535 | VisualToolBase::GetLinePosition [活动工程；只读样式] |
| src/visual_tool.cpp:600 | VisualToolBase::GetLineRotation [活动工程；只读样式] |
| src/visual_tool.cpp:629 | VisualToolBase::GetLineScale [活动工程；只读样式] |

### C.5 SetScriptInfo 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/dialog_properties.cpp:245 | DialogProperties::SetInfoIfDifferent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_video_properties.cpp:232 | update_ycbcr_matrix [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:291 | update_ycbcr_matrix [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:309 | update_play_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:310 | update_play_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:456 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:457 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:460 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:461 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:520 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:521 | update_layout_res [独立 calculated（包括重采样监听）] |
| src/resolution_resampler.cpp:274 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/resolution_resampler.cpp:275 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/resolution_resampler.cpp:277 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/resolution_resampler.cpp:280 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/resolution_resampler.cpp:281 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/subs_preview.cpp:146 | SubtitlesPreview::OnSize [独立读取/导出/预览] |
| src/subs_preview.cpp:147 | SubtitlesPreview::OnSize [独立读取/导出/预览] |

### C.6 AddExtradata 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/auto4_lua_assfile.cpp:324 | LuaAssFile::LuaToAssEntry [双用途：LuaCommand 活动工程（未授权）/LuaExport 独立副本] |
| src/subtitle_binding.cpp:87 | BindSelectedSubtitles [活动工程；C1-A/B 已授权链，读取分支见正文] |

### C.7 CleanExtradata 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/subs_controller.cpp:216 | SubsController::Save [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |

### C.8 LinkAdjacentLine 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/command/time.cpp:194 | snap_subs_video [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/time.cpp:196 | snap_subs_video [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subs_edit_box.cpp:542 | SubsEditBox::CommitTimes [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subtitle_project_access.cpp:161 | SubtitleProjectAccess::Interaction::LinkAdjacent [活动工程；受控内部] |

### C.9 Sort 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/command/grid.cpp:110 | grid_sort_actor::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:132 | grid_sort_actor_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:146 | grid_sort_effect::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:160 | grid_sort_effect_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:174 | grid_sort_end::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:188 | grid_sort_end_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:202 | grid_sort_layer::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:216 | grid_sort_layer_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:230 | grid_sort_start::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:244 | grid_sort_start_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:258 | grid_sort_style::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:272 | grid_sort_style_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subtitle_format_ebu3264.cpp:347 | convert_subtitles [独立读取/导出/预览] |
| src/subtitle_format_encore.cpp:59 | EncoreSubtitleFormat::WriteFile [独立读取/导出/预览] |
| src/subtitle_format_microdvd.cpp:132 | MicroDVDSubtitleFormat::WriteFile [独立读取/导出/预览] |
| src/subtitle_format_srt.cpp:418 | SRTSubtitleFormat::WriteFile [独立读取/导出/预览] |
| src/subtitle_format_transtation.cpp:56 | TranStationSubtitleFormat::WriteFile [独立读取/导出/预览] |
| src/subtitle_format_ttxt.cpp:253 | TTXTSubtitleFormat::ConvertToTTXT [独立读取/导出/预览] |

### C.10 Commit 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/auto4_lua_assfile.cpp:736 | LuaAssFile::ProcessingComplete [双用途：LuaCommand 活动工程（未授权）/LuaExport 独立副本] |
| src/auto4_lua_assfile.cpp:743 | LuaAssFile::ProcessingComplete [双用途：LuaCommand 活动工程（未授权）/LuaExport 独立副本] |
| src/base_grid.cpp:490 | BaseGrid::OnMouseEvent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:150 | paste_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:329 | update_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:392 | show_color_picker [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:633 | delete_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:755 | duplicate_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:814 | combine_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:895 | try_paste_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1093 | edit_line_recombine::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1137 | edit_line_split_by_karaoke::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1164 | split_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1314 | edit_line_reverse_move::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1367 | edit_revert::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1382 | edit_clear::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1403 | edit_clear_text::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/edit.cpp:1421 | edit_insert_original::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:84 | grid_line_next_create::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:111 | grid_sort_actor::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:133 | grid_sort_actor_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:147 | grid_sort_effect::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:161 | grid_sort_effect_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:175 | grid_sort_end::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:189 | grid_sort_end_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:203 | grid_sort_layer::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:217 | grid_sort_layer_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:231 | grid_sort_start::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:245 | grid_sort_start_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:259 | grid_sort_style::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:273 | grid_sort_style_selected::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:387 | grid_move_up::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:406 | grid_move_down::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/grid.cpp:428 | grid_swap::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/subtitle.cpp:128 | insert_subtitle_at_video [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/subtitle.cpp:164 | subtitle_insert_after::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/subtitle.cpp:210 | subtitle_insert_before::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/time.cpp:102 | adjoin_lines [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/time.cpp:154 | time_frame_current::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/time.cpp:199 | snap_subs_video [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/command/time.cpp:260 | time_snap_scene::operator() [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_attachments.cpp:173 | DialogAttachments::AttachFile [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_attachments.cpp:253 | DialogAttachments::OnDelete [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_properties.cpp:238 | DialogProperties::OnOK [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_shift_times.cpp:418 | DialogShiftTimes::Process [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_spellchecker.cpp:335 | DialogSpellChecker::CheckLine [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_spellchecker.cpp:351 | DialogSpellChecker::Replace [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_editor.cpp:496 | DialogStyleEditor::Apply [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:557 | DialogStyleManager::OnCopyToCurrent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:589 | DialogStyleManager::PasteToCurrent [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:678 | DialogStyleManager::OnCurrentDelete [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:748 | DialogStyleManager::OnCurrentImport [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:907 | DialogStyleManager::MoveStyles [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_timing_processor.cpp:451 | DialogTimingProcessor::Process [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/resolution_resampler.cpp:284 | ResampleResolution [双用途：普通命令活动工程（已授权）/B3 calculated 独立] |
| src/search_replace_engine.cpp:214 | SearchReplaceEngine::FindReplace [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/search_replace_engine.cpp:300 | SearchReplaceEngine::ReplaceAll [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subs_controller.cpp:120 | SubsController::UndoInfo::Apply [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |
| src/subs_controller.cpp:184 | SubsController::Load [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |
| src/subs_controller.cpp:237 | SubsController::Close [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |
| src/subs_edit_box.cpp:476 | SubsEditBox::Commit [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subs_edit_box.cpp:557 | SubsEditBox::CommitTimes [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subtitle_binding.cpp:92 | BindSelectedSubtitles [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subtitle_binding.cpp:119 | UnbindSelectedSubtitles [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subtitle_project_access.cpp:176 | SubtitleProjectAccess::Interaction::Commit [活动工程；受控内部] |

### C.11 AddCommitListener 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/audio_karaoke.cpp:61 | AudioKaraoke::AudioKaraoke [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/audio_timing_dialogue.cpp:428 | AudioTimingControllerDialogue::AudioTimingControllerDialogue [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/base_grid.cpp:94 | BaseGrid::BaseGrid [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_kara_timing_copy.cpp:390 | DialogKanjiTimer::DialogKanjiTimer [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_rectangle.cpp:132 | EditDrawing [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_style_manager.cpp:263 | DialogStyleManager::DialogStyleManager [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_styling_assistant.cpp:59 | DialogStyling::DialogStyling [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_translation.cpp:68 | DialogTranslation::DialogTranslation [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/dialog_video_properties.cpp:534 | UpdateVideoProperties [独立 calculated（包括重采样监听）] |
| src/dialog_video_properties.cpp:550 | UpdateVideoProperties [独立 calculated（包括重采样监听）] |
| src/frame_main.cpp:114 | FrameMain::FrameMain [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/subs_edit_box.cpp:256 | SubsEditBox::SubsEditBox [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/video_box.cpp:102 | VideoBox::VideoBox [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/video_controller.cpp:53 | VideoController::VideoController [活动工程；C1-A/B 已授权链，读取分支见正文] |
| src/visual_tool.cpp:59 | VisualToolBase::VisualToolBase [活动工程；只读样式] |

### C.12 AddUndoManager 调用者

| 位置 | 类/函数及对象归属 |
| --- | --- |
| src/dialog_video_properties.cpp:549 | UpdateVideoProperties [独立 calculated（包括重采样监听）] |
| src/subs_controller.cpp:150 | SubsController::SubsController [活动工程；Load/Close/Save 未授权，Undo/OnCommit 已授权，见正文] |

| 其余公开可变 API | 生产外部调用/实例数 | 已确认调用者 | 处理 |
| --- | ---: | --- | --- |
| AssFile::swap | 2 | SubsController::Load:175、Close:235 | 先前置授权再安装；独立 swap 保留 |
| AssFile::operator= | 0 | 生产无外部显式调用；内部调用 swap 为 1 条 | owner 不得公开，独立赋值保留 |
| 构造/复制（不含定义/参数声明） | 17 | 下方实例清单：1 个 Context live owner、其余 16 个独立实例/深复制 | 复制不复制 edit_gate，不随意恢复 allocator |
| 公开容器/Properties/counter | 见附录 D | 每个字段逐函数列表，另列未限定 this | 不是 setter 函数，不能用“方法调用数”代替调用者审计 |

补充内部调用：AssFile::Sort(member) 在 ass_file.cpp:260 以未限定名调用 static Sort，一条内部转发；上表 Sort 为外部 member 调用，static 无独立外部直接调用。AssFile::operator= 在 .cpp:92 以未限定名调用 swap；生产源码外部 AssFile 整对象赋值未发现。live 完整 swap 的外部直接调用为 subs_controller.cpp:175（ass->swap(temp)）、235（blank.swap(*ass)），均属未授权 Load/Close；AssFile::swap 内各字段 .swap 是容器操作，单列于附录 D，不能误算为 AssFile::swap caller。

构造/复制的已确认实例：context.cpp:37（live owner）；ass_exporter.cpp:84（导出 copy）；async_video_provider.cpp:177（renderer copy）；dialog_style_manager.cpp:696（导入 temp）；dialog_video_properties.cpp:539（calculated）；subs_controller.cpp:93/171/234/271（Undo old、load temp、close blank、autosave copy）；subs_preview.cpp:52（preview owner）；subtitle_compare.cpp:127（baseline owner）；subtitle_format_ebu3264.cpp:629、encore.cpp:58、microdvd.cpp:131、srt.cpp:417、transtation.cpp:55、ttxt.cpp:161（六种导出 copy）。构造后流程归属见正文，不把每个 new AssDialogue 误算为 AssFile caller。

## 附录 D. 公共容器/属性的所有显式 receiver 使用点

下表数量为逐点核查的“源代码访问行数”，同一行可能同时读两个对象、取 begin/end 或在 lambda 后发生修改；函数/归属列列出全部读取/写入调用者，不能把行数当成独立 API caller 数。AssFile 方法内部的未限定成员另列，避免仅搜索 .Text 或 c->ass 的遗漏。

| 接口 | 显式访问行数 | 去重调用函数数 | 定义及建议 |
| --- | ---: | ---: | --- |
| Events | 177 | 123 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| Styles | 47 | 34 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| Info | 25 | 20 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| Attachments | 18 | 14 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| Extradata | 12 | 10 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| Properties | 45 | 28 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |
| next_extradata_id | 3 | 3 | ass_file.h public；live 只读/受控写，独立可变；正文 4.1 |

### D.1 Events 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:76 | AssFile::AssFile |
| src/ass_file.cpp:84 | AssFile::swap |
| src/ass_parser.cpp:186 | AssParser::ParseEventLine |
| src/async_video_provider.cpp:180,181 | AsyncVideoProvider::LoadSubtitles |
| src/async_video_provider.cpp:197,200 | AsyncVideoProvider::UpdateSubtitles |
| src/async_video_provider.cpp:216 | AsyncVideoProvider::PreviewSubtitles |
| src/async_video_provider.cpp:273 | AsyncVideoProvider::ProcAsync |
| src/audio_edit_session.h:35 | Refresh |
| src/audio_edit_session.h:57 | Begin |
| src/audio_edit_session.h:73 | Read |
| src/audio_edit_session.h:82 | Active |
| src/audio_edit_session.h:95 | Commit |
| src/audio_timing_dialogue.cpp:770,771,774,777,784,785,793 | AudioTimingControllerDialogue::RegenerateInactiveLines |
| src/audio_timing_dialogue.cpp:829 | AudioTimingControllerDialogue::RegenerateSelectedLines |
| src/auto4_lua.cpp:951,953,957,963,964 | LuaCommand::operator() |
| src/auto4_lua_assfile.cpp:721,728 | LuaAssFile::ProcessingComplete |
| src/auto4_lua_assfile.cpp:771 | LuaAssFile::LuaAssFile |
| src/base_grid.cpp:141 | BaseGrid::OnSubtitlesCommit |
| src/base_grid.cpp:221 | BaseGrid::UpdateMaps |
| src/base_grid.cpp:706 | BaseGrid::RowsForWrite |
| src/command/edit.cpp:601,617,630 | delete_lines |
| src/command/edit.cpp:701,702,718 | duplicate_lines |
| src/command/edit.cpp:894 | try_paste_lines |
| src/command/edit.cpp:958 | edit_line_paste_over::operator() |
| src/command/edit.cpp:1082 | edit_line_recombine::operator() |
| src/command/edit.cpp:1126,1131 | edit_line_split_by_karaoke::operator() |
| src/command/edit.cpp:1151 | split_lines |
| src/command/edit.cpp:1433 | PasteSubtitleLines |
| src/command/grid.cpp:83 | grid_line_next_create::operator() |
| src/command/grid.cpp:386 | grid_move_up::operator() |
| src/command/grid.cpp:405 | grid_move_down::operator() |
| src/command/subtitle.cpp:127 | insert_subtitle_at_video |
| src/command/subtitle.cpp:149,159 | subtitle_insert_after::operator() |
| src/command/subtitle.cpp:198,207 | subtitle_insert_before::operator() |
| src/command/subtitle.cpp:410 | subtitle_select_all::operator() |
| src/command/subtitle.cpp:429 | subtitle_select_visible::operator() |
| src/command/time.cpp:66 | validate_adjoinable::Validate |
| src/command/time.cpp:82 | adjoin_lines |
| src/dialog_rectangle.cpp:113 | CanEditDrawing |
| src/dialog_selection.cpp:95 | process |
| src/dialog_shift_times.cpp:397,423 | DialogShiftTimes::Process |
| src/dialog_spellchecker.cpp:271,272 | DialogSpellChecker::FindNext |
| src/dialog_spellchecker.cpp:325,327 | DialogSpellChecker::CheckLine |
| src/dialog_style_editor.cpp:90 | StyleRenamer::Walk |
| src/dialog_timing_processor.cpp:347,348 | DialogTimingProcessor::SortDialogues |
| src/dialog_translation.cpp:71 | DialogTranslation::DialogTranslation |
| src/dialog_translation.cpp:217 | DialogTranslation::NextBlock |
| src/dialog_translation.cpp:243 | DialogTranslation::PrevBlock |
| src/dialog_video_properties.cpp:540 | UpdateVideoProperties |
| src/export_fixstyle.cpp:55 | AssFixStylesFilter::ProcessSubs |
| src/export_framerate.cpp:195 | AssTransformFramerateFilter::TransformFrameRate |
| src/font_file_lister.cpp:227 | FontCollector::GetFontPaths |
| src/grid_column.cpp:115 | GridColumnLineNumber::Width |
| src/grid_column.cpp:174,175 | GridColumnLayer::Width |
| src/grid_column.cpp:202 | GridColumnStartTime::Width |
| src/grid_column.cpp:220 | GridColumnEndTime::Width |
| src/grid_column.cpp:248 | GridColumnStyle::Width |
| src/grid_column.cpp:262 | GridColumnEffect::Width |
| src/grid_column.cpp:276 | GridColumnActor::Width |
| src/grid_column.cpp:292 | GridColumnMargin::Width |
| src/project.cpp:152,153,154 | Project::DoLoadSubtitles |
| src/project.cpp:183 | Project::CloseSubtitles |
| src/resolution_resampler.cpp:271 | ResampleResolution |
| src/search_replace_engine.cpp:231,252 | SearchReplaceEngine::FindReplace |
| src/search_replace_engine.cpp:275 | SearchReplaceEngine::ReplaceAll |
| src/selection_controller.cpp:59 | SelectionController::PrepareSilent |
| src/selection_controller.cpp:122 | SelectionController::PrevLine |
| src/selection_controller.cpp:131 | SelectionController::NextLine |
| src/subs_controller.cpp:82,83 | SubsController::UndoInfo::UndoInfo |
| src/subs_controller.cpp:94,112 | SubsController::UndoInfo::Apply |
| src/subs_controller.cpp:339,340,341 | SubsController::OnCommit |
| src/subs_edit_box.cpp:404 | SubsEditBox::PopulateList |
| src/subs_preview.cpp:61 | SubtitlesPreview::SubtitlesPreview |
| src/subtitle_binding.cpp:55 | ExpandBoundSelection |
| src/subtitle_binding.cpp:71,88 | BindSelectedSubtitles |
| src/subtitle_binding.cpp:113 | UnbindSelectedSubtitles |
| src/subtitle_compare.cpp:23 | extras |
| src/subtitle_compare.cpp:54 | ProjectDocument |
| src/subtitle_compare.cpp:83 | AnalyzeDependencies |
| src/subtitle_dialog_edit.h:49 | ActiveID |
| src/subtitle_dialog_edit.h:57,59,61 | Reset |
| src/subtitle_dialog_edit.h:70 | ResetAll |
| src/subtitle_dialog_edit.h:86,89,93 | SubtitleDialogEdit::Validate |
| src/subtitle_format.cpp:73 | SubtitleFormat::CanSave |
| src/subtitle_format.cpp:144 | SubtitleFormat::StripTags |
| src/subtitle_format.cpp:149 | SubtitleFormat::ConvertNewlines |
| src/subtitle_format.cpp:164 | SubtitleFormat::StripComments |
| src/subtitle_format.cpp:173,174,175,185 | SubtitleFormat::RecombineOverlaps |
| src/subtitle_format.cpp:234,237 | SubtitleFormat::MergeIdentical |
| src/subtitle_format_ass.cpp:162 | AssSubtitleFormat::WriteFile |
| src/subtitle_format_ass.cpp:171 | AssSubtitleFormat::ExportFile |
| src/subtitle_format_ebu3264.cpp:359,362 | convert_subtitles |
| src/subtitle_format_encore.cpp:73 | EncoreSubtitleFormat::WriteFile |
| src/subtitle_format_microdvd.cpp:123 | MicroDVDSubtitleFormat::ReadFile |
| src/subtitle_format_microdvd.cpp:146 | MicroDVDSubtitleFormat::WriteFile |
| src/subtitle_format_srt.cpp:400 | SRTSubtitleFormat::ReadFile |
| src/subtitle_format_srt.cpp:430 | SRTSubtitleFormat::WriteFile |
| src/subtitle_format_srt.cpp:443 | SRTSubtitleFormat::CanSave |
| src/subtitle_format_ssa.cpp:84 | SsaSubtitleFormat::WriteFile |
| src/subtitle_format_transtation.cpp:66 | TranStationSubtitleFormat::WriteFile |
| src/subtitle_format_ttxt.cpp:90,101 | TTXTSubtitleFormat::ReadFile |
| src/subtitle_format_ttxt.cpp:175 | TTXTSubtitleFormat::WriteFile |
| src/subtitle_format_ttxt.cpp:262,263,269 | TTXTSubtitleFormat::ConvertToTTXT |
| src/subtitle_format_txt.cpp:122 | TXTSubtitleFormat::ReadFile |
| src/subtitle_format_txt.cpp:130,146 | TXTSubtitleFormat::WriteFile |
| src/subtitle_project_access.cpp:69 | SubtitleProjectAccess::TryBeginInteraction |
| src/subtitle_project_access.cpp:82 | SubtitleProjectAccess::Interaction::UpdateRows |
| src/subtitle_project_access.cpp:101,110,111,112 | SubtitleProjectAccess::Interaction::UpdateLayout |
| src/subtitle_project_access.cpp:130,145 | SubtitleProjectAccess::Interaction::InsertBefore |
| src/subtitle_project_access.cpp:157,158,161 | SubtitleProjectAccess::Interaction::LinkAdjacent |
| src/subtitle_project_access.cpp:173 | SubtitleProjectAccess::Interaction::Commit |
| src/subtitle_project_access.h:74 | SetDialogueField |
| src/subtitles_provider.cpp:102 | SubtitlesProvider::LoadSubtitles |
| src/visual_tool.cpp:89 | VisualToolBase::ReadSelection |
| src/visual_tool.cpp:99,107 | VisualToolBase::RefreshRows |
| src/visual_tool.cpp:153,154 | VisualToolBase::BeginEdit |
| src/visual_tool.cpp:182 | VisualToolBase::ValidateOriginals |
| src/visual_tool.cpp:202 | VisualToolBase::EndEdit |
| src/visual_tool.cpp:273 | VisualToolBase::GetActiveDialogueLine |
| src/visual_tool.cpp:282 | VisualToolBase::SelectLine |
| src/visual_tool.cpp:289 | VisualToolBase::SelectFeature |
| src/visual_tool.cpp:297 | VisualToolBase::DeselectFeature |
| src/visual_tool.cpp:312 | VisualToolBase::InsertDrawing |

### D.2 Styles 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:73 | AssFile::AssFile |
| src/ass_file.cpp:83 | AssFile::swap |
| src/ass_parser.cpp:191 | AssParser::ParseStyleLine |
| src/ass_style_storage.cpp:118 | AssStyleStorage::ReplaceIntoFile |
| src/auto4_lua.cpp:820 | selected_rows |
| src/auto4_lua.cpp:843 | LuaCommand::Validate |
| src/auto4_lua.cpp:878 | LuaCommand::operator() |
| src/auto4_lua.cpp:986 | LuaCommand::IsActive |
| src/auto4_lua_assfile.cpp:720,727 | LuaAssFile::ProcessingComplete |
| src/auto4_lua_assfile.cpp:769 | LuaAssFile::LuaAssFile |
| src/dialog_rectangle.cpp:44 | ReadDrawing |
| src/dialog_rectangle.cpp:202 | EditDrawing |
| src/dialog_style_editor.cpp:440,490 | DialogStyleEditor::Apply |
| src/dialog_style_manager.cpp:392 | DialogStyleManager::LoadCurrentStyles |
| src/dialog_style_manager.cpp:552 | DialogStyleManager::OnCopyToCurrent |
| src/dialog_style_manager.cpp:587 | DialogStyleManager::PasteToCurrent |
| src/dialog_style_manager.cpp:743 | DialogStyleManager::OnCurrentImport |
| src/dialog_style_manager.cpp:893,898,901 | DialogStyleManager::MoveStyles |
| src/font_file_lister.cpp:218 | FontCollector::GetFontPaths |
| src/resolution_resampler.cpp:269 | ResampleResolution |
| src/subs_controller.cpp:79,80 | SubsController::UndoInfo::UndoInfo |
| src/subs_controller.cpp:97,108 | SubsController::UndoInfo::Apply |
| src/subs_controller.cpp:337,338 | SubsController::OnCommit |
| src/subs_preview.cpp:60 | SubtitlesPreview::SubtitlesPreview |
| src/subtitle_compare.cpp:99,100 | AnalyzeDependencies |
| src/subtitle_dialog_edit.h:64 | Reset |
| src/subtitle_dialog_edit.h:86,87 | SubtitleDialogEdit::Validate |
| src/subtitle_format_ass.cpp:160 | AssSubtitleFormat::WriteFile |
| src/subtitle_format_ass.cpp:169 | AssSubtitleFormat::ExportFile |
| src/subtitle_format_ssa.cpp:57 | SsaSubtitleFormat::WriteFile |
| src/subtitle_project_access.cpp:101,104,105,106,119 | SubtitleProjectAccess::Interaction::UpdateLayout |
| src/subtitle_project_access.cpp:144 | SubtitleProjectAccess::Interaction::InsertBefore |
| src/subtitles_provider.cpp:87 | SubtitlesProvider::LoadSubtitles |
| src/visual_tool_rectangle.cpp:212 | VisualToolRectangle::Finish |

### D.3 Info 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:68 | AssFile::AssFile |
| src/ass_file.cpp:82 | AssFile::swap |
| src/ass_parser.cpp:168 | AssParser::ParseScriptInfoLine |
| src/auto4_lua.cpp:820 | selected_rows |
| src/auto4_lua.cpp:843 | LuaCommand::Validate |
| src/auto4_lua.cpp:878 | LuaCommand::operator() |
| src/auto4_lua.cpp:986 | LuaCommand::IsActive |
| src/auto4_lua_assfile.cpp:165 | LuaAssFile::AssEntryToLua |
| src/auto4_lua_assfile.cpp:405 | LuaAssFile::InitScriptInfoIfNeeded |
| src/auto4_lua_assfile.cpp:719,726 | LuaAssFile::ProcessingComplete |
| src/auto4_lua_assfile.cpp:767 | LuaAssFile::LuaAssFile |
| src/subs_controller.cpp:75,76 | SubsController::UndoInfo::UndoInfo |
| src/subs_controller.cpp:95,106 | SubsController::UndoInfo::Apply |
| src/subtitle_dialog_edit.h:65 | Reset |
| src/subtitle_dialog_edit.h:86,88 | SubtitleDialogEdit::Validate |
| src/subtitle_format_ass.cpp:158 | AssSubtitleFormat::WriteFile |
| src/subtitle_format_ass.cpp:168 | AssSubtitleFormat::ExportFile |
| src/subtitle_format_ssa.cpp:51 | SsaSubtitleFormat::WriteFile |
| src/subtitle_project_access.cpp:103,120 | SubtitleProjectAccess::Interaction::UpdateLayout |
| src/subtitles_provider.cpp:83 | SubtitlesProvider::LoadSubtitles |

### D.4 Attachments 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:69 | AssFile::AssFile |
| src/ass_file.cpp:85 | AssFile::swap |
| src/ass_parser.cpp:107 | AssParser::FinishAttachment |
| src/dialog_attachments.cpp:154 | DialogAttachments::UpdateList |
| src/dialog_attachments.cpp:208,224 | DialogAttachments::OnExtract |
| src/dialog_attachments.cpp:251 | DialogAttachments::OnDelete |
| src/subs_controller.cpp:72 | SubsController::UndoInfo::UndoInfo |
| src/subs_controller.cpp:96,109 | SubsController::UndoInfo::Apply |
| src/subtitle_format.cpp:69 | SubtitleFormat::CanSave |
| src/subtitle_format_ass.cpp:161 | AssSubtitleFormat::WriteFile |
| src/subtitle_format_ass.cpp:170 | AssSubtitleFormat::ExportFile |
| src/subtitle_format_srt.cpp:439 | SRTSubtitleFormat::CanSave |
| src/subtitle_format_ssa.cpp:69,76 | SsaSubtitleFormat::WriteFile |
| src/subtitles_provider.cpp:90,96 | SubtitlesProvider::LoadSubtitles |

### D.5 Extradata 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:70 | AssFile::AssFile |
| src/ass_file.cpp:86 | AssFile::swap |
| src/ass_parser.cpp:239 | AssParser::ParseExtradataLine |
| src/subs_controller.cpp:73 | SubsController::UndoInfo::UndoInfo |
| src/subs_controller.cpp:98,118 | SubsController::UndoInfo::Apply |
| src/subtitle_compare.cpp:18 | entries |
| src/subtitle_dialog_edit.h:60 | Reset |
| src/subtitle_dialog_edit.h:90,91 | SubtitleDialogEdit::Validate |
| src/subtitle_format_ass.cpp:163 | AssSubtitleFormat::WriteFile |
| src/subtitle_project_access.cpp:213 | SubtitleProjectAccess::WriteAccess::SetExtradataValue |

### D.6 Properties 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:87 | AssFile::swap |
| src/ass_parser.cpp:82,88 | ProcessProperty |
| src/auto4_base.cpp:188 | ExportFilter::GetConfigDialogWindow |
| src/auto4_base.cpp:199 | ExportFilter::LoadSettings |
| src/auto4_base.cpp:373 | LocalScriptManager::Reload |
| src/auto4_base.cpp:474 | LocalScriptManager::SaveLoadedList |
| src/auto4_lua.cpp:340,352,353,354,355 | project_properties |
| src/base_grid.cpp:451 | BaseGrid::OnScroll |
| src/base_grid.cpp:642 | BaseGrid::ScrollTo |
| src/base_grid.cpp:668 | BaseGrid::AdjustScrollbar |
| src/dialog_export.cpp:118,149 | DialogExport::DialogExport |
| src/dialog_export.cpp:177,180,181,182 | DialogExport::~DialogExport |
| src/dialog_export.cpp:200 | DialogExport::OnProcess |
| src/dialog_style_manager.cpp:429 | DialogStyleManager::OnChangeCatalog |
| src/dialog_style_manager.cpp:451 | DialogStyleManager::LoadCatalog |
| src/project.cpp:70,71,72,73 | Project::UpdateRelativePaths |
| src/project.cpp:182 | Project::CloseSubtitles |
| src/project.cpp:427,428,429 | Project::CloseVideo |
| src/selection_controller.cpp:79 | SelectionController::InstallSilent |
| src/selection_controller.cpp:94 | SelectionController::SetActiveLine |
| src/selection_controller.cpp:106 | SelectionController::SetSelectionAndActive |
| src/subs_controller.cpp:176 | SubsController::Load |
| src/subtitle_format_ass.cpp:159 | AssSubtitleFormat::WriteFile |
| src/video_controller.cpp:94 | VideoController::RequestFrame |
| src/video_controller.cpp:205,206,213,214 | VideoController::SetAspectRatio |
| src/video_display.cpp:377 | VideoDisplay::PositionVideo |
| src/video_display.cpp:641 | VideoDisplay::SetWindowZoom |
| src/video_display.cpp:694 | VideoDisplay::SetWindowZoomFromBox |

### D.7 next_extradata_id 调用者

| 位置（同函数访问行合并） | 类/函数 |
| --- | --- |
| src/ass_file.cpp:71 | AssFile::AssFile |
| src/ass_file.cpp:88 | AssFile::swap |
| src/ass_parser.cpp:238 | AssParser::ParseExtradataLine |

AssFile 内部未限定 this 成员还包括：析构清除 Styles/Events；LoadDefault 写 Info/Styles/Events；iterator_to 对 Events 定位；InsertAttachment 写 Attachments；SetScriptInfo 写 Info/AssInfo；GetStyle 返回 Styles 节点；Commit 写 Row 并发 PushState/AnnounceCommit；Sort 排序 Events；AddExtradata 查重、写 Extradata/counter；CleanExtradata 遍历行并更新 ExtradataIds/erase Extra。所有定义已逐函数阅读，不能因没有显式 receiver 就排除。

额外可变类型/入口索引：ass_dialogue.h（Base 全 public 字段，AssDialogue::UpdateText/StripTags/赋值及 hook）；ass_style.h（全部字段/UpdateData/SwapData/赋值及 hook）；ass_info.h:33 SetValue；ass_attachment.h（独立值赋值及附件 vector）；ass_entry.h auto_unlink hook；ass_style_storage.h/.cpp（独立 Store 与 ReplaceIntoFile）；ass_parser.h/.cpp（target 与 ProcessProperty/FinishAttachment/Parse*）；subtitle_format.h/.cpp、各 subtitle_format_* 与 mkv_wrap.cpp（mutable target、StripTags/Comments/ConvertNewlines/MergeIdentical/RecombineOverlaps）；resolution_resampler.cpp（双用途）；auto4_lua.h/.cpp、auto4_lua_assfile.cpp（live/独立双用途，字段及容器发布）；subs_controller.h/.cpp（公开 Load/Close/Save、UpdateProperties signal）；project.h/.cpp（公开媒体/字幕生命周期）；async_video_provider.h/.cpp（复制后独立 worker）；font_file_lister.cpp:212 与 dialog_fonts_collector.cpp（后台 live 只读借用）。

## 附录 E. SelectionController 生产调用者索引

只统计 selectionController/selection_controller 与实现内的直接接口调用；AudioTiming::Next/其他控件的同名方法不属于此表。调用者读写语义在第 5 节，尤其不能把 SetSelectedSet/NextLine 自动计为字幕写入。实现内未限定 Next/Prev -> SetSelectionAndActive 已在第 5 节说明。

| 接口 | 直接调用点数 | 全部位置与调用函数 |
| --- | ---: | --- |
| GetActiveLine | 52 | src/auto4_lua.cpp:842 LuaCommand::Validate; src/auto4_lua.cpp:881 LuaCommand::operator(); src/auto4_lua.cpp:937 LuaCommand::operator(); src/auto4_lua.cpp:985 LuaCommand::IsActive; src/base_grid.cpp:370 BaseGrid::OnPaint; src/base_grid.cpp:777 BaseGrid::OnKeyDown; src/command/edit.cpp:315 update_lines; src/command/edit.cpp:353 show_color_picker; src/command/edit.cpp:525 edit_font::operator(); src/command/edit.cpp:893 try_paste_lines; src/command/edit.cpp:955 edit_line_paste_over::operator(); src/command/edit.cpp:1029 edit_line_recombine::operator(); src/command/edit.cpp:1139 edit_line_split_by_karaoke::operator(); src/command/edit.cpp:1140 edit_line_split_by_karaoke::operator(); src/command/edit.cpp:1149 split_lines; src/command/edit.cpp:1307 edit_line_reverse_move::Validate; src/command/edit.cpp:1312 edit_line_reverse_move::operator(); src/command/edit.cpp:1365 edit_revert::operator(); src/command/edit.cpp:1380 edit_clear::operator(); src/command/edit.cpp:1396 edit_clear_text::operator(); src/command/edit.cpp:1416 edit_insert_original::operator(); src/command/edit.cpp:1431 PasteSubtitleLines; src/command/grid.cpp:74 grid_line_next_create::operator(); src/command/grid.cpp:76 grid_line_next_create::operator(); src/command/subtitle.cpp:122 insert_subtitle_at_video; src/command/subtitle.cpp:124 insert_subtitle_at_video; src/command/subtitle.cpp:142 subtitle_insert_after::operator(); src/command/subtitle.cpp:191 subtitle_insert_before::operator(); src/command/time.cpp:142 time_frame_current::operator(); src/command/video.cpp:350 video_frame_next_boundary::operator(); src/command/video.cpp:366 video_frame_next_boundary::operator(); src/command/video.cpp:417 video_frame_prev_boundary::operator(); src/command/video.cpp:433 video_frame_prev_boundary::operator(); src/command/video.cpp:567 video_jump_end::operator(); src/command/video.cpp:580 video_jump_start::operator(); src/dialog_selection.cpp:244 DialogSelection::Process; src/dialog_spellchecker.cpp:250 DialogSpellChecker::FindNext; src/dialog_spellchecker.cpp:344 DialogSpellChecker::Replace; src/dialog_style_manager.cpp:399 DialogStyleManager::LoadCurrentStyles; src/dialog_styling_assistant.cpp:155 DialogStyling::DialogStyling; src/initial_line_state.cpp:24 InitialLineState::InitialLineState; src/search_replace_engine.cpp:197 SearchReplaceEngine::FindReplace; src/subs_controller.cpp:128 UpdateActiveLine; src/subs_edit_ctrl.cpp:241 SubsTextEditCtrl::OnChar; src/subs_edit_ctrl.cpp:315 SubsTextEditCtrl::ShowCompletion; src/subs_edit_ctrl.cpp:522 SubsTextEditCtrl::UpdateStyle; src/subs_edit_ctrl.cpp:565 SubsTextEditCtrl::UpdateCallTip; src/video_box.cpp:129 VideoBox::UpdateTimeBoxes; src/video_controller.cpp:155 VideoController::PlayLine; src/video_controller.cpp:161 VideoController::PlayLine; src/video_controller.cpp:163 VideoController::PlayLine; src/visual_tool.cpp:300 VisualToolBase::DeselectFeature |
| GetSelectedSet | 57 | src/audio_timing_dialogue.cpp:762 AudioTimingControllerDialogue::RegenerateInactiveLines; src/audio_timing_dialogue.cpp:828 AudioTimingControllerDialogue::RegenerateSelectedLines; src/auto4_lua.cpp:819 selected_rows; src/base_grid.cpp:262 BaseGrid::SelectRow; src/base_grid.cpp:264 BaseGrid::SelectRow; src/base_grid.cpp:371 BaseGrid::OnPaint; src/base_grid.cpp:538 BaseGrid::OnMouseEvent; src/base_grid.cpp:620 BaseGrid::OnContextMenu; src/command/audio.cpp:172 audio_save_clip::Validate; src/command/audio.cpp:176 audio_save_clip::operator(); src/command/edit.cpp:96 validate_sel_nonempty::Validate; src/command/edit.cpp:103 validate_video_and_sel_nonempty::Validate; src/command/edit.cpp:110 validate_sel_multiple::Validate; src/command/edit.cpp:322 update_lines; src/command/edit.cpp:328 update_lines; src/command/edit.cpp:358 show_color_picker; src/command/edit.cpp:593 delete_lines; src/command/edit.cpp:694 duplicate_lines; src/command/edit.cpp:939 edit_line_paste_over::Validate; src/command/edit.cpp:950 edit_line_paste_over::operator(); src/command/edit.cpp:1026 edit_line_recombine::operator(); src/command/edit.cpp:1325 edit_bind_subtitles::Validate; src/command/edit.cpp:1348 edit_unbind_subtitles::Validate; src/command/grid.cpp:119 validate_sel_multiple::Validate; src/command/grid.cpp:132 grid_sort_actor_selected::operator(); src/command/grid.cpp:160 grid_sort_effect_selected::operator(); src/command/grid.cpp:188 grid_sort_end_selected::operator(); src/command/grid.cpp:216 grid_sort_layer_selected::operator(); src/command/grid.cpp:244 grid_sort_start_selected::operator(); src/command/grid.cpp:272 grid_sort_style_selected::operator(); src/command/grid.cpp:380 grid_move_up::Validate; src/command/grid.cpp:386 grid_move_up::operator(); src/command/grid.cpp:399 grid_move_down::Validate; src/command/grid.cpp:405 grid_move_down::operator(); src/command/grid.cpp:419 grid_swap::Validate; src/command/grid.cpp:425 grid_swap::operator(); src/command/subtitle.cpp:66 validate_nonempty_selection::Validate; src/command/subtitle.cpp:73 validate_nonempty_selection_video_loaded::Validate; src/command/time.cpp:64 validate_adjoinable::Validate; src/command/time.cpp:78 adjoin_lines; src/command/time.cpp:141 time_frame_current::operator(); src/command/time.cpp:171 snap_subs_video; src/command/time.cpp:255 time_snap_scene::operator(); src/dialog_selection.cpp:207 DialogSelection::Process; src/dialog_shift_times.cpp:264 DialogShiftTimes::OnSelectedSetChanged; src/dialog_shift_times.cpp:377 DialogShiftTimes::Process; src/dialog_timing_processor.cpp:344 DialogTimingProcessor::SortDialogues; src/search_replace_engine.cpp:233 SearchReplaceEngine::FindReplace; src/search_replace_engine.cpp:272 SearchReplaceEngine::ReplaceAll; src/subs_controller.cpp:134 UpdateSelection; src/subs_edit_box.cpp:488 SubsEditBox::SetSelectedRows; src/subs_edit_box.cpp:512 SubsEditBox::CommitTimes; src/subtitle_binding.cpp:65 BindSelectedSubtitles; src/subtitle_binding.cpp:104 UnbindSelectedSubtitles; src/visual_tool.cpp:88 VisualToolBase::ReadSelection; src/visual_tool.cpp:288 VisualToolBase::SelectFeature; src/visual_tool.cpp:295 VisualToolBase::DeselectFeature |
| GetSortedSelection | 5 | src/command/edit.cpp:587 copy_lines; src/command/edit.cpp:802 combine_lines; src/command/edit.cpp:968 edit_line_paste_over::operator(); src/command/edit.cpp:1106 edit_line_split_by_karaoke::operator(); src/command/time.cpp:68 validate_adjoinable::Validate |
| ReadActiveLine | 4 | src/audio_edit_session.h:81 Active; src/subtitle_dialog_edit.h:48 ActiveID; src/visual_tool.cpp:105 VisualToolBase::RefreshRows; src/visual_tool.cpp:272 VisualToolBase::GetActiveDialogueLine |
| ReadSelectedLines | 0 | 无该 receiver 的生产直接调用；Prepare/Install 当前由集成测试验证 |
| SetActiveLine | 7 | src/base_grid.cpp:534 BaseGrid::OnMouseEvent; src/base_grid.cpp:621 BaseGrid::OnContextMenu; src/base_grid.cpp:778 BaseGrid::OnKeyDown; src/base_grid.cpp:781 BaseGrid::OnKeyDown; src/command/subtitle.cpp:434 subtitle_select_visible::operator(); src/search_replace_engine.cpp:243 SearchReplaceEngine::FindReplace; src/visual_tool.cpp:282 VisualToolBase::SelectLine |
| SetSelectedSet | 8 | src/base_grid.cpp:258 BaseGrid::SelectRow; src/base_grid.cpp:269 BaseGrid::SelectRow; src/base_grid.cpp:589 BaseGrid::OnMouseEvent; src/base_grid.cpp:807 BaseGrid::OnKeyDown; src/command/subtitle.cpp:411 subtitle_select_all::operator(); src/command/subtitle.cpp:439 subtitle_select_visible::operator(); src/subtitle_binding.cpp:96 BindSelectedSubtitles; src/visual_tool.cpp:290 VisualToolBase::SelectFeature |
| SetSelectionAndActive | 23 | src/auto4_lua.cpp:942 LuaCommand::operator(); src/auto4_lua.cpp:967 LuaCommand::operator(); src/base_grid.cpp:545 BaseGrid::OnMouseEvent; src/base_grid.cpp:571 BaseGrid::OnMouseEvent; src/base_grid.cpp:623 BaseGrid::OnContextMenu; src/command/edit.cpp:153 paste_lines; src/command/edit.cpp:634 delete_lines; src/command/edit.cpp:757 duplicate_lines; src/command/edit.cpp:812 combine_lines; src/command/edit.cpp:896 try_paste_lines; src/command/edit.cpp:1091 edit_line_recombine::operator(); src/command/edit.cpp:1142 edit_line_split_by_karaoke::operator(); src/command/subtitle.cpp:130 insert_subtitle_at_video; src/command/subtitle.cpp:165 subtitle_insert_after::operator(); src/command/subtitle.cpp:211 subtitle_insert_before::operator(); src/dialog_selection.cpp:247 DialogSelection::Process; src/dialog_spellchecker.cpp:328 DialogSpellChecker::CheckLine; src/project.cpp:157 Project::DoLoadSubtitles; src/project.cpp:184 Project::CloseSubtitles; src/search_replace_engine.cpp:245 SearchReplaceEngine::FindReplace; src/subs_controller.cpp:121 SubsController::UndoInfo::Apply; src/visual_tool.cpp:302 VisualToolBase::DeselectFeature; src/visual_tool.cpp:313 VisualToolBase::InsertDrawing |
| NextLine | 7 | src/audio_timing_dialogue.cpp:481 AudioTimingControllerDialogue::Next; src/audio_timing_karaoke.cpp:183 AudioTimingControllerKaraoke::Next; src/command/grid.cpp:56 grid_line_next::operator(); src/command/grid.cpp:75 grid_line_next_create::operator(); src/command/grid.cpp:85 grid_line_next_create::operator(); src/command/video.cpp:365 video_frame_next_boundary::operator(); src/dialog_translation.cpp:212 DialogTranslation::NextBlock |
| PrevLine | 5 | src/audio_timing_dialogue.cpp:507 AudioTimingControllerDialogue::Prev; src/audio_timing_karaoke.cpp:198 AudioTimingControllerKaraoke::Prev; src/command/grid.cpp:97 grid_line_prev::operator(); src/command/video.cpp:432 video_frame_prev_boundary::operator(); src/dialog_translation.cpp:238 DialogTranslation::PrevBlock |
| AddActiveLineListener | 12 | src/audio_karaoke.cpp:63 AudioKaraoke::AudioKaraoke; src/audio_timing_dialogue.cpp:431 AudioTimingControllerDialogue::AudioTimingControllerDialogue; src/base_grid.cpp:96 BaseGrid::BaseGrid; src/dialog_rectangle.cpp:133 EditDrawing; src/dialog_style_manager.cpp:264 DialogStyleManager::DialogStyleManager; src/dialog_styling_assistant.cpp:58 DialogStyling::DialogStyling; src/dialog_translation.cpp:69 DialogTranslation::DialogTranslation; src/initial_line_state.cpp:22 InitialLineState::InitialLineState; src/subs_controller.cpp:166 SubsController::SetSelectionController; src/subs_edit_box.cpp:259 SubsEditBox::SubsEditBox; src/video_controller.cpp:55 VideoController::VideoController; src/visual_tool.cpp:64 VisualToolBase::VisualToolBase |
| AddSelectionListener | 8 | src/audio_timing_dialogue.cpp:432 AudioTimingControllerDialogue::AudioTimingControllerDialogue; src/base_grid.cpp:97 BaseGrid::BaseGrid; src/dialog_shift_times.cpp:140 DialogShiftTimes::DialogShiftTimes; src/subs_controller.cpp:167 SubsController::SetSelectionController; src/subs_edit_box.cpp:260 SubsEditBox::SubsEditBox; src/video_box.cpp:106 VideoBox::VideoBox; src/visual_tool.cpp:68 VisualToolBase::VisualToolBase; src/visual_tool_drag.cpp:48 VisualToolDrag::VisualToolDrag |
| PrepareSilent | 0 | 无该 receiver 的生产直接调用；Prepare/Install 当前由集成测试验证 |
| InstallSilent | 0 | 无该 receiver 的生产直接调用；Prepare/Install 当前由集成测试验证 |

通知注册的函数签名同样纳入迁移；Context::selectionController 的 const unique_ptr 不限制其非 const 方法。此表与正文的 Selection 内部 file alias 调查合并使用，不能靠搜索 GetActiveLine 为零独立证明所有权安全。
