# S0 evidence and proposed v1 contract

Original investigation baseline: codex/compare-tab 73f63a4, 2026-12-11. That investigation changed no production source. The native persistence supplement below adds storage fixes and integration probes; files are now tracked under docs/animation-editor/s0. This remains a candidate contract, not animation-group implementation or player certification.

## Observed persistence

- src/ass_dialogue.cpp:48-64 allocates runtime Id; GetEntryData:164-196 writes no Id. Persistent UUID must live in extradata. Extradata numeric ID is a file-local reference, not identity.
- src/ass_dialogue.cpp:120-138 parses {=id}; src/ass_parser.cpp:220-245 reads extradata; src/subtitle_format_ass.cpp:131-174 writes it on normal Save. ExportFile:170 onward omits extradata entirely. Export is baked delivery only.
- src/ass_file.cpp:298-306 deduplicates equal key+value; CleanExtradata:343-374 removes unreferenced entries and duplicate keys on each line. A detached group registry with no event reference is lost. Attach one group JSON entry to the source comment and a separate ownership marker to every generated dialogue.
- Proposed source treatment: preserve original full row fields in JSON; Comment source while animation enabled; generated Dialogue rows only are visible. Disabling restores was_comment; deleting/replacing outputs targets only matching group_uid + output_uid. Never remove all Effect=fx rows. Templater currently does so in automation/autoload/kara-templater.lua:62-65.
- ASS serialization rounds to centiseconds; original 1003/3007 ms source must remain in JSON for exact restoration. The same limitation applies to output event boundaries; retain ms internally, report quantization on delivery.
- Normal save/reopen, history, gating paths were exercised by cached ordinary-edit-tests; 33 passed, 0 failed in fresh tests/run_isolated.py root. regression-results.json is machine evidence. This confirms current support paths, not new animation group code.

## 原生持久化补验（2026-12-11）

新增 `tests/tests/animation_persistence.cpp`，接入 Meson 的 `ordinary editing integration`。探针通过真实 `SubsController::Load/Save/Undo/Redo` 与 ASS 编解码器处理现有跨句动画样本，输出留在隔离目录，不写用户配置或样本旁备份。结果见 `native-persistence-results.json`。

本轮新增 9 项原生测试、67 项保存 / 附加数据 / 历史 / Lua 相关回归全部通过，29 个非法数据变体被拒绝。首次沙箱回归有 5 项工作台目录 `canonical` 权限失败，在正常权限的新隔离目录复跑全部通过。Windows `build/preview/aegisub.exe` 已完成增量编译链接；环境中 MSVC C1902 通过进程级 `_CL_=/Z7` 绕过，版本生成通过将 Git cmd 目录放在 PATH 首位后直接运行已有 Ninja 图完成，未修改全局配置。

- 首轮实测发现：样本附加数据定义按 `0,2,1,3` 排列，解析器未排序，而读取 / 清理按有序 ID 二分查找，造成源行 / 输出标记错配，保存重开报 `Missing candidate extradata reference`。修复解析入口维护 ID 顺序，并让查找必须精确匹配 ID；引用列表顺序不再影响查找。
- 覆盖：连续保存重开、原始毫秒 JSON、未知未来版本和无关附加数据原样保留、元数据撤销重做、比较时拒绝写入 / 保存、保存失败不改状态、烘焙导出以及缺失 ID 不误指向相邻记录。
- 删除主源行再保存，会清除失去引用的组 JSON，而其余源行 / 输出所有权标记仍在；撤销可恢复。这是已确认的恢复需求，尚无动画组自动恢复功能。
- 普通 ASS 事件会按厘秒量化，1003/3007 ms 的精确原始值仅在 JSON 中保留；该测试未实现禁用动画后的毫秒恢复。
- 现有存储层可原样保留未知版本；“未来版本只读”仍需动画模型实施。导出保留烘焙行并移除创作元数据，不能当作可继续编辑的工程文件。
- Python 候选验证扩充至 29 个非法变体，增加版本、源行字段、参数整数 / 布尔类型、资源路径与哈希检查；仍不是完整 schema 验证器。

复跑（已配置 `-Dtests=true` 的构建目录）：

```powershell
meson compile -C <build-dir> ordinary-edit-tests
python tests/run_isolated.py <build-dir>/ordinary-edit-tests.exe --output-root <build-dir>/animation-data --gtest_filter=animation_persistence.* --gtest_output=json:animation-persistence-results.json
python docs/animation-editor/s0/validate_contract.py
```

本轮是 S0 的真实存储补验及底层修复，**不冻结 v1**。后续仍需明确 schema、源行无关附加数据的快照结构，并在原生组操作中验证禁用恢复、完整复制重映射、删主源恢复和失败迁移。项目为桌面 C++ 应用；本轮未新增移动端存储，也未验证其他操作系统。

## 后续原生动画组操作

在上述持久化补验之后，已实现原生 v1 → v2 显式迁移、禁用恢复、整组复制身份重映射，以及取消 / 过期 / 损坏 / 未来版本的拒绝验证。v2 明确源行无关附加数据快照；禁用后重开可恢复仍与序列化事件匹配的原始毫秒精度。使用方式和剩余边界见[动画组操作说明](../group-operations.md)，当前验收证据见 [group-operation-results.json](group-operation-results.json)。此前段落与 `native-persistence-results.json` 记录的是前一阶段，不应作为当前功能缺失清单。

此后新增了 [builtin.fade 原生最小闭环](../basic-fade-preset.md)：普通 Dialogue 生成独立组、重生成、禁用和重新启用，固定模板快照及真实输入哈希；相应补齐毫秒精度和 ASS 事件尾随空格的保存重开行为。该阶段的测试及实际 FFmpeg/libass 渲染证据见 [basic-fade-results.json](basic-fade-results.json)。

## Reuse boundaries

| Existing component | Reuse | Missing scope |
|---|---|---|
| animation_tags / animation_page | move/fad/fade/org, first-block t, position, scroll/banner UI, timeline/write gating | Arbitrary ASS AST, per-word model, preset library, reverse conversion of code |
| SubtitleProjectAccess | Snapshot, revision/write leases, UpdateValues/ReplaceRows, Commit and compare-session refusal | New atomic group regenerate/restore command and UID collision validation |
| Karaoke Templater / karaskel-auto4 | line/syl/char/furi generation, karaoke parsing, text extents and furigana layout | Safe universal importer or arbitrary code visualizer |
| audio karaoke | Manual syllable boundary editing and centisecond karaoke tags | General word/phoneme alignment, language reading model |
| Whisper / VAD | Token timestamps, UTF8 reconstruction, transcript words, speech intervals, model cache | Reliable song alignment, phonemes/reading, user locks; VAD detects speech not lyrics |
| FontCollector | Detect font availability, enumerate/copy/zip | License verification, SHA256 pinning, fallback prevention |
| workbench_process | Shell-free argv, timeout/cancel, process tree, bounded output, explicit environment | OS filesystem/network isolation or malicious code containment |
| libass | Existing preview and final ASS rendering baseline | Python/Lua execution or arbitrary bitmap resource embedding in ASS |

Lua detached-result transactions protect document state only. They are not an OS security sandbox. External arbitrary scripts need a trusted-code mode or separate restricted process design before production.

## Candidate v1 contract

contract-v1.sample.json is a fixture, with placeholder zero hashes explicitly meaning unresolved and generation dirty. Key storage: fx.animation.group on source, fx.animation.output on each output containing version/group_uid/output_uid. An ordered sources array supports cross-sentence paragraph groups in v1. primary_source_uid selects the authoritative JSON host. Other source rows reference group_uid/source_uid/primary_source_uid through fx.animation.source. Instances bind sentence nodes to sources; layers belong to instances. The sample first-sentence layer fades across the second sentence start.

- Group, source and output identities use UUIDs and persist across save/reopen; runtime row Id never serializes. Copy/paste/import must detect collisions and remap group, source, unit and output references as a complete unit. Broken references open read-only for recovery, not inferred from runtime IDs.
- UTF8 JSON, finite numbers only, integer ms, half-open UTF8 byte spans on the referenced sources[].text, no Unicode normalization. Unit start/end are absolute media ms; keyframe anchors allowed: source.start/source.end (mandatory source_uid), unit.start/unit.end (mandatory source_uid and unit_uid), offset_ms signed integer. Validate grapheme boundaries and referenced units. Unit scopes may overlap hierarchically; peers must be ordered. Preserve source row all fields and unrelated extradata.
- Template snapshot stores executable content/config (not just mutable library ID) and engine/version. base_snapshot uses stable node_id/property_id identities. Instance overrides target these IDs, not JSON positions. Explicit upgrades compare old base, new base and instance overrides. Compatible unchanged properties carry forward. Removed IDs, changed types/units or semantics create pending conflicts requiring keep-old/map-to-new/discard decisions. Old snapshot/output remain until all conflicts are resolved and detached migration validates.
- Reading belongs to explicit text spans. Locks are text/timing/reading; automated realignment must not overwrite locked fields. Provenance records manual/import/whisper with optional confidence; recognizer output is a suggestion.
- Resource paths are relative, traversal forbidden; logical name + SHA256 pins bytes. Missing/mismatched resource blocks regeneration; baked output remains viewable. Font metadata alone cannot guarantee rendering parity. SHA256 and actual script license must be recorded before distribution.
- For pcg32-v1, seed and stream are canonical unsigned decimal strings in [0, 18446744073709551615] and [0, 9223372036854775807], respectively. Use PCG-XSH-RR 64/32: state=0, increment=(stream<<1)|1 modulo 2^64; step once, add seed modulo 2^64, step once. Output uses oldstate, xorshift=((oldstate>>18)^oldstate)>>27 truncated to uint32, rotate right by oldstate>>59; recurrence multiplier=6364136223846793005. No floating-point conversion or implicit overflow of the input. Algorithm/version is mandatory for deterministic random outputs. Freeze iteration order; regeneration compares input hash and renderer/engine dependency versions.
- Deterministic serialization: sorted object keys, stable ordered arrays, compact UTF8; content hashes exclude generation cache fields. Hash exact source, snapshot, overrides, keyframes, units, resource bytes/locks, seed and generation engine version. Source/style/layout/font/engine edits mark dirty; video/timecodes edits invalidate frame-dependent layout/timing. Ordinary playback does not regenerate automatically.
- Version migration is explicit pure vN -> vN+1 on a detached copy; keep original until validation succeeds. Unknown future major schema preserved opaque and read-only; missing required fields fail closed. Unknown auxiliary fields preserved. Export strips authoring metadata but preserves baked visible rows; user must retain source ASS for editing.

## Corpus and compatibility gates

Minimum corpus: Chinese dialogue/punctuation/fullwidth; English contractions/combining marks/emoji ZWJ; Japanese kanji+kana+ruby; each with dialogue and singing timings. Include silence/music-only, long held notes, fast rap, bilingual overlap, non-BMP text, RTL as unsupported explicit case, empty lines/comments, zero/negative/very long durations, overlapping transforms, clip/vector drawings, missing font and font substitution. Use original synthetic text/audio or individually licensed samples; never assume song licenses.

Video matrix: 1920x1080 and 3840x2160; CFR 24000/1001,25,60000/1001 plus VFR timecode fixture. Author in script resolution, verify resampling, frame boundary rounding, seek behavior. VFR uses media timestamps, never nominal-frame-rate multiplication. ASS event and karaoke quantization must be tested separately.

Player matrix: mpv/libass, FFmpeg subtitles filter/libass, VLC, PotPlayer. Record exact application/version, subtitle renderer (PotPlayer can choose different engines), font provider and GPU. Compare image snapshots at start/end/anchor/transition midpoints plus playback/seek; test outlines, blur, alpha, clip, t acceleration, karaoke, ruby, dense layers and 4K performance. All player cells currently NOT RUN; PATH discovery found no mpv/ffmpeg/vlc. Do not equate shared libass lineage with verified pixel parity.

## External adapters

- ASS: import baked rows as opaque fallback first; only supported tag subset becomes editable structured fields, preserve raw originals and report unsupported scope. Never pretend fully flattened effects recover original templates.
- Lua/Templater: reuse bundled runtime and karaskel on detached file; input/output adapter can import generated ASS, snapshot exact script/dependencies/hash. Arbitrary Lua expressions/control flow cannot be losslessly mapped to timeline controls. Trust boundary remains open.
- PyonFX: optional external Python execution via workbench_process, temporary ASS input/output, timeout, output validation and retained diagnostics. Do not add Python dependency to native runtime solely for importing output. Executable availability, Python wheels, fonts and version pinning remain unverified.
- Online license inspection: https://raw.githubusercontent.com/CoffeeStraw/PyonFX/master/LICENSE is LGPL v3; https://raw.githubusercontent.com/TypesettingTools/Aegisub/master/automation/autoload/kara-templater.lua has BSD 3-clause header. Individual effect scripts and assets require separate license inventory; running them proves neither redistribution rights nor visual editability.

## Outcome

PASS: existing metadata/history/save paths and supported tag/Lua baseline regression, conceptual fit of persistent UUID + source comments + owned generated rows. PROPOSED: v1 contract, adapters, corpus and matrix. NOT VERIFIED: new-group roundtrip/restore/generation (not implemented), deterministic new generator, real PyonFX run, cross-player rendering, song alignment, font/resource locks. BLOCKED in this process: gh absent and GitHub API socket denied, so no production tracked edit or commit was attempted. Cached test executable may predate HEAD; this is reuse-path evidence, not a fresh build of 73f63a4.

## Multi-source ownership and editing rules

The full group JSON is attached to the designated primary source Comment, never a dangling registry. Every other source has a fx.animation.source marker; generated Dialogue ownership includes group/output/source/instance/layer IDs. Full original row fields and unrelated extradata must survive restoration.

Deleting the primary while retaining the group must atomically nominate the first surviving source in group order, attach the complete payload there and update every marker before deletion. Deleting a source used by cross-sentence anchors requires explicit dependency repair/removal or whole-group deletion. Deleting the last source removes group outputs and metadata. External edits that bypass this transaction produce recovery-only state: preserve raw rows, disable regeneration, and never guess missing payload or rely on unreferenced extradata surviving CleanExtradata.

Full-group copy/paste remaps group/source/output UUIDs and group-local instance/layer/unit IDs and every reference, rehosts the payload, preserves template node/property IDs and retains seed unless explicitly reseeded. Incomplete imported fragments remain opaque and detached. Partial selection cannot silently regenerate, upgrade, restore, structurally delete or copy a paragraph subset: resolve to the complete owning group and present affected sentences; explicit detach may create ordinary rows or a new validated subgroup only after resolving cross-sentence dependencies. Fixed sentence counts and repeat-unit counts are validated; incomplete trailing repetitions are rejected.

## 中文 S0 摘要

首版合同已支持跨句段落组：sources 数组和稳定 source_uid，区分段落组、句子实例及图层。样本至少两句，第一句图层关键帧引用第二句开始；模板结构包含固定句数及可重复单元。主 JSON 挂在确定主源行，其他源行引用同组；删除主源需先原子迁移挂载，部分选择不能隐式截断依赖。

模板关联更新采用 base_snapshot、稳定 node/property IDs、实例覆盖及待确认三方升级冲突，不采用随意浅合并。命名空间统一 fx.animation.*，不代表产品品牌选择。

33 项通过均是缓存程序对现有标签、Lua、保存及历史路径的回归；不是新动画组真实 roundtrip、跨句生成、歌曲对齐、PyonFX 执行或播放器兼容验收。当前是 v1 候选合同和说明样本，相关生产实现及以上验收仍待后续阶段。

## Candidate validation and ID domains

This remains a candidate format; no format freeze or new production group implementation is complete. Group/source/output IDs are UUIDs. Instance, layer and unit IDs are opaque nonempty group-local strings (i1/l1/u1 are valid examples); references are always resolved within the owning group and IDs are unique per domain. Copying a full group remaps all those domains, including local strings; template node/property IDs remain stable across library revisions. UTF8 spans are byte offsets on the exact source, checked at codepoint boundaries in this probe; full extended-grapheme segmentation remains a production validation requirement, not established by this probe.

validate_contract.py checks current candidate shape, finite numeric values, nonnegative ordered integer times, seed/stream ranges, main-source identity, node/property/layer/source/unit references, UTF8 codepoint boundaries and all output ownership records from the ASS sample. Mutation fixtures must be rejected. This data-only validator does not test the actual application persistence or generator.
