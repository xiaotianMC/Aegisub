from pathlib import Path
import re

root = Path(__file__).parent
source = (root / 'fx-animation-editor-pr.html').read_text(encoding='utf-8')

css = r'''
/* Layout and hierarchy observed in the user's running After Effects 2022. */
body.ae{--bg:#161616;--surface:#232323;--surface2:#292929;--surface3:#343434;--hover:#3c3c3c;--border:#161616;--text:#b4b4b4;--strong:#d1d1d1;--muted:#929292;--dim:#717171;--accent:#459ff0;--accent-bg:#30495e;--input:#191919;font:11px/1.45 "Segoe UI","Microsoft YaHei UI",sans-serif;background:#171717}
.ae .app{grid-template-rows:25px 32px minmax(0,1fr) 18px;min-height:800px;height:100dvh;gap:0;max-width:none}.ae .topbar{height:25px;background:#1b1b1b;padding:0 10px;gap:22px}.ae .topbar .brand{font-size:10px;gap:6px}.ae .topbar .brand .logo{width:17px;height:17px;font-size:9px;border-radius:2px;color:#dbd7fc;background:#353357}.ae .topnav{gap:19px;font-size:10px}.ae .topbar .prototype{font-size:8px;color:#737373}.ae #themeButton{display:none}.ae .project-name{font-size:9px;color:#848484}.ae .project-name .dot{background:#6c94b1}.ae-toolbar{height:32px;display:flex;align-items:center;gap:12px;padding:0 11px;background:#252525;border-bottom:2px solid #141414;overflow:hidden}.ae-toolbar-tools{display:flex;align-items:center;gap:11px;flex:none}.ae-toolbar .stage-tools{position:static;flex-direction:row;gap:9px;transform:none;background:none;padding:0}.ae-toolbar .stage-tools .iconbtn{height:23px;width:21px}.ae-toolbar .stage-tools .iconbtn.active{color:#4ba6ef;background:#181818}.ae-toolbar .stage-tools .iconbtn svg{width:17px;height:17px}.ae-toolbar .pr-tool-letter{width:21px;height:23px;font-size:18px;padding:0}.ae-toolbar .pr-tool-letter.active{background:#171717;color:#4ba6ef}.ae-toolbar .ae-tools-sep{height:17px;width:1px;background:#121212;margin:0 3px}.ae-toolbar .ae-tool-option{display:flex;align-items:center;gap:5px;font-size:10px;color:#8c8c8c;white-space:nowrap}.ae-toolbar input[type=checkbox]{accent-color:#6a6a6a;width:12px;height:12px;margin:0}.ae-workspaces{margin-left:auto;display:flex;gap:23px;align-items:center;height:100%}.ae-workspaces button{height:28px;padding:0;color:#919191;font-size:11px;white-space:nowrap}.ae-workspaces button.active{color:#4b9ad7}.ae-workspace-menu{font-size:14px;color:#777}.ae-top-search{height:20px;width:145px;border:1px solid #393939;background:#171717;display:flex;align-items:center;gap:5px;padding:0 6px;margin-left:12px;color:#747474}.ae-top-search svg{width:11px;height:11px}.ae-top-search input{border:0;background:none;width:100%;color:#999;outline:0;font-size:10px;min-width:0}
.ae .workspace{grid-template-columns:minmax(260px,17fr) minmax(500px,71fr) minmax(225px,12fr);grid-template-rows:minmax(390px,1.72fr) minmax(300px,1fr);grid-template-areas:"left preview right" "timeline timeline timeline";gap:3px;padding:1px 2px 0;background:#151515;min-height:0}.ae .workspace>.panel{outline:none;border:1px solid #151515;background:#232323;border-radius:0}.ae .workspace>.panel:focus-within{outline:1px solid #507b9b;outline-offset:-1px}.ae .pr-toolstrip,.ae .pr-meter{display:none}.ae .pr-project{grid-area:left;min-width:0;display:flex}.ae .inspector{grid-area:left;display:none;min-width:0}.ae .workspace[data-left="effects"] .pr-project{display:none}.ae .workspace[data-left="effects"] .inspector{display:flex}.ae-left-root-tabs{height:30px;min-height:30px;display:flex;align-items:stretch;gap:22px;padding:0 9px;border-bottom:1px solid #191919}.ae-left-root-tabs button{padding:0;color:#8e8e8e;font-size:11px;position:relative;white-space:nowrap}.ae-left-root-tabs button.active{color:#c6c6c6}.ae-left-root-tabs button.active:after{content:"";position:absolute;height:1px;background:#b8b8b8;left:0;right:0;bottom:4px}.ae-left-root-tabs .ae-tabs-menu{margin-left:auto;font-size:12px;color:#858585}.ae .pr-project>.sectionbar{display:none}.ae .pr-project-path{display:none}.ae-project-metadata{display:flex;gap:9px;height:106px;min-height:106px;padding:10px 8px;color:#a5a5a5;font-size:10px;line-height:1.45}.ae-project-thumb{width:108px;height:64px;border:1px solid #111;background:linear-gradient(#354b64 0%,#977f88 49%,#405d71 50%,#162b3f 100%);position:relative;flex:none;overflow:hidden}.ae-project-thumb:before{content:"";position:absolute;inset:0;background:#23394b;clip-path:polygon(0 100%,0 64%,20% 51%,37% 71%,58% 34%,83% 73%,100% 61%,100% 100%)}.ae-project-thumb:after{content:"星光练习曲";position:absolute;left:0;right:0;top:43px;text-align:center;color:#d7e3ec;font-size:9px;letter-spacing:1px}.ae-project-metadata b{font-size:10px;color:#bcbcbc;display:block;font-weight:600}.ae-project-metadata .ae-meta-sub{font-size:9px;color:#9b9b9b}.ae .pr-project-search{padding:0 7px 7px;gap:5px}.ae .pr-project-search .searchbox{height:20px;padding:1px 4px;border-color:#393939;background:#181818}.ae .pr-project-search .pr-item-count{display:none}.ae-project-columns{height:20px;min-height:20px;display:flex;align-items:center;padding:0 10px;color:#929292;font-size:9px;border-top:1px solid #343434;border-bottom:1px solid #121212;background:#292929}.ae-project-columns .type{margin-left:auto}.ae-project-columns .sort{color:#3da3e8;margin-right:38px}.ae-project-assets{padding-top:2px;min-height:0;flex:1;overflow:auto;scrollbar-width:thin;scrollbar-color:#4b4b4b #222}.ae-asset-row{display:flex;align-items:center;gap:7px;height:22px;padding:0 10px;font-size:10px;color:#aaa;width:100%;text-align:left;justify-content:flex-start}.ae-asset-row:hover{background:#303030}.ae-asset-row.active{background:#686868;color:#e1e1e1}.ae-asset-row .ae-asset-type{margin-left:auto;font-size:8px;color:#858585}.ae-asset-row .ae-asset-icon{display:flex;align-items:center;justify-content:center;width:12px;height:12px;border:1px solid #a89c64;background:#645f43;font-size:8px;line-height:1;color:#c8c4a4}.ae-asset-row.audio .ae-asset-icon{background:#354f4c;border-color:#829a90;color:#b5c2bc}.ae-asset-row.folder .ae-asset-icon{background:#555;border-color:#999;color:#ccc}.ae .project-lines{display:flex;flex-direction:column;gap:0;padding:0;flex:none;overflow:visible;min-height:0}.ae .project-lines header{display:none}.ae .cue,.ae .project-lines.list-view .cue{height:22px;min-height:22px;padding:0 9px 0 26px;display:flex;flex-direction:row;align-items:center;gap:6px;background:none;border:0;color:#aaa;overflow:hidden}.ae .cue:before{content:"T";display:flex;align-items:center;justify-content:center;font:8px Georgia,serif;width:11px;height:11px;border:1px solid #aea67e;color:#d5d0a6;flex:none;background:#625e3c}.ae .cue .pr-media-thumb{display:none}.ae .cue .cue-text,.ae .project-lines.list-view .cue .cue-text{padding:0;margin:0;font-size:9px;flex:1;color:inherit;line-height:20px}.ae .cue .cue-time{position:static;color:#7b7b7b;font-size:8px}.ae .cue.selected{background:#555;color:#e0e0e0}.ae .cue:hover{background:#3b3b3b}.ae .pr-project-foot{height:23px;min-height:23px;border-top:1px solid #161616;padding:0 5px;gap:8px}.ae .pr-project-foot input,.ae #projectList,.ae #projectGrid{display:none}.ae .pr-project-foot:before{content:"▱   ▣   ▤   ▧";letter-spacing:4px;color:#959595;font-size:12px}.ae .pr-project-foot .tag{font-size:8px;border:1px solid #444;background:#202020;padding:0 5px;color:#aaa}
.ae .inspector>.sectionbar{height:27px;min-height:27px;padding:0 8px;background:#252525;border-bottom:1px solid #151515}.ae .inspector>.sectionbar .pr-source-tab{display:none}.ae .inspector>.sectionbar .tabs{height:27px;gap:20px}.ae .inspector>.sectionbar .tab{font-size:10px}.ae .inspector-body{scrollbar-width:thin}.ae .pr-controls-split{display:block;height:100%}.ae .pr-controls-left{border:0;height:100%;overflow:auto}.ae .pr-fx-timeline{display:none}.ae .pr-fx-row{grid-template-columns:9px 16px minmax(70px,1fr) minmax(88px,1fr) 14px;font-size:10px;padding:0 4px;min-height:23px}.ae .pr-fx-row .field input{width:43px;font-size:10px}.ae .pr-fx-row .value-pair{gap:2px}.ae .pr-fx-row select{width:92px;font-size:9px}.ae .pr-fx-row input[type=range]{width:52px}.ae .pr-fx-row .color-hex{font-size:8px}.ae .pr-clip-header{height:25px}.ae .pr-clip-header .pr-source-label{font-size:8px}.ae .pr-clip-header #effectTitle{font-size:10px}.ae .pr-group-title{font-size:10px;height:24px;background:#262626;border-bottom:1px solid #191919}.ae .pr-fx-row{border-bottom:1px solid #2b2b2b}.ae .inspector-foot{min-height:24px;height:24px;padding:1px 4px;gap:4px}.ae .inspector-foot .btn{font-size:8px;padding:2px 4px}.ae .inspector-foot .pr-fx-timecode{font-size:8px}.ae .inspector #keyframePanel,.ae .inspector #scriptPanel{padding:0}.ae .inspector .object-heading h2{font-size:12px}.ae .pr-advanced .pr-curve-wrap{padding:6px 8px}.ae .curve-graph{height:82px}.ae .inspector .script-editor{font-size:9px;height:250px;line-height:1.8}.ae .pr-stopwatch.active{color:#52a8ec}.ae .pr-stopwatch{color:#9b9b9b}
.ae .preview-panel{grid-area:preview;min-width:0}.ae .canvas-bar{height:30px;min-height:30px;padding:0 9px;gap:18px;background:#232323;border-bottom:1px solid #191919}.ae .canvas-bar .project-size{display:none}.ae-comp-tab{height:29px;display:flex;align-items:center;gap:8px;position:relative;font-size:11px;color:#bdbdbd}.ae-comp-tab.active:after{content:"";position:absolute;left:0;right:0;bottom:4px;height:1px;background:#b9b9b9}.ae-comp-tab .ae-comp-square{width:9px;height:9px;background:#a2956f;border:1px solid #bbb28e}.ae-comp-tab.layer{color:#8b8b8b}.ae-comp-tab.layer .ae-comp-square{background:#8baea6;border-color:#aec8bf}.ae .canvas-bar .scene-name{display:none}.ae-comp-breadcrumb{height:24px;min-height:24px;display:flex;align-items:center;gap:8px;padding:0 15px;background:#1d1d1d;font-size:10px;color:#7d7d7d}.ae-comp-breadcrumb button{font-size:10px;padding:1px 10px;background:#282828;border:1px solid #171717;color:#5aace8}.ae .stage-well{background:#1d1d1d;padding:2px 18px 3px;min-height:0}.ae .pr-program-ruler-x,.ae .pr-program-ruler-y{display:none}.ae .stage{height:100%;width:100%;min-height:0}.ae .scene{overflow:hidden;background:transparent}.ae #safeGuides{opacity:.12}.ae .stage-note{display:none}.ae .transport{height:28px;min-height:28px;padding:2px 8px;background:#232323;border-top:1px solid #151515;display:block}.ae .pr-program-range{display:none}.ae .pr-transport-buttons{display:none}.ae .pr-monitor-settings{height:23px;width:100%;display:flex;align-items:center;gap:10px}.ae .pr-monitor-settings select{font-size:10px;padding:0 6px;height:19px;background:#202020;border-color:#393939;color:#999}.ae .pr-monitor-settings .bg-options{margin-left:0}.ae .pr-monitor-settings .bg-options button{padding:2px 3px}.ae .pr-monitor-settings .bg-options button>span:not(.solid-swatch):not(.checker-swatch){display:none}.ae .pr-monitor-settings .bg-options svg{height:13px;width:13px}.ae .pr-monitor-settings .timecode{order:8;min-width:0;font:10px Consolas,monospace;color:#9f9f9f;border:1px solid #393939;padding:1px 6px}.ae .pr-monitor-settings .time-total{display:none}.ae .pr-monitor-settings>.segmented:last-of-type{order:3}.ae .pr-monitor-settings>.pr-monitor-fit{order:0}.ae .pr-monitor-settings>.bg-options{order:4}.ae .pr-monitor-settings #timecode{margin-left:4px}.ae .pr-monitor-settings:after{content:"◉  +0.0   ▣";font-size:11px;letter-spacing:4px;color:#a1a1a1;order:7}.ae .transport .segmented button{font-size:9px;padding:1px 5px;color:#9e9e9e}.ae .transport .segmented button.active{background:#2a2a2a;color:#d1d1d1}
.ae .library{grid-area:right;width:auto;display:flex;flex-direction:column;overflow-y:auto;scrollbar-width:thin;scrollbar-color:#474747 #222;background:#242424;max-height:none;position:static}.ae-stack{border-bottom:2px solid #161616;flex:none;background:#242424;min-width:0}.ae-stack>summary{height:29px;min-height:29px;display:flex;align-items:center;justify-content:space-between;list-style:none;font-size:11px;color:#949494;padding:0 10px;cursor:pointer}.ae-stack>summary:after{content:"≡";font-size:11px;color:#747474}.ae-stack[open]>summary{color:#b8b8b8}.ae-stack>summary:hover{background:#2c2c2c}.ae-stack-content{padding:4px 9px 10px}.ae-info-line{font-size:9px;color:#888;display:flex;justify-content:space-between;line-height:1.9}.ae-preview-controls{display:flex;align-items:center;justify-content:center;gap:10px;height:29px}.ae-preview-controls .play,.ae-preview-controls .iconbtn{height:22px;width:22px;border-radius:0;background:none;padding:0;color:#a8a8a8}.ae-preview-controls .play svg,.ae-preview-controls .iconbtn svg{width:13px;height:13px}.ae-preview-controls .iconbtn.active{color:#499fd8}.ae-preview-settings{font-size:9px;color:#888;display:flex;justify-content:space-between;padding:4px 0 0}.ae-preview-settings select{font-size:9px;color:#aaa;background:#202020;border:1px solid #393939}.ae .library .library-search{padding:2px 8px 5px}.ae .library .searchbox{height:20px;background:#191919}.ae .library .pr-source-tabs{height:23px;padding:0 8px;gap:17px}.ae .library .pr-source-tabs .tab{font-size:9px}.ae .library .filters{margin:1px 8px;flex-direction:column;gap:0}.ae .library .filter{font-size:10px;min-height:21px;padding:2px 0;border-bottom:1px solid #2b2b2b}.ae .library .filter:not([data-category="全部"]){padding-left:12px}.ae .library .filter.active{background:#3b3b3b;color:#c4c4c4}.ae .library .filter svg{width:12px;height:12px}.ae .library .library-meta{height:17px;padding:1px 10px 1px 31px;font-size:8px}.ae .library .preset-grid{max-height:166px;min-height:24px;padding:0 8px 4px 23px;display:flex;flex-direction:column;gap:0;flex:none;background:#242424}.ae .library .preset{height:21px;min-height:21px;padding:0 4px;border:0;display:flex;align-items:center;background:none;border-radius:0}.ae .library .preset:hover{background:#333}.ae .library .preset.selected{background:#424242}.ae .library .preset-info b{font-size:10px;line-height:21px;color:#a7a7a7}.ae .library .preset-info small{display:none}.ae .library .preset:before{width:11px;height:11px;font-size:8px;margin-right:7px;color:#aaa;border-color:#929292}.ae .library .pr-extra-folder,.ae .library .pr-library-bottom,.ae .library .library-foot{display:none}.ae-template-actions{height:27px;display:flex;align-items:center;justify-content:flex-end;gap:4px;padding:1px 8px 4px}.ae-template-actions button{font-size:9px;padding:2px 6px;background:#2e2e2e;border:1px solid #404040;color:#aaa;border-radius:0}.ae-template-actions button:last-child{color:#68afe4}.ae-character-top{display:flex;gap:7px;align-items:flex-start}.ae-character-fonts{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.ae-character-fonts select{height:19px;background:#202020;color:#aaa;border:1px solid #3e3e3e;border-radius:0;font-size:10px;width:100%;min-width:0}.ae-character-color{position:relative;height:42px;width:44px;flex:none}.ae-character-color input[type=color]{position:absolute;right:4px;top:0;width:27px;height:27px;padding:0;border:1px solid #b0b0b0;background:#fff;cursor:pointer}.ae-character-color:after{content:"";position:absolute;left:8px;top:20px;width:25px;height:19px;border:2px solid #aaa;background:linear-gradient(135deg,#252525 46%,#cc5d5d 47% 53%,#252525 54%);pointer-events:none}.ae-character-values{display:grid;grid-template-columns:1fr 1fr;gap:6px 9px;padding-top:7px}.ae-character-value{display:flex;align-items:center;gap:5px;color:#999;font-size:10px;min-width:0}.ae-character-value b{font:16px Georgia,serif;font-weight:400;color:#b8b8b8;min-width:20px}.ae-character-value input{width:36px;min-width:0;border:0;background:none;color:#52a3de;font:10px "Segoe UI",sans-serif;appearance:textfield;padding:0}.ae-character-value input::-webkit-inner-spin-button{appearance:none}.ae-character-value small{font-size:8px;color:#777}.ae-type-buttons{display:flex;justify-content:space-between;gap:2px;padding-top:9px}.ae-type-buttons button{font-family:Georgia,serif;font-size:13px;padding:0 3px;color:#b3b3b3;height:18px}.ae-type-buttons button.active{background:#414141;color:#6db7ed}.ae-align-buttons{display:flex;gap:8px;justify-content:space-between}.ae-align-buttons button{padding:0;width:22px;height:20px;color:#999;font-size:14px}.ae-paragraph-buttons{display:flex;gap:9px}.ae-paragraph-buttons button{height:21px;width:23px;color:#aaa;font-size:15px}.ae-paragraph-buttons button.active{color:#59a7e0;background:#353535}.ae-right-small{font-size:9px;color:#888;line-height:1.8}.ae-audio-meter{height:8px;margin:5px 0;background:linear-gradient(90deg,#689151 55%,#b9ab51 76%,#bf6657);opacity:.7}.ae-stack .ae-stack-content .btn{font-size:9px}
.ae .timeline{grid-area:timeline;overflow:hidden;background:#292929}.ae .timeline-toolbar{height:58px;min-height:58px;padding:25px 9px 0;gap:12px;align-items:center;border-bottom:1px solid #161616}.ae .timeline-toolbar:before{content:"▣  副歌_03   ≡";font-size:11px;top:5px;left:10px;color:#b2b2b2}.ae .timeline-toolbar .pr-sequence-time{font-size:13px;font-weight:550;min-width:102px;color:#47a2df;line-height:1.2}.ae .timeline-toolbar .pr-sequence-time:after{content:"23.976 fps";display:block;color:#53778f;font:8px Consolas,monospace;margin-top:1px}.ae .timeline-toolbar #scopeButton{display:none}.ae .timeline-toolbar .tiny-sep{display:none}.ae-timeline-search{width:155px;height:21px;display:flex;align-items:center;gap:5px;padding:2px 6px;background:#202020;border:1px solid #3d3d3d;color:#888}.ae-timeline-search svg{width:11px;height:11px}.ae-timeline-search input{width:100%;border:0;background:none;outline:none;font-size:10px;color:#aaa;min-width:0}.ae .timeline-toolbar .iconbtn{height:22px;width:23px}.ae .timeline-toolbar .iconbtn.active{background:#1d1d1d;color:#4da7eb}.ae .timeline-toolbar #timelineEarlier,.ae .timeline-toolbar #timelineLater{display:none}.ae .timeline-toolbar #alignButton{font-size:9px;color:#aaa}.ae-timeline-panel-actions{display:flex;align-items:center;gap:7px;margin-left:auto}.ae-timeline-panel-actions button{font-size:9px;color:#a0a0a0;padding:2px 6px}.ae-timeline-panel-actions button.active{background:#343434;color:#57a5dd}.ae .timeline-body{--label-width:540px;background:#2c2c2c;position:relative;scrollbar-width:thin;scrollbar-color:#555 #262626}.ae .ruler-row .track-label{height:24px;background:#303030;border:0;border-right:1px solid #171717;padding:0;font-size:9px;color:#aaa}.ae .ruler{height:24px;background-color:#303030;border-bottom:1px solid #64a943;background-position:left bottom;background-image:repeating-linear-gradient(90deg,#999 0 1px,transparent 1px 8px)}.ae .ruler .tick{font-size:9px;padding-left:4px;color:#aaa;line-height:18px}.ae .playhead{background:#469ed9;z-index:12}.ae .playhead:before{top:0;background:#379fe8;height:11px;width:10px;left:-5px;clip-path:polygon(0 0,100% 0,100% 60%,50% 100%,0 60%)}.ae .track-label,.ae .track-label.child,.ae .track-label.grandchild{height:23px;padding:0;background:#292929;color:#b3b3b3;font-size:10px;border-right:2px solid #171717;border-bottom:1px solid #343434;gap:0;min-width:0}.ae .track-area{height:23px;border-bottom:1px solid #303030;background-color:#333;background-image:linear-gradient(90deg,#242424 1px,transparent 1px);background-size:12.5% 100%;cursor:crosshair}.ae .track-row:hover .track-label{background:#343434}.ae .track-row.selected .track-label{background:#3c4850;color:#cee4f4}.ae .track-row.selected .track-area{background-color:#353535}.ae .track-label .pr-track-target{display:none}.ae .track-label .track-dot,.ae .track-label .chevron{display:none}.ae-layer-info{display:grid;grid-template-columns:65px 12px 19px minmax(50px,1fr) 48px 29px 103px;gap:4px;align-items:center;width:100%;min-width:0;height:22px;padding-right:6px}.ae-layer-info.header{font-size:8px;color:#969696;line-height:23px;height:23px}.ae-layer-info.header .ae-layer-name{font-size:9px;color:#aaa}.ae-switches{display:flex;align-items:center;gap:2px;padding-left:4px;height:20px}.ae-switches button{width:12px;height:17px;padding:0;color:#a0a0a0;font-size:10px;flex:none}.ae-switches button svg{height:11px;width:11px}.ae-switches button[data-on="false"]{opacity:.3}.ae-switches button.ae-locked{color:#4ba4e8}.ae-label-chip{width:12px;height:13px;background:var(--layer-color,#ac8c8c);border:1px solid #9e9e9e88}.ae-layer-index{color:#a6a6a6;font:9px Consolas,monospace;text-align:center}.ae-layer-name{display:flex;align-items:center;gap:6px;min-width:0;font-size:10px;color:#c2c2c2;line-height:20px;padding:0 3px}.ae-layer-name .track-name{font-size:10px;color:inherit;min-width:0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;line-height:20px}.ae-layer-name .ae-kind{font:11px Georgia,serif;min-width:11px;text-align:center;color:var(--layer-color,#c4aaaa);flex:none}.ae-layer-name .ae-expander{font:12px "Segoe UI",sans-serif;color:#999;min-width:9px;width:9px;height:18px;padding:0}.ae-layer-row.root-selected .ae-layer-name{background:#7e7e7e;color:#eee}.ae-layer-row.root-selected .ae-layer-name .track-name{color:#eee}.ae-layer-mode{font-size:9px;color:#999;text-align:left}.ae-switch-more{font-size:10px;color:#858585;white-space:nowrap}.ae-parent{font-size:9px;color:#a0a0a0;display:flex;align-items:center;gap:5px;min-width:0}.ae-parent select{min-width:0;width:77px;border:0;background:transparent;color:#aaa;font-size:9px;padding:0}.ae-parent .pickwhip{font-size:17px;color:#888;line-height:18px}.ae .ae-layer-row .track-bar{height:17px;top:3px;left:0;width:95%;background:var(--layer-color,#ae8d8d);outline:none;border-top:1px solid color-mix(in srgb,var(--layer-color,#ae8d8d) 70%,#fff);border-bottom:1px solid #12121288;color:#242424;font-size:8px;align-items:center;padding:0 5px;border-radius:0}.ae .track-row[data-track="source"] .track-label,.ae .track-row[data-track="source"] .track-area{height:23px;background-color:#303030}.ae .track-row[data-track="source"] .track-bar{height:17px;top:3px;background:#b18b8b;color:#251a1a;left:0;width:95%}.ae .track-row[data-track="source"] .track-label .track-name{font-size:10px}.ae .ae-property-row .track-bar{display:none}.ae .ae-property-row .track-label{background:#292929}.ae-property-info{display:grid;grid-template-columns:10px 16px minmax(65px,1fr) minmax(115px,1.3fr) 28px;gap:4px;align-items:center;width:100%;padding-left:99px;padding-right:109px;height:22px;min-width:0}.ae-property-info .track-name{font-size:10px!important;color:#a9a9a9!important;font-weight:400}.ae-chrono{height:17px;width:15px;padding:0;position:relative;color:#999;display:grid;place-items:center}.ae-chrono:before{content:"";width:9px;height:10px;border:1px solid currentColor;border-radius:50%;background:linear-gradient(90deg,transparent 43%,currentColor 44% 56%,transparent 57%) center 1px/100% 4px no-repeat}.ae-chrono:after{content:"";position:absolute;width:4px;height:1px;background:currentColor;top:1px}.ae-chrono.active{color:#4b9fda}.ae-property-values{display:flex;align-items:center;gap:3px;white-space:nowrap;min-width:0}.ae-property-values input{width:43px;min-width:0;border:0;background:none;color:#4ba0df;font:10px "Segoe UI",sans-serif;padding:0;appearance:textfield}.ae-property-values input::-webkit-inner-spin-button{appearance:none}.ae-property-values input:focus{outline:1px solid #4e7f9b;background:#1c1c1c}.ae-property-values input:disabled{color:#747474}.ae-property-values span{color:#777;font-size:9px}.ae-property-values .ae-comma{font-size:9px;color:#4484aa}.ae-property-values .ae-unit{color:#6f9bb8}.ae-expression{font:16px Georgia,serif;color:#777;text-align:center;cursor:pointer}.ae-group-info{height:22px;display:flex;align-items:center;gap:8px;padding-left:82px;font-size:10px;color:#a5a5a5;width:100%;padding-right:110px}.ae-group-info button{font-size:10px;padding:0;color:#999}.ae-group-info .reset{margin-left:auto;font-size:9px;color:#52a2dc}.ae .ae-transform-heading .track-area{background:#2e2e2e}.ae .diamond{top:8px;width:6px;height:6px;border:0;background:#b4b4b4;z-index:4}.ae .diamond.selected{outline:none;background:#43a2e7}.ae .ae-property-row .track-area{background-color:#333}.ae .ae-property-row:nth-of-type(even) .track-area{background-color:#303030}.ae .track-row[data-track="paragraph"]{display:none}.ae .track-row[data-track="words"]{display:none}.ae .timeline.show-words .track-row[data-track="words"]{display:grid}.ae .track-row[data-track="words"] .track-label,.ae .track-row[data-track="words"] .track-area{height:24px}.ae .track-row[data-track="words"] .track-label{padding-left:95px}.ae .track-row[data-track="words"] .track-name{font-size:10px}.ae .syllables{height:18px;top:3px}.ae .syllable{font-size:9px;background:#6a6172}.ae .syllable.lit{background:#8b8097}.ae .pr-empty-audio{display:none}.ae .wave-row .track-label{height:25px;padding:0;border-bottom:1px solid #343434}.ae .wave-area{height:25px;background:#33483f;border:0}.ae .wave-area svg{background:#465e51;opacity:.7}.ae .wave-area svg rect{fill:#a5b4a8}.ae .wave-row .pr-track-target,.ae .wave-row .tag{display:none}.ae .timeline-footer{height:20px;min-height:20px;background:#232323;border-top:1px solid #151515;padding:0 8px;gap:12px;font-size:8px}.ae .timeline-footer .key{display:none}.ae .timeline-footer .range{font-size:8px}.ae .timeline-toolbar .zoom-range{width:57px}.ae .timeline-toolbar #zoomValue{font-size:8px}.ae .ae-graph-region{display:none;position:absolute;left:var(--label-width);right:0;top:24px;bottom:0;z-index:7;background:#303030;overflow:hidden}.ae .ae-graph-svg{height:100%;width:100%;display:block;touch-action:none}.ae .ae-graph-svg .ae-graph-handle{cursor:grab}.ae .ae-graph-tools{height:23px;position:absolute;left:5px;right:5px;bottom:0;display:flex;align-items:center;gap:10px;background:#282828dc;padding:0 7px;color:#999;font-size:9px}.ae .ae-graph-tools select{font-size:9px;border:1px solid #414141;background:#242424;color:#a4a4a4;padding:0 3px}.ae .ae-graph-tools button{height:18px;font-size:10px;color:#a3a3a3;padding:0 4px}.ae .ae-graph-tools .ae-graph-readout{margin-left:auto;font:9px Consolas,monospace;color:#c29075}.ae .timeline.graph-mode .ae-graph-region{display:block}.ae .timeline.graph-mode .track-area,.ae .timeline.graph-mode .wave-area{visibility:hidden}.ae .timeline.graph-mode .playhead{left:calc(var(--label-width) + (100% - var(--label-width))*var(--ae-graph-progress,.5))!important}.ae .timeline.graph-mode .ruler{background-color:#303030}.ae .timeline[data-property-filter="position"] .ae-property-row:not([data-property="position"]),.ae .timeline[data-property-filter="scale"] .ae-property-row:not([data-property="scale"]),.ae .timeline[data-property-filter="rotation"] .ae-property-row:not([data-property="rotation"]),.ae .timeline[data-property-filter="opacity"] .ae-property-row:not([data-property="opacity"]){display:none}.ae .timeline.transform-collapsed .ae-property-row{display:none}.ae .timeline.graph-mode .timeline-body{overflow-y:hidden}.ae .statusbar{height:18px;background:#1a1a1a;font-size:8px;color:#777}.ae .statusbar .hide-small{display:none}.ae .toast{font-size:11px;border-radius:2px}.ae .modal-header h2{font-size:14px}.ae .btn.primary{background:#365d7c;color:#d5e5ef;border-color:#4e738d}
@media(max-width:1700px){.ae .timeline-body{--label-width:455px}.ae .ae-property-info{padding-left:85px;padding-right:85px;grid-template-columns:9px 15px minmax(62px,1fr) minmax(110px,1.2fr) 22px}.ae .ae-group-info{padding-left:70px;padding-right:84px}.ae .ae-layer-info{grid-template-columns:58px 11px 17px minmax(50px,1fr) 42px 24px 85px;gap:3px}.ae .ae-parent select{width:64px}.ae .ae-switches{gap:1px}.ae .ae-layer-name .track-name{font-size:9px}.ae-workspaces{gap:18px}.ae-top-search{width:126px}.ae .ae-property-values input{width:40px}}
@media(max-width:1400px){.ae .workspace{grid-template-columns:minmax(245px,18fr) minmax(430px,65fr) minmax(225px,17fr)}.ae .timeline-body{--label-width:370px}.ae .ae-layer-mode,.ae .ae-switch-more{display:none}.ae .ae-layer-info{grid-template-columns:55px 11px 17px minmax(50px,1fr) 79px;gap:3px}.ae .ae-parent select{width:60px}.ae .ae-property-info{padding-left:72px;padding-right:35px;grid-template-columns:9px 15px minmax(54px,1fr) minmax(111px,1.2fr) 19px}.ae .ae-group-info{padding-left:60px;padding-right:34px}.ae-toolbar{gap:8px}.ae-workspaces{gap:13px}.ae-top-search{width:112px;margin-left:4px}.ae-toolbar .ae-tool-option{display:none}.ae .ae-layer-name .track-name{font-size:9px}.ae .pr-fx-row{font-size:9px;grid-template-columns:9px 15px minmax(68px,1fr) minmax(86px,1fr) 13px}.ae .pr-fx-row .field input{font-size:9px}}
@media(max-width:1100px){.ae .workspace{grid-template-columns:minmax(230px,23fr) minmax(350px,55fr) minmax(208px,22fr);grid-template-rows:minmax(370px,1.6fr) minmax(320px,1fr)}.ae .timeline-body{--label-width:315px}.ae .ae-layer-info{grid-template-columns:52px 10px 16px minmax(48px,1fr) 64px;gap:2px}.ae .ae-parent select{width:47px}.ae .ae-parent .pickwhip{font-size:13px}.ae .ae-property-info{padding-left:58px;padding-right:8px;grid-template-columns:9px 14px minmax(52px,1fr) minmax(106px,1.2fr) 18px;gap:2px}.ae .ae-group-info{padding-left:48px;padding-right:10px}.ae .ae-property-values input{font-size:9px;width:37px}.ae .ae-property-info .track-name{font-size:9px!important}.ae-workspaces{gap:11px}.ae-workspaces button{font-size:10px}.ae-top-search{display:none}.ae-toolbar .stage-tools{gap:6px}.ae .topnav{gap:15px}.ae .library .filters{margin-left:5px;margin-right:5px}.ae .canvas-bar{gap:12px}.ae-comp-tab{font-size:10px}.ae .pr-monitor-settings{gap:7px}}
@media(max-width:900px){.ae .app{height:auto;min-height:100dvh;grid-template-rows:25px 32px auto 20px}.ae .workspace{grid-template-columns:minmax(220px,30fr) minmax(350px,70fr);grid-template-rows:420px 380px auto;grid-template-areas:"left preview" "timeline timeline" "right right"}.ae .library{max-height:none;display:grid;grid-template-columns:1fr 1fr;align-items:start;overflow:visible}.ae .library .preset-grid{max-height:180px}.ae .timeline-body{--label-width:300px}.ae-workspaces{gap:9px}.ae-workspaces button{font-size:9px}.ae-toolbar-tools{gap:6px}.ae .topnav{display:flex}.ae .project-name{display:none}.ae .ae-stack{min-width:0}.ae .timeline-toolbar{gap:8px}.ae-timeline-search{width:120px}.ae .canvas-bar .ae-comp-tab.layer{display:none}}
@media(max-width:620px){.ae .workspace{grid-template-columns:minmax(0,1fr);grid-template-rows:360px 400px 330px auto;grid-template-areas:"preview" "timeline" "left" "right"}.ae .timeline-body{--label-width:213px}.ae .ae-parent{display:none}.ae .ae-layer-info{grid-template-columns:43px 9px 14px minmax(40px,1fr);gap:2px}.ae .ae-switches{padding-left:1px;gap:0}.ae .ae-switches button{width:10px;height:17px}.ae .ae-switches button svg{width:9px}.ae .ae-layer-name .track-name{font-size:8px}.ae .ae-layer-name{gap:3px;padding:0}.ae .ae-property-info{padding-left:23px;padding-right:2px;grid-template-columns:8px 13px minmax(47px,1fr) 91px 15px;gap:1px}.ae .ae-property-values{gap:0}.ae .ae-property-values input{width:33px;font-size:9px}.ae .ae-property-info .track-name{font-size:8px!important}.ae .ae-group-info{padding-left:17px;padding-right:6px;font-size:9px}.ae .timeline-toolbar .pr-sequence-time{font-size:11px;min-width:91px}.ae .timeline-toolbar{gap:5px}.ae-timeline-search{display:none}.ae .timeline-toolbar .spacer{min-width:0}.ae .timeline-toolbar .zoom-range{width:30px}.ae-timeline-panel-actions button{font-size:8px;padding:2px 3px}.ae .timeline-toolbar #alignButton{display:none}.ae .timeline-toolbar .iconbtn{width:18px}.ae-workspaces{gap:9px}.ae-workspaces button:nth-last-child(-n+2){display:none}.ae-toolbar .stage-tools{gap:3px}.ae-toolbar-tools{gap:3px}.ae-toolbar .stage-tools .iconbtn{width:18px}.ae-toolbar .pr-tool-letter{width:18px}.ae-toolbar{padding:0 7px;gap:5px}.ae .topnav{gap:13px}.ae .topnav button:nth-child(n+5){display:none}.ae .brand>span{display:none}.ae .library{display:block}.ae .library .preset-grid{max-height:190px}.ae .pr-project{max-height:330px}.ae .pr-project .project-lines{grid-template-columns:none}.ae .cue .cue-text{font-size:10px}.ae .pr-project-search .pr-item-count{display:none!important}.ae .ae-graph-tools{gap:4px;padding:0 3px;font-size:8px}.ae .ae-graph-tools .ae-graph-readout{display:none}.ae .ae-graph-tools select{font-size:8px;max-width:90px}.ae .ruler .tick{font-size:7px}.ae .timeline-footer{gap:5px;font-size:7px}.ae .timeline-footer .range{font-size:7px}.ae .timeline-toolbar #timelineAdd{display:none}.ae .statusbar .right{gap:8px}}
'''

source = source.replace('<body>', '<body class="ae">', 1)
source = source.replace('</style>', css + '\n</style>', 1)
source = source.replace('PR 风格', 'AE 风格')
source = source.replace('<button data-menu="字幕">字幕</button>', '<button data-menu="合成">合成</button><button data-menu="图层">图层</button><button data-menu="效果">效果</button>', 1)
source = source.replace('<main class="workspace">', '<main class="workspace" data-left="project">', 1)

toolbar = '''<div class="ae-toolbar"><div class="ae-toolbar-tools" id="aeToolsSlot"></div><span class="ae-tools-sep"></span><label class="ae-tool-option"><input type="checkbox" id="aeSnapping" checked>吸附</label><label class="ae-tool-option"><input type="checkbox" id="aeSafeAreas">安全框</label><div class="ae-workspaces" aria-label="工作区"><button class="active" data-ae-workspace="default">默认 <span class="ae-workspace-menu">≡</span></button><button data-ae-workspace="animation">动画</button><button data-ae-workspace="text">文字</button><button data-ae-workspace="graph">曲线</button><button data-ae-workspace="library">库</button></div><label class="ae-top-search"><svg fill="none" stroke="currentColor" stroke-width="1.5"><use href="#i-search"/></svg><input placeholder="搜索效果与属性" aria-label="搜索效果与属性" id="aeTopSearch"></label></div>'''
source = source.replace('<main class="workspace"', toolbar+'<main class="workspace"', 1)

left_tabs_project = '<div class="ae-left-root-tabs"><button data-ae-left="project" class="active">项目</button><button data-ae-left="effects">效果控件 <span style="font-size:9px;color:#649bc4">浮光逐字</span></button><span class="ae-tabs-menu">≡</span></div>'
left_tabs_effects = '<div class="ae-left-root-tabs"><button data-ae-left="project">项目</button><button data-ae-left="effects" class="active">效果控件</button><span class="ae-tabs-menu">≡</span></div>'
source = source.replace('<section class="panel pr-project" aria-label="项目面板">', '<section class="panel pr-project" aria-label="项目面板">'+left_tabs_project, 1)
source = source.replace('<aside class="panel inspector" aria-label="效果控件">', '<aside class="panel inspector" aria-label="效果控件">'+left_tabs_effects, 1)
source = source.replace('>效果控件</button><button class="tab" data-inspector="keyframes"', '>控件</button><button class="tab" data-inspector="keyframes"', 1)
source = source.replace('>关键帧图表</button>', '>关键帧</button>', 1).replace('>模板代码</button>', '>代码</button>', 1)

metadata = '<div class="ae-project-metadata"><div class="ae-project-thumb"></div><div><b>副歌_03</b><span class="ae-meta-sub">1920 × 1080 (1.00)<br>0:00:07:14, 23.976 fps<br>3 句源字幕 · 6 个效果层</span></div></div>'
source = source.replace('<div class="pr-project-path">', metadata+'<div class="pr-project-path">', 1)
source = source.replace('<section class="project-lines">', '<div class="ae-project-columns"><span>名称</span><span class="type">类型</span><span class="sort">⌄</span></div><div class="ae-project-assets"><button class="ae-asset-row active" id="aeCompositionAsset"><span class="ae-asset-icon">▦</span>副歌_03<span class="ae-asset-type">合成</span></button><button class="ae-asset-row audio" id="aeAudioAsset"><span class="ae-asset-icon">♪</span>星光练习曲 · 示例音轨<span class="ae-asset-type">音频</span></button><button class="ae-asset-row folder" id="aeFolderAsset"><span class="ae-asset-icon">▱</span>源字幕<span class="ae-asset-type">文件夹</span></button><section class="project-lines">', 1)
source = source.replace('</section><div class="pr-project-foot">', '</section></div><div class="pr-project-foot">', 1)
source = source.replace('<span class="tag">3 项</span>', '<span class="tag">8 bpc</span>', 1)

comp_tabs = '<div class="ae-comp-tab active"><span class="ae-comp-square"></span><span>合成 <span style="color:#6fa6cf">副歌_03</span></span><span style="font-size:10px;color:#777">≡</span></div><div class="ae-comp-tab layer"><span class="ae-comp-square"></span>图层 · 字幕正文</div>'
source = source.replace('<div class="canvas-bar">', '<div class="canvas-bar">'+comp_tabs, 1)
source = source.replace('<div class="stage-well">', '<div class="ae-comp-breadcrumb"><button id="aeCompBreadcrumb">副歌_03</button><span>›</span><span id="aeSelectedLayerLabel">正文 · 星の向こうへ</span></div><div class="stage-well">', 1)

start = source.index('<aside class="panel library"')
end = source.index('</aside>', start)+len('</aside>')
library = source[start:end]
library = re.sub(r'<div class="sectionbar">.*?</div>', '<div class="ae-template-import"><button id="importButton" title="导入模板 JSON">导入模板</button><input id="importFile" type="file" accept=".json,application/json" hidden></div>', library, count=1, flags=re.S)
library = library.replace('<input type="search" id="presetSearch" placeholder=""', '<input type="search" id="presetSearch" placeholder="搜索效果和预设"')
# Keep all IDs and event targets; re-house the effect library inside AE accordions.
intro = '''<details class="ae-stack"><summary>信息</summary><div class="ae-stack-content"><div class="ae-info-line"><span>合成</span><span>1920 × 1080</span></div><div class="ae-info-line"><span>时间码</span><span id="aeInfoTime">00:00:43:06</span></div><div class="ae-info-line"><span>颜色</span><span>8 bpc</span></div></div></details><details class="ae-stack"><summary>音频</summary><div class="ae-stack-content"><div class="ae-audio-meter"></div><p class="ae-right-small">示例音轨 · 与画布和字词轨道同步</p></div></details><details class="ae-stack" id="aePreviewPanel" open><summary>预览</summary><div class="ae-stack-content"><div class="ae-preview-controls" id="aePreviewControls"></div><div class="ae-preview-settings"><span>快捷键</span><select aria-label="预览快捷键"><option>空格键</option><option>数字键盘 0</option></select></div></div></details>'''
character = '''<details class="ae-stack" id="aeCharacterPanel" open><summary>字符</summary><div class="ae-stack-content"><div class="ae-character-top"><div class="ae-character-fonts"><select id="aeFontFamily" aria-label="字体"><option value="Yu Gothic">Yu Gothic</option><option value="Microsoft YaHei">微软雅黑</option><option value="serif">宋体 / 衬线</option><option value="sans-serif">无衬线</option></select><select id="aeFontWeight" aria-label="字重"><option value="400">Regular</option><option value="300">Light</option><option value="600">Semibold</option><option value="700">Bold</option></select></div><div class="ae-character-color"><input id="aeFillColor" type="color" value="#eff6fa" aria-label="文字填充颜色"></div></div><div class="ae-character-values"><label class="ae-character-value"><b>T</b><input id="aeFontSize" type="number" value="78" min="20" max="160" aria-label="字号"><small>像素</small></label><label class="ae-character-value"><b>↕</b><input id="aeLeading" type="number" value="110" min="80" max="180" aria-label="行距"><small>自动</small></label><label class="ae-character-value"><b>VA</b><input id="aeTracking" type="number" value="0" min="-10" max="30" aria-label="字距"></label><label class="ae-character-value"><b>A↔</b><input id="aeTypeWidth" type="number" value="100" min="50" max="150" aria-label="文字横向缩放"><small>%</small></label></div><div class="ae-type-buttons"><button id="aeFauxBold" title="仿粗体" aria-label="仿粗体">T</button><button id="aeFauxItalic" title="仿斜体" aria-label="仿斜体"><i>T</i></button><button id="aeAllCaps" title="全部大写" aria-label="全部大写">TT</button><button id="aeSmallCaps" title="小型大写" aria-label="小型大写">Tᴛ</button><button id="aeUnderline" title="下划线" aria-label="下划线"><u>T</u></button></div></div></details>'''
align = '<details class="ae-stack" id="aeAlignPanel"><summary>对齐</summary><div class="ae-stack-content"><div class="ae-align-buttons"><button data-ae-align="left" aria-label="左对齐">⊢</button><button data-ae-align="center" aria-label="水平居中">↔</button><button data-ae-align="right" aria-label="右对齐">⊣</button><button data-ae-align="middle" aria-label="垂直居中">↕</button></div></div></details>'
paragraph = '<details class="ae-stack"><summary>段落</summary><div class="ae-stack-content"><div class="ae-paragraph-buttons"><button data-ae-paragraph="left" aria-label="段落左对齐">☰</button><button data-ae-paragraph="center" aria-label="段落居中" class="active">≡</button><button data-ae-paragraph="right" aria-label="段落右对齐">☷</button></div></div></details>'
library = library.replace('<aside class="panel library" id="library" aria-label="效果库">', '<aside class="panel library" id="library" aria-label="效果与字符面板">'+intro+'<details class="ae-stack" id="aeEffectsPanel" open><summary>效果和预设</summary>', 1)
library = library.replace('</aside>', '<div class="ae-template-actions"><button id="aeSaveTemplate">保存模板</button><button id="aeApplyTemplate">应用</button></div></details>'+align+character+paragraph+'<details class="ae-stack"><summary>库</summary><div class="ae-stack-content"><p class="ae-right-small">我的模板 · 项目模板 · 在线目录</p><button class="btn small" id="aeOpenLibrary">浏览模板库</button></div></details></aside>', 1)
source = source[:start]+library+source[end:]

graph = '''<div class="ae-graph-region" id="aeGraphRegion" aria-label="AE 风格图表编辑器"><svg class="ae-graph-svg" id="aeGraphSvg" viewBox="0 0 1200 280" preserveAspectRatio="none" aria-label="关键帧缓动曲线，可拖动控制柄"><defs><pattern id="aeGraphGrid" width="100" height="45" patternUnits="userSpaceOnUse"><path d="M100 0H0V45" stroke="#202020" stroke-width="1" fill="none"/></pattern></defs><rect width="1200" height="280" fill="#303030"/><rect width="1200" height="250" fill="url(#aeGraphGrid)"/><g fill="#939393" font-size="10" font-family="Segoe UI,sans-serif"><text x="7" y="25">100%</text><text x="7" y="77">75</text><text x="7" y="125">50</text><text x="7" y="174">25</text><text x="7" y="223">0</text></g><path d="M40 30H1170M40 220H1170" stroke="#252525" fill="none"/><path id="aeGraphSecondary" d="M40 245C230 245 600 190 1160 190" stroke="#67ab78" stroke-width="1.4" fill="none"/><path id="aeGraphCurve" stroke="#dc7773" stroke-width="2" fill="none"/><path id="aeGraphControlLines" stroke="#c5a36a" stroke-width="1" opacity=".75" fill="none"/><g fill="#dc7773"><rect x="36" y="216" width="8" height="8"/><rect x="1156" y="26" width="8" height="8"/></g><circle id="aeGraphHandle0" data-ae-graph="0" class="ae-graph-handle" r="5" fill="#deb56b"/><circle id="aeGraphHandle1" data-ae-graph="1" class="ae-graph-handle" r="5" fill="#deb56b"/><text x="55" y="17" id="aeGraphLegend" fill="#c1837e" font-size="10" font-family="Segoe UI,sans-serif">位置 · 入场进度</text></svg><div class="ae-graph-tools"><span style="color:#dd7a74">━</span><span>位置进度</span><span style="color:#68ab7a">━</span><span>不透明度</span><select id="aeGraphType" aria-label="图表类型"><option value="value">编辑数值图表</option><option value="speed">编辑速度图表</option></select><button id="aeResetGraph" title="将所选曲线恢复为柔和缓出" aria-label="重置图表曲线">↶</button><span class="ae-graph-readout" id="aeGraphReadout">0.22, 1.00, 0.36, 1.00</span></div></div>'''
source = source.replace('<div class="playhead" id="playhead"></div>', graph+'<div class="playhead" id="playhead"></div>', 1)
source = source.replace("g.setAttribute('fill',highlighted?color:'#eff6fa')", "g.setAttribute('fill',highlighted?color:$('aeFillColor').value)",1)
source = source.replace("$('sourceTrackName').textContent=String(state.cue+1).padStart(2,'0')+' '+cue.jp;", "$('sourceTrackName').textContent='正文 · '+cue.jp;",1)
source = source.replace("window.fxReference={seek(t){setPlaying(false);state.time=Math.max(42,Math.min(49.6,Number(t)));renderFrame()},time(){return state.time}};", "window.fxReference={seek(t){setPlaying(false);state.time=Math.max(42,Math.min(49.6,Number(t)));renderFrame()},time(){return state.time},cue(){return {...cues[state.cue]}},curve(){return state.curve.slice()},setCurve(values){state.curve=values.slice();$('easing').value='custom';updateCurve();renderFrame()}};", 1)

bridge = r'''
  // AE layout uses the same data controls and renderer as the earlier reference.
  const aeRoot=document.querySelector('.workspace'),aeTimeline=document.querySelector('.timeline'),aeBody=$('timelineBody');
  const aeTools=$('aeToolsSlot');aeTools.append(document.querySelector('.stage-tools'));
  document.querySelectorAll('.pr-toolstrip [data-pr-tool]').forEach(button=>aeTools.append(button));
  const aePreview=$('aePreviewControls');['prevButton','playButton','nextButton','loopButton'].forEach(id=>aePreview.append($(id)));
  function aeLeft(mode){aeRoot.dataset.left=mode;document.querySelectorAll('[data-ae-left]').forEach(b=>b.classList.toggle('active',b.dataset.aeLeft===mode))}
  document.querySelectorAll('[data-ae-left]').forEach(b=>b.addEventListener('click',()=>aeLeft(b.dataset.aeLeft)));
  $('aeSaveTemplate').addEventListener('click',()=>$('saveDialog').showModal());$('aeApplyTemplate').addEventListener('click',()=>$('applyButton').click());
  $('aeCompositionAsset').addEventListener('click',()=>{window.fxReference.seek(43.28);document.querySelectorAll('.ae-asset-row').forEach(r=>r.classList.toggle('active',r===$('aeCompositionAsset')))});
  $('aeAudioAsset').addEventListener('click',()=>{toast('示例音轨 · 在底部字词时间中查看');aeTimeline.classList.add('show-words')});
  $('aeFolderAsset').addEventListener('click',()=>{const cues=document.querySelector('.project-lines');cues.hidden=!cues.hidden});
  $('aeOpenLibrary').addEventListener('click',()=>{$('aeEffectsPanel').open=true;$('presetSearch').focus()});
  $('aeCompBreadcrumb').addEventListener('click',()=>window.fxReference.seek(43.28));
  $('presetGrid').addEventListener('click',e=>{if(e.target.closest('.preset')){aeLeft('effects');inspectorTab('parameters')}});
  $('aeTopSearch').addEventListener('input',()=>{$('aeEffectsPanel').open=true;$('presetSearch').value=$('aeTopSearch').value;$('presetSearch').dispatchEvent(new Event('input',{bubbles:true}))});
  $('aeSnapping').addEventListener('change',()=>{if($('aeSnapping').checked!==($('snapButton').getAttribute('aria-pressed')==='true'))$('snapButton').click()});
  $('aeSafeAreas').addEventListener('change',()=>{$('safeGuides').style.display=$('aeSafeAreas').checked?'':'none'});$('safeGuides').style.display='none';

  function aeIcon(kind){const svg=icon(kind);svg.setAttribute('stroke-linecap','round');return svg.outerHTML}
  function aeSwitches(kind){return '<div class="ae-switches"><button data-ae-eye="'+kind+'" data-on="true" aria-label="显示或隐藏'+kind+'">'+aeIcon('eye')+'</button><button data-ae-solo="'+kind+'" aria-label="独奏'+kind+'">•</button><button data-ae-lock="'+kind+'" aria-label="锁定'+kind+'">'+aeIcon('unlock')+'</button><span style="width:9px;color:#6f6f6f;font-size:8px">▱</span></div>'}
  function aeLayerLabel(name,index,kind,color,id=''){
    return '<div class="ae-layer-info">'+aeSwitches(name)+'<span class="ae-label-chip" style="background:'+color+'"></span><span class="ae-layer-index">'+index+'</span><span class="ae-layer-name"><button class="ae-expander" data-ae-expand="'+kind+'" aria-label="展开或折叠'+name+'">⌄</button><span class="ae-kind" style="color:'+color+'">'+(kind==='background'?'▧':kind==='audio'?'♪':'T')+'</span><span class="track-name"'+(id?' id="'+id+'"':'')+'>'+name+'</span></span><span class="ae-layer-mode">正常</span><span class="ae-switch-more">▥ ▦</span><span class="ae-parent"><span class="pickwhip">◎</span><select aria-label="'+name+'父级"><option>无</option><option>正文</option><option>副歌_03</option></select></span></div>'
  }
  function aeProperty(label,property,values,animated=false){
    const inputs=values.map((v,i)=>'<input data-proxy="'+v.id+'"'+(v.axis?' data-scale-axis="'+v.axis+'"':'')+' aria-label="'+label+(values.length>1?(i===0?' X':' Y'):'')+'" type="number" value="'+$(v.id).value+'" step="1">'+(i<values.length-1?'<span class="ae-comma">,</span>':'')).join('');
    return '<div class="ae-property-info"><span style="color:#888;font-size:11px">›</span><button class="ae-chrono'+(animated?' active':'')+'" aria-pressed="'+animated+'" aria-label="'+label+'关键帧开关"></button><span class="track-name">'+label+'</span><div class="ae-property-values">'+(property==='scale'?'<button id="aeLinkScale" title="等比缩放" aria-label="等比缩放" style="color:#999;padding:0;font-size:13px">∞</button>':'')+inputs+(property==='scale'||property==='opacity'?'<span class="ae-unit">%</span>':property==='rotation'?'<span class="ae-unit">°</span>':'')+'</div><span class="ae-expression" title="表达式">◎</span></div>'
  }
  const aeSource=document.querySelector('[data-track="source"]'),aePosition=document.querySelector('[data-track="position"]'),aeOpacity=document.querySelector('[data-track="opacity"]'),aeGlow=document.querySelector('[data-track="glow"]'),aeParticles=document.querySelector('[data-track="particles"]'),aeWords=document.querySelector('[data-track="words"]'),aeWave=document.querySelector('.wave-row');
  aeSource.classList.add('ae-layer-row','root-selected');aeSource.style.setProperty('--layer-color','#b38f8f');aeSource.querySelector('.track-label').innerHTML=aeLayerLabel('正文 · 星の向こうへ',1,'source','#bd9494','sourceTrackName');
  aeSource.querySelector('.track-area').innerHTML='<div class="track-bar">歌词正文 · 副歌_03</div><span style="position:absolute;left:40%;top:1px;font-size:7px;color:#d5b0b0">◆</span><span style="position:absolute;left:70%;top:1px;font-size:7px;color:#d5b0b0">◆</span>';
  aePosition.classList.add('ae-property-row');aePosition.dataset.property='position';aePosition.querySelector('.track-label').innerHTML=aeProperty('位置','position',[{id:'positionX'},{id:'positionY'}],true);
  aeOpacity.classList.add('ae-property-row');aeOpacity.dataset.property='opacity';aeOpacity.querySelector('.track-label').innerHTML=aeProperty('不透明度','opacity',[{id:'opacity'}],true);
  const aeTransform=document.createElement('div');aeTransform.className='track-row ae-transform-heading';aeTransform.innerHTML='<div class="track-label"><div class="ae-group-info"><button id="aeTransformToggle" aria-label="展开或折叠变换">⌄</button><span>变换</span><button class="reset" id="aeResetTransform">重置</button></div></div><div class="track-area"></div>';
  function makeProperty(label,name,values){const row=document.createElement('div');row.className='track-row ae-property-row';row.dataset.property=name;row.innerHTML='<div class="track-label">'+aeProperty(label,name,values)+'</div><div class="track-area"></div>';return row}
  const aeAnchor=makeProperty('锚点','anchor',[{id:'anchorX'},{id:'anchorY'}]),aeScale=makeProperty('缩放','scale',[{id:'scaleWidth',axis:'x'},{id:'scale',axis:'y'}]),aeRotation=makeProperty('旋转','rotation',[{id:'rotation'}]);
  aeGlow.classList.add('ae-layer-row');aeGlow.style.setProperty('--layer-color','#a498b8');aeGlow.querySelector('.track-label').innerHTML=aeLayerLabel('光晕',2,'glow','#aa9ebe');
  aeParticles.classList.add('ae-layer-row');aeParticles.style.setProperty('--layer-color','#b4a47e');aeParticles.querySelector('.track-label').innerHTML=aeLayerLabel('粒子 · 路径',3,'particles','#b7a77e');
  function simpleLayer(name,index,kind,color){const row=document.createElement('div');row.className='track-row ae-layer-row';row.dataset.aeLayer=kind;row.style.setProperty('--layer-color',color);row.innerHTML='<div class="track-label">'+aeLayerLabel(name,index,kind,color)+'</div><div class="track-area"><div class="track-bar">'+name+'</div></div>';return row}
  const aeTranslation=simpleLayer('译文',4,'translation','#af8d8d'),aeBackground=simpleLayer('示例画面 · 黄昏海岸',5,'background','#8caeaa');
  aeWave.querySelector('.track-label').innerHTML=aeLayerLabel('示例音轨 · 主唱',6,'audio','#8ba9a2');
  const aeRuler=document.querySelector('.ruler-row');aeRuler.querySelector('.track-label').innerHTML='<div class="ae-layer-info header"><span class="ae-switches">◉ ◇ ▣</span><span>◆</span><span>#</span><span class="ae-layer-name">源名称</span><span class="ae-layer-mode">模式</span><span class="ae-switch-more">开关</span><span class="ae-parent">父级和链接</span></div>';
  [aeSource,aeTransform,aeAnchor,aePosition,aeScale,aeRotation,aeOpacity,aeWords,aeGlow,aeParticles,aeTranslation,aeBackground,aeWave].forEach(row=>aeBody.insertBefore(row,$('aeGraphRegion')));
  document.querySelectorAll('.pr-empty-audio').forEach(row=>row.hidden=true);
  $('aeTransformToggle').addEventListener('click',()=>{aeTimeline.classList.toggle('transform-collapsed');$('aeTransformToggle').textContent=aeTimeline.classList.contains('transform-collapsed')?'›':'⌄'});
  $('aeResetTransform').addEventListener('click',()=>{$('resetEffect').click();syncProperties()});
  document.querySelectorAll('[data-ae-expand]').forEach(button=>button.addEventListener('click',e=>{e.stopPropagation();if(button.dataset.aeExpand==='source')$('aeTransformToggle').click();else{button.textContent=button.textContent==='⌄'?'›':'⌄';toast('图层属性已'+(button.textContent==='⌄'?'展开':'收起'))}}));
  const aeVisibilityMap={'正文 · 星の向こうへ':$('captionGroup'),'光晕':$('glowText'),'粒子 · 路径':$('particles'),'译文':$('translation'),'示例画面 · 黄昏海岸':$('videoBackground')};
  document.querySelectorAll('[data-ae-eye]').forEach(button=>button.addEventListener('click',e=>{e.stopPropagation();const show=button.dataset.on!=='true';button.dataset.on=String(show);const target=aeVisibilityMap[button.dataset.aeEye];if(target)target.style.visibility=show?'visible':'hidden'}));
  document.querySelectorAll('[data-ae-solo]').forEach(button=>button.addEventListener('click',e=>{e.stopPropagation();button.classList.toggle('ae-locked')}));
  document.querySelectorAll('[data-ae-lock]').forEach(button=>button.addEventListener('click',e=>{e.stopPropagation();button.classList.toggle('ae-locked');const locked=button.classList.contains('ae-locked');button.innerHTML=aeIcon(locked?'lock':'unlock');if(button.dataset.aeLock==='正文 · 星の向こうへ'){document.querySelectorAll('[data-proxy]').forEach(input=>input.disabled=locked);$('positionTrack').style.pointerEvents=locked?'none':''}}));
  document.querySelectorAll('.ae-chrono').forEach(button=>button.addEventListener('click',e=>{e.stopPropagation();const active=button.getAttribute('aria-pressed')!=='true';button.setAttribute('aria-pressed',String(active));button.classList.toggle('active',active)}));
  function syncProperties(){document.querySelectorAll('[data-proxy]').forEach(input=>{if(document.activeElement===input)return;const id=input.dataset.proxy;input.value=id==='scaleWidth'&&$('uniformScale').checked?$('scale').value:$(id).value});$('aeSelectedLayerLabel').textContent=$('sourceTrackName').textContent;$('aeInfoTime').textContent=$('timecode').textContent}
  document.querySelectorAll('[data-proxy]').forEach(input=>input.addEventListener('input',()=>{let id=input.dataset.proxy;if(id==='scaleWidth'&&$('uniformScale').checked)id='scale';$(id).value=input.value;$(id).dispatchEvent(new Event('input',{bubbles:true}));syncProperties()}));
  $('aeLinkScale').addEventListener('click',()=>{$('uniformScale').checked=!$('uniformScale').checked;$('uniformScale').dispatchEvent(new Event('change',{bubbles:true}));$('aeLinkScale').style.color=$('uniformScale').checked?'#a3a3a3':'#5c5c5c';syncProperties()});
  new MutationObserver(syncProperties).observe($('captionGroup'),{attributes:true,attributeFilter:['transform','opacity']});syncProperties();
  function typography(){const chars=[...$('mainCaption').children],size=Number($('aeFontSize').value),tracking=Number($('aeTracking').value),weight=$('aeFontWeight').value;chars.forEach((g,i)=>{if(!g.dataset.baseX)g.dataset.baseX=g.getAttribute('x');g.style.fontFamily=$('aeFontFamily').value;g.style.fontWeight=$('aeFauxBold').classList.contains('active')?'700':weight;g.style.fontStyle=$('aeFauxItalic').classList.contains('active')?'italic':'normal';g.style.textDecoration=$('aeUnderline').classList.contains('active')?'underline':'none';g.setAttribute('font-size',size);g.setAttribute('x',Number(g.dataset.baseX)+(i-(chars.length-1)/2)*tracking);if($('aeAllCaps').classList.contains('active'))g.textContent=g.textContent.toUpperCase()});$('glowText').setAttribute('font-size',size);$('translation').setAttribute('y',Number($('aeLeading').value)*.67)}
  ['aeFontSize','aeFontWeight','aeFontFamily','aeTracking','aeLeading'].forEach(id=>$(id).addEventListener('input',typography));
  ['aeFauxBold','aeFauxItalic','aeAllCaps','aeSmallCaps','aeUnderline'].forEach(id=>$(id).addEventListener('click',()=>{$(id).classList.toggle('active');typography()}));
  $('aeFillColor').addEventListener('input',()=>window.fxReference.seek(window.fxReference.time()));
  $('aeTypeWidth').addEventListener('input',()=>{$('uniformScale').checked=false;$('uniformScale').dispatchEvent(new Event('change'));$('scaleWidth').value=$('aeTypeWidth').value;$('scaleWidth').dispatchEvent(new Event('input',{bubbles:true}))});
  new MutationObserver(typography).observe($('mainCaption'),{childList:true});typography();
  document.querySelectorAll('[data-ae-align]').forEach(button=>button.addEventListener('click',()=>{const p=button.dataset.aeAlign;if(p==='middle')$('positionY').value='540';else $('positionX').value={left:400,center:960,right:1520}[p];$('positionX').dispatchEvent(new Event('input',{bubbles:true}));$('positionY').dispatchEvent(new Event('input',{bubbles:true}));syncProperties()}));
  document.querySelectorAll('[data-ae-paragraph]').forEach(button=>button.addEventListener('click',()=>{document.querySelectorAll('[data-ae-paragraph]').forEach(b=>b.classList.toggle('active',b===button));toast('段落'+({left:'左对齐',center:'居中',right:'右对齐'}[button.dataset.aeParagraph])+'已选中')}));

  const aeToolbar=document.querySelector('.timeline-toolbar');
  const aeSearch=document.createElement('label');aeSearch.className='ae-timeline-search';aeSearch.innerHTML=aeIcon('search')+'<input id="aeTimelineSearch" aria-label="搜索图层和属性">';aeToolbar.insertBefore(aeSearch,$('scopeButton'));
  const graphButton=document.createElement('button');graphButton.id='aeGraphButton';graphButton.className='iconbtn';graphButton.title='图表编辑器';graphButton.setAttribute('aria-label','图表编辑器');graphButton.setAttribute('aria-pressed','false');graphButton.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.5"><path d="M4 3v17h17M7 16c3-1 4-10 7-10s3 8 6 4"/></svg>';aeToolbar.insertBefore(graphButton,$('alignButton'));
  $('aeTimelineSearch').addEventListener('input',()=>{const q=$('aeTimelineSearch').value.trim().toLowerCase();document.querySelectorAll('.ae-property-row,.ae-layer-row,.wave-row').forEach(row=>row.hidden=q&&!row.querySelector('.track-label').textContent.toLowerCase().includes(q))});
  const originalTicks=[...$('ruler').children].map(t=>t.textContent);
  function graphRuler(){if(!aeTimeline.classList.contains('graph-mode'))return;const cue=window.fxReference.cue(),duration=Number($('durationIn').value)/1000;[...$('ruler').children].forEach((tick,i)=>tick.textContent=formatTime(cue.start+duration*i/8))}
  function drawGraph(){const v=window.fxReference.curve(),x1=40+v[0]*1120,y1=220-v[1]*190,x2=40+v[2]*1120,y2=220-v[3]*190;$('aeGraphCurve').setAttribute('d',`M40 220C${x1} ${y1} ${x2} ${y2} 1160 30`);$('aeGraphControlLines').setAttribute('d',`M40 220 ${x1} ${y1}M${x2} ${y2} 1160 30`);[['aeGraphHandle0',x1,y1],['aeGraphHandle1',x2,y2]].forEach(([id,x,y])=>{$(id).setAttribute('cx',x);$(id).setAttribute('cy',y)});$('aeGraphReadout').textContent=v.map(n=>n.toFixed(2)).join(', ');const cue=window.fxReference.cue(),duration=Number($('durationIn').value)/1000;aeBody.style.setProperty('--ae-graph-progress',Math.max(0,Math.min(1,(window.fxReference.time()-cue.start)/duration)));graphRuler()}
  function graphMode(on){aeTimeline.classList.toggle('graph-mode',on);graphButton.classList.toggle('active',on);graphButton.setAttribute('aria-pressed',String(on));if(on){$('aeTimelineSearch').value='';document.querySelectorAll('.ae-property-row,.ae-layer-row,.wave-row').forEach(r=>r.hidden=false);aeTimeline.classList.remove('transform-collapsed');$('aeTransformToggle').textContent='⌄';drawGraph()}else [...$('ruler').children].forEach((t,i)=>t.textContent=originalTicks[i])}
  graphButton.addEventListener('click',()=>graphMode(!aeTimeline.classList.contains('graph-mode')));
  new MutationObserver(drawGraph).observe($('timecode'),{childList:true,subtree:true});$('durationIn').addEventListener('input',drawGraph);
  document.querySelectorAll('[data-ae-graph]').forEach(handle=>{handle.addEventListener('pointerdown',e=>{e.preventDefault();window.fxReference.seek(window.fxReference.time());handle.setPointerCapture(e.pointerId);const change=event=>{const point=localPoint($('aeGraphSvg'),event),v=window.fxReference.curve(),i=Number(handle.dataset.aeGraph);v[i*2]=Math.max(0,Math.min(1,(point.x-40)/1120));v[i*2+1]=Math.max(-.15,Math.min(1.15,(220-point.y)/190));window.fxReference.setCurve(v);drawGraph()};const end=()=>{handle.removeEventListener('pointermove',change);handle.removeEventListener('pointerup',end);handle.removeEventListener('pointercancel',end)};handle.addEventListener('pointermove',change);handle.addEventListener('pointerup',end);handle.addEventListener('pointercancel',end);change(e)})});
  $('ruler').addEventListener('pointerdown',e=>{if(!aeTimeline.classList.contains('graph-mode'))return;e.stopImmediatePropagation();e.preventDefault();const r=$('ruler').getBoundingClientRect(),cue=window.fxReference.cue();window.fxReference.seek(cue.start+Math.max(0,Math.min(1,(e.clientX-r.left)/r.width))*Number($('durationIn').value)/1000)},true);
  $('aeGraphType').addEventListener('change',()=>{const speed=$('aeGraphType').value==='speed';$('aeGraphCurve').setAttribute('stroke',speed?'#d6bc72':'#dc7773');$('aeGraphLegend').textContent=speed?'速度图表 · 缓动参考':'位置 · 入场进度';$('aeGraphSecondary').style.display=speed?'none':''});
  $('aeResetGraph').addEventListener('click',()=>{window.fxReference.setCurve([.22,1,.36,1]);drawGraph()});drawGraph();
  const durationDiamond=$('positionTrack').querySelectorAll('.diamond')[1];
  function syncDurationDiamond(){durationDiamond.style.left=(Number($('durationIn').value)/8000*100)+'%'}syncDurationDiamond();
  $('durationIn').addEventListener('input',syncDurationDiamond);
  new MutationObserver(()=>{const ms=Math.round(parseFloat(durationDiamond.style.left)/100*8000);if(ms>=50&&ms<=2000&&ms!==Number($('durationIn').value)){$('durationIn').value=ms;$('durationIn').dispatchEvent(new Event('input',{bubbles:true}))}}).observe(durationDiamond,{attributes:true,attributeFilter:['style']});
  document.querySelectorAll('[data-ae-workspace]').forEach(button=>button.addEventListener('click',()=>{document.querySelectorAll('[data-ae-workspace]').forEach(b=>b.classList.toggle('active',b===button));const mode=button.dataset.aeWorkspace;if(mode==='graph')graphMode(true);else graphMode(false);if(mode==='animation'){aeLeft('effects');inspectorTab('parameters')}if(mode==='default'){aeLeft('project');aeTimeline.dataset.propertyFilter=''}if(mode==='text'){$('aeCharacterPanel').open=true;aeTimeline.classList.add('show-words')}if(mode==='library'){$('aeEffectsPanel').open=true;$('presetSearch').focus()}}));
  document.addEventListener('keydown',e=>{if(/INPUT|TEXTAREA|SELECT|BUTTON/.test(e.target.tagName)||document.querySelector('dialog[open]'))return;const filters={p:'position',s:'scale',r:'rotation',t:'opacity'};if(filters[e.key.toLowerCase()]){e.preventDefault();const value=filters[e.key.toLowerCase()];aeTimeline.dataset.propertyFilter=aeTimeline.dataset.propertyFilter===value?'':value;aeTimeline.classList.remove('transform-collapsed');$('aeTransformToggle').textContent='⌄'}if(e.key.toLowerCase()==='u'){aeTimeline.dataset.propertyFilter='';aeTimeline.classList.remove('transform-collapsed')}if(e.shiftKey&&e.key==='F3'){e.preventDefault();graphMode(!aeTimeline.classList.contains('graph-mode'))}});
  syncProperties();
'''

source = source.replace('\n})();\n</script>', '\n'+bridge+'\n})();\n</script>', 1)
source = source.replace('PR 风格参考', 'AE 风格参考')

# Subtitle-first timeline: reuse the existing editor and move it between cue groups.
cue_css = r'''
.ae .inspector{display:flex!important}.ae .inspector>.ae-left-root-tabs{display:none}
.ae .track-row[data-track="source"]{display:none!important}
.ae-inspector-context{height:30px;min-height:30px;display:flex;align-items:center;gap:7px;padding:0 9px;border-bottom:1px solid #161616;color:#bdbdbd;font-size:11px}
.ae-inspector-context span{margin-left:auto;color:#7e7e7e;font-size:9px}
.ae .ae-subtitle-group{min-width:0}.ae .ae-subtitle-row .track-label,.ae .ae-subtitle-row .track-area{height:23px;background-color:#303030}
.ae .ae-subtitle-row .track-label{position:sticky;left:0;z-index:5;padding:0}
.ae-subtitle-select{width:100%;height:22px;display:grid;grid-template-columns:15px 25px 15px minmax(0,1fr);gap:5px;padding:0 9px;text-align:left;justify-content:stretch;align-items:center}
.ae-subtitle-arrow{font-size:13px;color:#999}.ae-subtitle-index{font:10px Consolas,monospace;color:#929292;text-align:center}
.ae-subtitle-kind{font:12px Georgia,serif;color:#c1a1a1}.ae-subtitle-copy{display:flex;align-items:center;gap:9px;min-width:0}
.ae-subtitle-copy b{display:block;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-size:10px;font-weight:400;color:#c2c2c2;line-height:22px}
.ae-subtitle-copy small{display:block;color:#858585;font:9px "Segoe UI",sans-serif;white-space:nowrap}
.ae-subtitle-duration{color:#6f6f6f;margin-left:8px}
.ae .ae-subtitle-row .ae-subtitle-bar{position:absolute;top:3px;height:17px;border-top:1px solid #c5a9a9;border-bottom:1px solid #161616;background:#9c7e80;color:#211b1c;padding:0 7px;display:flex;align-items:center;font-size:10px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;cursor:pointer}
.ae .ae-subtitle-row[data-selected="true"] .track-label{background:#39464f}.ae .ae-subtitle-row[data-selected="true"] .ae-subtitle-copy b{color:#e0e7ed}
.ae .ae-subtitle-row[data-selected="true"] .ae-subtitle-arrow{color:#62a9de}.ae .ae-subtitle-row[data-selected="true"] .ae-subtitle-bar{background:#bd9696;border-top-color:#e0b9b9}
.ae .ae-subtitle-details{border-left:2px solid #58788e}.ae .ae-subtitle-details .track-label{border-left:0}
.ae .ae-subtitle-row:hover .track-label{background:#3d454b}.ae .ae-subtitle-row:hover .ae-subtitle-bar{filter:brightness(1.12)}
.ae .timeline-toolbar:before{content:"▣  字幕动画 · 副歌_03   ≡"}.ae .ae-layer-info.header .ae-layer-name{color:#b8b8b8}
.ae-cue-count{font:9px "Segoe UI",sans-serif;color:#8c8c8c;margin-left:3px;white-space:nowrap}
.ae .ae-template-import{display:flex;justify-content:flex-end;padding:0 9px 4px}.ae .ae-template-import button{font-size:9px;color:#929292}
.ae .ae-subtitle-row .ae-subtitle-clip{justify-content:flex-start;gap:5px;border-left:1px solid #c4a6a6;border-right:1px solid #776367;border-radius:0;text-align:left;min-width:0;outline-offset:-2px}
.ae .ae-subtitle-row .ae-subtitle-clip[data-selected="false"]{background:#9c7e80;border-top-color:#c5a9a9}
.ae .ae-subtitle-row .ae-subtitle-clip[data-selected="true"]{background:#c49b9b;border-top-color:#edc9c9}
.ae .ae-subtitle-clip .ae-clip-arrow{font-size:10px;flex:none}.ae .ae-subtitle-clip .ae-clip-name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.ae .ae-subtitle-clip:focus-visible{outline:1px solid #75b5e7}
.ae .ae-cue-title .track-label,.ae .ae-cue-title .track-area{height:25px;background-color:#303b43}
.ae .ae-cue-title .track-label{padding:0 12px;font-size:10px;color:#b1c7d7;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.ae-track-example{height:20px;border:1px solid #414141;background:#202020;color:#9b9b9b;font-size:9px;padding:0 4px}
.ae .timeline-toolbar{gap:9px}
@media(max-width:1100px){.ae-subtitle-select{gap:3px;padding:0 6px;grid-template-columns:13px 20px 13px minmax(0,1fr)}.ae-subtitle-copy b{font-size:10px}.ae-subtitle-copy small{font-size:8px}.ae-subtitle-duration{display:none}}
@media(max-width:620px){.ae-subtitle-select{grid-template-columns:11px 17px 11px minmax(0,1fr);gap:2px;padding:0 4px}.ae-subtitle-copy b{font-size:9px}.ae-subtitle-copy small{font-size:7px}.ae .ae-subtitle-row .ae-subtitle-bar{font-size:8px;padding:0 3px}.ae-cue-count{display:none}}
@media(max-width:1100px){.ae .ae-cue-count{display:none}.ae-track-example{max-width:95px}}
@media(max-width:620px){.ae-track-example{max-width:65px;font-size:8px}.ae .timeline-toolbar .ae-timeline-search{display:none}}
'''
source = source.replace('</style>',cue_css+'\n</style>',1)
source = source.replace("  function renderFrame(){", "  let cueTimelineReady=false;\n  function renderFrame(){",1)
source = source.replace("const activeCue=cues.findIndex((cue,i)=>t>=cue.start&&(t<cue.end||i===cues.length-1));", "const activeCue=t>=cues[state.cue].start&&t<cues[state.cue].end?state.cue:cues.findIndex((cue,i)=>t>=cue.start&&(t<cue.end||i===cues.length-1));",1)
source = source.replace("if(activeCue>=0&&activeCue!==state.cue){state.cue=activeCue;createCaption()}", "if(activeCue>=0&&activeCue!==state.cue){if(cueTimelineReady)saveCueEdit();state.cue=activeCue;if(cueTimelineReady)loadCueEdit(activeCue);createCaption()}",1)
source = source.replace("\n  }\n  function tick(now)", "\n    if(cueTimelineReady)syncCueTimeline();\n  }\n  function tick(now)",1)
source = source.replace("function aeLeft(mode){aeRoot.dataset.left=mode;", "function aeLeft(mode){aeRoot.dataset.left='effects';",1)
source = source.replace("function graphMode(on){aeTimeline", "function graphMode(on){if(on&&cueTimelineReady)openCueDetails(state.cue);aeTimeline",1)
source = source.replace("$('aeTimelineSearch').value='';document.querySelectorAll('.ae-property-row", "$('aeTimelineSearch').value='';if(cueTimelineReady)filterCueTracks();document.querySelectorAll('.ae-property-row",1)
source = source.replace("function syncDurationDiamond(){durationDiamond.style.left=(Number($('durationIn').value)/8000*100)+'%'}", "function syncDurationDiamond(){durationDiamond.style.left=((cues[state.cue].start-42)*1000+Number($('durationIn').value))/8000*100+'%'}",1)
source = source.replace("const ms=Math.round(parseFloat(durationDiamond.style.left)/100*8000);", "const ms=Math.round(parseFloat(durationDiamond.style.left)/100*8000-(cues[state.cue].start-42)*1000);",1)
old_search = "$('aeTimelineSearch').addEventListener('input',()=>{const q=$('aeTimelineSearch').value.trim().toLowerCase();document.querySelectorAll('.ae-property-row,.ae-layer-row,.wave-row').forEach(row=>row.hidden=q&&!row.querySelector('.track-label').textContent.toLowerCase().includes(q))});"
source = source.replace(old_search, "$('aeTimelineSearch').addEventListener('input',filterCueTracks);",1)
cue_bridge = r'''
  document.querySelector('.pr-project').remove();
  document.querySelectorAll('[data-ae-left]').forEach(button=>button.remove());
  const cueInspectorHeading=document.createElement('div');cueInspectorHeading.className='ae-inspector-context';cueInspectorHeading.innerHTML='效果控件<span id="aeEditingCueLabel">字幕 01</span>';document.querySelector('.inspector').prepend(cueInspectorHeading);
  aeRoot.dataset.left='effects';
  aeRuler.querySelector('.ae-layer-name').textContent='字幕 / 动画属性';
  $('aeTimelineSearch').placeholder='搜索字幕';$('aeTimelineSearch').setAttribute('aria-label','搜索字幕');
  const cueCount=document.createElement('span');cueCount.className='ae-cue-count';aeToolbar.insertBefore(cueCount,$('snapButton'));
  const trackExample=document.createElement('select');trackExample.id='aeTrackExample';trackExample.className='ae-track-example';trackExample.setAttribute('aria-label','字幕时间示例');trackExample.innerHTML='<option value="sequential">连续字幕</option><option value="overlap">重叠时间示例</option>';aeToolbar.insertBefore(trackExample,$('snapButton'));
  const cueEditor=document.createElement('div');cueEditor.id='aeCueEditor';
  const cueDetailTitle=document.createElement('div');cueDetailTitle.className='track-row ae-cue-title';cueDetailTitle.innerHTML='<div class="track-label" id="aeCueDetailName"></div><div class="track-area"></div>';cueEditor.append(cueDetailTitle);
  [aeTransform,aeAnchor,aePosition,aeScale,aeRotation,aeOpacity,aeWords,aeGlow,aeParticles,aeTranslation].forEach(row=>cueEditor.append(row));
  aeSource.hidden=true;
  const cueGroups=[],cueClips=[],cueLaneMap=[],cueTrackItems=[],cueVisibility=cues.map(()=>true);
  const cueRows=[aePosition,aeOpacity,aeGlow,aeParticles];
  const cueFieldIds=[...Object.keys(defaults),'variant','easing','blendMode','cutBehavior','aeFontSize','aeFontWeight','aeFontFamily','aeTracking','aeLeading','aeFillColor','aeTypeWidth'];
  const cueCheckIds=['uniformScale','inheritStyle'];
  const cueTypeIds=['aeFauxBold','aeFauxItalic','aeAllCaps','aeSmallCaps','aeUnderline'];
  let editingCue=state.cue,openCue=-1;
  function captureCueEdit(index){
    const base=(cues[index].start-42)*1000;
    return {
      values:Object.fromEntries(cueFieldIds.map(id=>[id,$(id).value])),
      checks:Object.fromEntries(cueCheckIds.map(id=>[id,$(id).checked])),
      type:Object.fromEntries(cueTypeIds.map(id=>[id,$(id).classList.contains('active')])),
      curve:state.curve.slice(),points:curvePoints.map(p=>p.slice()),preset:state.preset,
      frames:cueRows.map(row=>[...row.querySelectorAll('.diamond')].map(d=>parseFloat(d.style.left)*80-base)),
      switches:[...cueEditor.querySelectorAll('[data-ae-eye],.ae-chrono')].map(b=>({on:b.dataset.on,pressed:b.getAttribute('aria-pressed'),active:b.classList.contains('active')}))
    };
  }
  const cueEdits=cues.map((cue,i)=>{
    const edit=captureCueEdit(0),length=(cue.end-cue.start)*1000;
    edit.frames=edit.frames.map(frames=>frames.map(ms=>Math.min(ms,length-80)));
    edit.frames[0][2]=length-250;
    return edit;
  });
  function saveCueEdit(){cueEdits[editingCue]=captureCueEdit(editingCue)}
  function loadCueEdit(index){
    const edit=cueEdits[index];editingCue=index;
    Object.entries(edit.values).forEach(([id,value])=>$(id).value=value);
    Object.entries(edit.checks).forEach(([id,value])=>$(id).checked=value);
    Object.entries(edit.type).forEach(([id,value])=>$(id).classList.toggle('active',value));
    $('scaleWidth').disabled=$('uniformScale').checked;
    state.preset=edit.preset;state.curve=edit.curve.slice();curvePoints.splice(0,2,...edit.points.map(p=>p.slice()));
    $('effectTitle').textContent=state.preset.name;$('canvasBadge').textContent='正文 · '+state.preset.name;$('templateName').value=('我的'+state.preset.name).slice(0,40);
    $('strengthValue').textContent=$('strength').value+'%';$('colorValue').textContent=$('highlightColor').value.toUpperCase();
    $('captionGroup').style.mixBlendMode=$('blendMode').value;
    cueRows.forEach((row,i)=>{
      const area=row.querySelector('.track-area'),frames=edit.frames[i],nodes=[...area.querySelectorAll('.diamond')];
      nodes.slice(frames.length).forEach(d=>d.remove());
      frames.forEach((ms,k)=>{
        let d=nodes[k];
        if(!d){d=document.createElement('span');d.className='diamond';d.setAttribute('role','slider');d.setAttribute('aria-label','新增位置关键帧');area.append(d);bindKeyframe(d)}
        d.style.left=((cues[index].start-42)*1000+ms)/8000*100+'%';d.setAttribute('aria-valuenow',((cues[index].start-42)+ms/1000).toFixed(3));
      });
    });
    [...cueEditor.querySelectorAll('[data-ae-eye],.ae-chrono')].forEach((button,i)=>{
      const v=edit.switches[i];button.classList.toggle('active',v.active);if(v.pressed!==null)button.setAttribute('aria-pressed',v.pressed);
      if(v.on!==undefined){button.dataset.on=v.on;const target=aeVisibilityMap[button.dataset.aeEye];if(target)target.style.visibility=v.on==='true'?'visible':'hidden'}
    });
    createParticles();updateCurve();updatePath();renderPresets();syncProperties();drawGraph();
    [aeGlow,aeParticles,aeTranslation].forEach(row=>{const bar=row.querySelector('.track-bar');bar.style.left=((cues[index].start-42)/8*100)+'%';bar.style.width=((cues[index].end-cues[index].start)/8*100)+'%'});
  }
  function openCueDetails(index){
    if(cueGroups[cueLaneMap[index]].hidden||cueClips[index].hidden){$('aeTimelineSearch').value='';filterCueTracks()}
    openCue=index;cueGroups.forEach((group,i)=>{
      const expanded=i===cueLaneMap[index],button=group.querySelector('.ae-subtitle-select'),details=group.querySelector('.ae-subtitle-details');
      button.setAttribute('aria-expanded',String(expanded));button.querySelector('.ae-subtitle-arrow').textContent=expanded?'⌄':'›';details.hidden=!expanded;
      if(expanded)details.append(cueEditor);
    });
    cueClips.forEach((clip,i)=>{clip.setAttribute('aria-expanded',String(i===index));clip.querySelector('.ae-clip-arrow').textContent=i===index?'⌄':'›'});
    aeTimeline.classList.remove('transform-collapsed');
  }
  function closeCueDetails(){
    openCue=-1;cueGroups.forEach(group=>{group.querySelector('.ae-subtitle-select').setAttribute('aria-expanded','false');group.querySelector('.ae-subtitle-arrow').textContent='›';group.querySelector('.ae-subtitle-details').hidden=true});
    cueClips.forEach(clip=>{clip.setAttribute('aria-expanded','false');clip.querySelector('.ae-clip-arrow').textContent='›'});
  }
  function chooseTimelineCue(index,toggle=true,time=null){
    const close=toggle&&openCue===index;
    setPlaying(false);
    if(state.cue!==index){saveCueEdit();state.cue=index;loadCueEdit(index);createCaption()}
    state.time=time===null?cues[index].start+Math.min(.5,(cues[index].end-cues[index].start)/4):time;renderFrame();
    if(close){graphMode(false);closeCueDetails()}else openCueDetails(index);
    syncCueTimeline();
  }
  function packSubtitleTracks(items){
    const tracks=[];
    items.forEach(cue=>{if(!Number.isFinite(cue.start)||!Number.isFinite(cue.end)||cue.end<=cue.start)throw new RangeError('字幕时间区间无效')});
    [...items.keys()].sort((a,b)=>items[a].start-items[b].start||a-b).forEach(index=>{
      let track=tracks.find(t=>t.end<=items[index].start);
      if(!track){track={end:0,indices:[]};tracks.push(track)}
      track.indices.push(index);track.end=items[index].end;
    });
    return tracks.map(track=>track.indices);
  }
  function buildCueTracks(){
    aeBody.insertBefore(cueEditor,aeBackground);cueEditor.hidden=true;
    cueGroups.forEach(group=>group.remove());cueGroups.length=0;cueClips.length=0;cueLaneMap.length=0;cueTrackItems.length=0;
    packSubtitleTracks(cues).forEach((indices,lane)=>{
      const group=document.createElement('section');group.className='ae-subtitle-group ae-subtitle-lane';group.dataset.lane=String(lane);
      const row=document.createElement('div');row.className='track-row ae-subtitle-row';row.dataset.laneRow=String(lane);
      const label=document.createElement('div');label.className='track-label';
      const button=document.createElement('button');button.className='ae-subtitle-select';button.setAttribute('aria-expanded','false');button.setAttribute('aria-controls','aeLaneDetails'+lane);button.setAttribute('aria-label','展开字幕轨道 '+String(lane+1));
      button.innerHTML='<span class="ae-subtitle-arrow">›</span><span class="ae-subtitle-index">'+String(lane+1).padStart(2,'0')+'</span><span class="ae-subtitle-kind">T</span><span class="ae-subtitle-copy"><b>字幕轨道 '+String(lane+1).padStart(2,'0')+'</b><small>'+indices.length+' 句</small></span>';button.title=indices.length+' 句 · 重叠自动分轨';label.append(button);
      const eye=document.createElement('button');eye.type='button';eye.className='ae-subtitle-eye';eye.dataset.subtitleEye=String(lane);eye.setAttribute('aria-label','字幕轨道 '+String(lane+1)+' 可视性');eye.append(icon('eye'));label.classList.add('ae-subtitle-track-label');label.prepend(eye);
      eye.addEventListener('click',e=>{e.stopPropagation();const show=!indices.some(index=>cueVisibility[index]);indices.forEach(index=>cueVisibility[index]=show);applySubtitleVisibility()});
      const area=document.createElement('div');area.className='track-area';
      indices.forEach(index=>{
        const cue=cues[index],clip=document.createElement('button');clip.className='ae-subtitle-bar ae-subtitle-clip';clip.dataset.subtitle=String(index);clip.setAttribute('aria-expanded','false');clip.setAttribute('aria-controls','aeLaneDetails'+lane);clip.setAttribute('aria-label','字幕 '+String(index+1).padStart(2,'0')+' · '+cue.jp);clip.title=cue.jp+'\n'+formatTime(cue.start)+' — '+formatTime(cue.end)+'\n点击展开动画属性';
        clip.style.left=((cue.start-42)/8*100)+'%';clip.style.width=((cue.end-cue.start)/8*100)+'%';
        clip.innerHTML='<span class="ae-clip-arrow">›</span><span class="ae-clip-name"></span>';clip.querySelector('.ae-clip-name').textContent=cue.jp;
        clip.addEventListener('pointerdown',e=>e.stopPropagation());
        clip.addEventListener('click',e=>{const rect=area.getBoundingClientRect(),time=e.detail?Math.max(cue.start,Math.min(cue.end-.001,42+(e.clientX-rect.left)/rect.width*8)):null;chooseTimelineCue(index,true,time)});
        area.append(clip);cueClips[index]=clip;cueLaneMap[index]=lane;
      });
      row.append(label,area);
      const details=document.createElement('div');details.id='aeLaneDetails'+lane;details.className='ae-subtitle-details';details.hidden=true;group.append(row,details);
      button.addEventListener('click',()=>chooseTimelineCue(indices.includes(state.cue)?state.cue:indices[0]));
      area.addEventListener('pointerdown',e=>{if(e.target.closest('.ae-subtitle-clip'))return;setPlaying(false);scrub(e,area)});
      aeBody.insertBefore(group,aeBackground);cueGroups.push(group);cueTrackItems.push(indices);
    });
    cueGroups[cueLaneMap[state.cue]].querySelector('.ae-subtitle-details').append(cueEditor);cueEditor.hidden=false;
    cueCount.textContent=cues.length+' 句 · '+cueGroups.length+' 条字幕轨';
    openCue=-1;zoomTimeline();filterCueTracks();applySubtitleVisibility();
  }
  function applySubtitleVisibility(){
    $('scene').classList.toggle('ae-subtitles-hidden',!cueVisibility[state.cue]);
    cueGroups.forEach((group,lane)=>{
      const indices=cueTrackItems[lane],shown=indices.filter(index=>cueVisibility[index]).length,eye=group.querySelector('.ae-subtitle-eye');
      eye.setAttribute('aria-pressed',shown===indices.length?'true':shown===0?'false':'mixed');
      eye.title=(shown?'隐藏':'显示')+'字幕轨道 '+String(lane+1)+(shown&&shown<indices.length?'（部分可见）':'');
    });
    cueClips.forEach((clip,index)=>{clip.dataset.visible=String(cueVisibility[index]);clip.setAttribute('aria-description',cueVisibility[index]?'字幕可见':'字幕已隐藏')});
  }
  function filterCueTracks(){
    const q=$('aeTimelineSearch').value.trim().toLowerCase();
    cueClips.forEach((clip,index)=>clip.hidden=!!q&&!cues[index].jp.toLowerCase().includes(q));
    cueGroups.forEach(group=>group.hidden=![...group.querySelectorAll('.ae-subtitle-clip')].some(clip=>!clip.hidden));
  }
  function setTrackExample(mode){
    if(!['sequential','overlap'].includes(mode))return;
    saveCueEdit();graphMode(false);closeCueDetails();
    cues[1].start=mode==='overlap'?44.6:45.2;trackExample.value=mode;
    buildCueTracks();loadCueEdit(state.cue);state.time=cues[state.cue].start+.5;createCaption();renderFrame();
  }
  trackExample.addEventListener('change',()=>setTrackExample(trackExample.value));
  window.fxReference.packTracks=packSubtitleTracks;
  window.fxReference.setTrackExample=setTrackExample;
  buildCueTracks();
  function syncCueTimeline(){
    cueGroups.forEach((group,index)=>{group.querySelector('.ae-subtitle-row').dataset.selected=String(index===cueLaneMap[state.cue])});
    cueClips.forEach((clip,index)=>{clip.dataset.selected=String(index===state.cue);clip.setAttribute('aria-pressed',String(index===state.cue))});
    $('aeEditingCueLabel').textContent='字幕 '+String(state.cue+1).padStart(2,'0')+' · '+state.preset.name;
    $('aeCueDetailName').textContent=String(state.cue+1).padStart(2,'0')+' · '+cues[state.cue].jp+'  /  动画属性';
    if(openCue>=0&&openCue!==state.cue){if(aeTimeline.classList.contains('graph-mode'))openCueDetails(state.cue);else closeCueDetails()}
    applySubtitleVisibility();
  }
  $('aeGraphButton').addEventListener('click',()=>{if(aeTimeline.classList.contains('graph-mode'))openCueDetails(state.cue)});
  $('timelineAdd').addEventListener('click',()=>openCueDetails(state.cue));
  $('alignButton').addEventListener('click',()=>openCueDetails(state.cue));
  document.querySelector('[data-ae-workspace="animation"]').addEventListener('click',()=>openCueDetails(state.cue));
  document.querySelector('[data-ae-workspace="default"]').addEventListener('click',closeCueDetails);
  document.addEventListener('keydown',e=>{if(!/INPUT|TEXTAREA|SELECT|BUTTON/.test(e.target.tagName)&&!document.querySelector('dialog[open]')&&/^[psrtu]$/i.test(e.key))openCueDetails(state.cue)},true);
  loadCueEdit(0);cueTimelineReady=true;renderFrame();syncCueTimeline();zoomTimeline();
'''
source = source.replace('\n})();\n</script>', '\n'+cue_bridge+'\n})();\n</script>',1)

# Review refinements: normal row density, two preset views, AE timeline graph dock.
source = source.replace('<button data-ae-workspace="graph">曲线</button>','',1)
source = source.replace("$('zoomValue').textContent=$('timelineZoom').value+'%';", "document.querySelector('.timeline').style.setProperty('--ae-controls-width',label+'px');$('zoomValue').textContent=$('timelineZoom').value+'%';",1)
polish_css = r'''
.ae .timeline-toolbar{padding-left:0;padding-right:9px;gap:9px}
.ae-track-tools{display:flex;align-items:center;gap:7px;flex:none;width:var(--ae-controls-width,540px);height:30px;padding:0 8px 0 9px;border-right:1px solid #161616}
.ae .ae-track-tools .pr-sequence-time{min-width:94px;flex:none}
.ae .ae-track-tools .ae-timeline-search{width:auto;max-width:155px;min-width:45px;flex:1}
.ae .ae-track-tools #aeGraphButton{margin-left:auto;flex:none;border:1px solid transparent}
.ae .ae-track-tools #aeGraphButton.active{border-color:#426c8a}
.ae #aeEffectsPanel>summary{color:#c4c4c4}
.ae #aeEffectsPanel>summary #importButton{margin-left:auto;color:#aaa;font-size:9px;padding:2px 6px;border:1px solid #444;background:#2c2c2c}
.ae #aeEffectsPanel>summary:after{display:none}
.ae #aeEffectsPanel .library-search{padding:5px 8px}
.ae #aeEffectsPanel .searchbox{height:24px;border:1px solid #404040;border-radius:2px;padding:2px 6px}
.ae #aeEffectsPanel .searchbox:focus-within{border-color:#5388ad}
.ae #aeEffectsPanel .pr-source-tabs{height:29px;gap:16px;margin:0 8px;padding:0;border-bottom:1px solid #363636}
.ae #aeEffectsPanel .pr-source-tabs .tab{font-size:10px;color:#929292}
.ae #aeEffectsPanel .pr-source-tabs .tab.active{color:#c7dded}
.ae #aeEffectsPanel .pr-source-tabs .tab.active:after{background:#4b9bd6;bottom:0;height:2px}
.ae #aeEffectsPanel .filters{display:flex;flex-direction:row;flex-wrap:wrap;gap:4px;margin:8px 8px 4px}
.ae #aeEffectsPanel .filter{padding:2px 7px;min-height:22px;font-size:9px;border:1px solid transparent;background:none;color:#999;border-radius:2px}
.ae #aeEffectsPanel .filter:before,.ae #aeEffectsPanel .filter:after{display:none}
.ae #aeEffectsPanel .filter:hover{background:#333;color:#c4c4c4}
.ae #aeEffectsPanel .filter.active{background:#334654;border-color:#4a667a;color:#cee1ee}
.ae #aeEffectsPanel .library-meta{height:29px;padding:0 8px;display:flex;align-items:center;gap:4px}
.ae #aeEffectsPanel #presetCount{font-size:9px;color:#898989;white-space:nowrap}
.ae-preset-views{display:flex;align-items:center;gap:1px;margin-left:auto;border:1px solid #414141;background:#1c1c1c;border-radius:2px;padding:1px}
.ae-preset-views button{height:21px;gap:3px;padding:0 5px;font-size:9px;color:#929292}
.ae-preset-views button svg{width:12px;height:12px}
.ae-preset-views button[aria-pressed="true"]{background:#3d4d59;color:#cce1ef}
.ae #aeEffectsPanel .preset-grid{padding:3px 8px 6px;max-height:204px;scrollbar-gutter:stable;gap:1px}
.ae #aeEffectsPanel .preset{height:25px;min-height:25px;padding:0 6px;border:1px solid transparent;box-shadow:none}
.ae #aeEffectsPanel .preset:before{margin-right:7px;flex:none}
.ae #aeEffectsPanel .preset-info{padding:0;flex:1;min-width:0}
.ae #aeEffectsPanel .preset-info b{font-size:10px;line-height:23px;min-width:0}
.ae #aeEffectsPanel .preset-info small{display:block;font-size:8px;color:#7e7e7e}
.ae #aeEffectsPanel .preset.selected{background:#344552;border-color:#4e6a7e}
.ae #aeEffectsPanel .preset.selected .preset-info b{color:#d2e3ee}
.ae #aeEffectsPanel .preset-check{display:none}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset-grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:6px;max-height:248px;padding:4px 8px 8px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset{display:block;height:91px;min-height:91px;padding:0;background:#282c31;border:1px solid #41474d;border-radius:2px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset:before{display:none}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset .thumb{display:flex;height:62px;width:100%;border-bottom:1px solid #373d44}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset .thumb>span{font-size:20px;letter-spacing:2px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset .thumb.small-text>span{font-size:15px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset .thumb:before{font-size:13px;letter-spacing:2px;left:4px;top:4px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset-info{display:flex;padding:0 5px;height:27px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset-info b{font-size:9px;line-height:25px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset-info small{display:none}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset.selected{border-color:#6399c0;background:#344552}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset:hover{border-color:#7893a6}
@media(max-width:1100px){.ae .ae-track-tools{gap:5px;padding-left:7px;padding-right:6px}.ae .ae-track-tools .pr-sequence-time{font-size:12px;min-width:94px}.ae .ae-track-tools .ae-timeline-search{min-width:35px}.ae .ae-track-tools .iconbtn{width:21px}}
@media(max-width:620px){.ae .timeline-toolbar{gap:5px;padding-right:5px}.ae .ae-track-tools{gap:4px;padding-left:7px;padding-right:5px}.ae .ae-track-tools .pr-sequence-time{font-size:11px;min-width:91px}.ae .ae-track-tools .ae-timeline-search{display:none}.ae .ae-track-tools .iconbtn{width:19px}}
@media(prefers-reduced-motion:reduce){.ae #aeEffectsPanel .preset .thumb span{animation:none!important}}
'''
source = source.replace('</style>',polish_css+'\n</style>',1)
polish_bridge = r'''
  const aeTrackTools=document.createElement('div');aeTrackTools.className='ae-track-tools';aeTrackTools.setAttribute('aria-label','时间轴属性区工具');
  aeTrackTools.append($('sequenceTimecode'),aeSearch,$('snapButton'),$('timelineAdd'),$('aeGraphButton'));aeToolbar.prepend(aeTrackTools);
  $('aeGraphButton').title='图表编辑器 (Shift+F3)';zoomTimeline();
  const effectPanel=$('aeEffectsPanel'),effectSummary=effectPanel.querySelector('summary');
  effectSummary.append($('importButton'));$('importButton').textContent='导入';$('importButton').setAttribute('aria-label','导入模板');$('importButton').addEventListener('click',e=>e.stopPropagation());
  effectPanel.insertBefore($('importFile'),effectSummary.nextSibling);effectPanel.querySelector('.ae-template-import').remove();
  effectPanel.querySelectorAll('[data-category]').forEach(button=>button.textContent=({'全部':'全部','基础':'基础','歌词':'歌词','复杂':'特效'})[button.dataset.category]);
  const presetViews=document.createElement('div');presetViews.className='ae-preset-views';presetViews.setAttribute('role','group');presetViews.setAttribute('aria-label','预设显示方式');
  presetViews.innerHTML='<button data-preset-view="list" aria-label="列表视图" aria-pressed="true" title="列表视图"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.2"><path d="M5 4h9M5 8h9M5 12h9M1 4h1M1 8h1M1 12h1"/></svg>列表</button><button data-preset-view="preview" aria-label="预览视图" aria-pressed="false" title="预览视图"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.2"><path d="M2 2h5v5H2zM9 2h5v5H9zM2 9h5v5H2zM9 9h5v5H9z"/></svg>预览</button>';
  effectPanel.querySelector('.library-meta').lastElementChild.replaceWith(presetViews);effectPanel.dataset.presetView='list';
  presetViews.querySelectorAll('button').forEach(button=>button.addEventListener('click',()=>{
    effectPanel.dataset.presetView=button.dataset.presetView;
    presetViews.querySelectorAll('button').forEach(item=>item.setAttribute('aria-pressed',String(item===button)));
  }));
'''
source = source.replace('\n})();\n</script>', '\n'+polish_bridge+'\n})();\n</script>',1)

# Match the supplied 1916 x 343 AE timeline reference and keep one transform editor.
source = source.replace("label=parseFloat(getComputedStyle(body).getPropertyValue('--label-width'));", "label=innerWidth>900?Math.round(innerWidth*532/1916)-1:Math.max(213,Math.round(body.clientWidth*.34));body.style.setProperty('--label-width',label+'px');",1)
reference_css = r'''
@media(min-width:901px){.ae .workspace{grid-template-rows:minmax(0,1fr) 343px}}
.ae .workspace{padding-left:0;padding-right:0}
.ae .timeline{background:#232323;font-family:"Segoe UI","Microsoft YaHei UI",sans-serif;font-size:11px;border-bottom:0}
.ae .workspace>.timeline{border-bottom:0}
.ae .timeline-toolbar{height:64px;min-height:64px;padding-top:25px;background:#232323;position:relative;border-bottom:0}
.ae .timeline-toolbar:before{font-size:11px;top:5px;left:24px;letter-spacing:0}
.ae .ae-track-tools{height:38px;padding-left:9px;padding-right:16px;border-right:0;gap:8px}
.ae .ae-track-tools .pr-sequence-time{min-width:104px;font-size:13px;line-height:15px}
.ae .ae-track-tools .pr-sequence-time:after{font-size:10px;line-height:12px;margin-top:0}
.ae .ae-track-tools .ae-timeline-search{height:20px;max-width:244px;padding:0 5px;border-color:#333;border-radius:2px;background:#161616}
.ae .ae-track-tools .iconbtn{width:16px;height:20px;background:none;border:0;border-radius:0;color:#999}
.ae .ae-track-tools .iconbtn svg{width:15px;height:15px}
.ae .ae-track-tools #aeGraphButton{margin-left:auto;border:0}
.ae .ae-track-tools #aeGraphButton.active{background:#343434;color:#48a7e3;border:0}
.ae .ae-track-tools #snapButton{margin-left:5px}
.ae .ae-track-tools #timelineAdd{margin-left:2px}
.ae .timeline-body{background:linear-gradient(to right,#232323 var(--label-width),#313131 var(--label-width));scrollbar-gutter:stable;scrollbar-width:thin}
.ae .timeline-body::-webkit-scrollbar{width:10px;height:8px}
.ae .timeline-body::-webkit-scrollbar-track{background:#232323}
.ae .timeline-body::-webkit-scrollbar-thumb{background:#555;border:2px solid #232323}
.ae .ruler-row .track-label{height:19px;background:#333;border-right:2px solid #141414;border-bottom:1px solid #191919}
.ae .ae-cache-range{height:19px;background:#5f5f5f;border-bottom:3px solid #10c020;box-shadow:inset 0 -4px #292929}
.ae .ae-time-header{position:absolute;left:var(--ae-controls-width);right:12px;top:0;bottom:0;overflow:hidden;pointer-events:none;background:#232323}
.ae .ae-time-overview{position:absolute;left:0;right:0;top:34px;height:9px;background:#666;border:1px solid #303030;border-radius:4px}
.ae .ae-time-overview:before,.ae .ae-time-overview:after{content:"";position:absolute;top:-1px;bottom:-1px;width:6px;background:#2999e9;border:1px solid #0c0c0c;border-radius:3px}
.ae .ae-time-overview:before{left:-1px}.ae .ae-time-overview:after{right:-1px}
.ae .ae-time-header #ruler{position:absolute;left:0;top:44px;height:21px;background-color:#232323;background-size:auto 5px;background-repeat:repeat-x;background-image:repeating-linear-gradient(90deg,#7e7e7e 0 1px,transparent 1px 8px);background-position:left bottom;border:0;pointer-events:auto}
.ae .ae-time-header #ruler .tick{font:10px "Segoe UI",sans-serif;color:#b7b7b7;line-height:15px;padding-left:2px}
.ae .ae-ruler-indicator{position:absolute;top:49px;width:10px;height:12px;margin-left:-5px;background:#2999e9;clip-path:polygon(0 0,100% 0,100% 55%,50% 100%,0 55%);pointer-events:none}
.ae .playhead{top:0;bottom:0;background:#329edf;width:1px}
.ae .playhead:before{display:none}
.ae .track-label,.ae .track-label.child,.ae .track-label.grandchild,.ae .track-area,.ae .ae-subtitle-row .track-label,.ae .ae-subtitle-row .track-area,.ae .track-row[data-track="source"] .track-label,.ae .track-row[data-track="source"] .track-area{height:20px;font-size:11px}
.ae .track-label{background:#262626;border-bottom:1px solid #222;border-right:2px solid #141414}
.ae .track-area,.ae .ae-property-row .track-area,.ae .ae-property-row:nth-of-type(even) .track-area{background:#343434;background-image:none;border-bottom:1px solid #222}
.ae .ae-subtitle-row .track-label,.ae .ae-subtitle-row[data-selected="true"] .track-label{background:#303030}
.ae .ae-subtitle-row .track-area{background:#313131}
.ae .ae-subtitle-select{height:19px;grid-template-columns:15px 25px 15px minmax(0,1fr)}
.ae .ae-subtitle-copy b{font-size:11px;line-height:19px;color:#c2c2c2}
.ae .ae-subtitle-copy small{font-size:9px}
.ae .ae-subtitle-row .ae-subtitle-bar,.ae .ae-layer-row .track-bar{height:16px;top:2px;font-size:11px;line-height:14px;border-radius:0}
.ae .ae-subtitle-row .ae-subtitle-clip[data-selected="true"]{background:#b79a9a;border-top-color:#cdb2b2}
.ae .ae-subtitle-row .ae-subtitle-clip[data-selected="false"]{background:#a58d8d;border-top-color:#b8a0a0}
.ae .ae-cue-title{display:none}
.ae .ae-subtitle-details{border-left:0}
.ae .ae-group-info{height:19px;padding-left:90px;padding-right:0;position:relative;font-size:11px;gap:14px}
.ae .ae-group-info .reset{position:absolute;left:calc(var(--label-width)*.5);font-size:11px;margin-left:0}
.ae .ae-property-info{height:19px;display:block;padding:0;position:relative}
.ae .ae-property-info>span:first-child{display:none}
.ae .ae-property-info .ae-chrono{position:absolute;left:calc(var(--label-width)*.246);top:0;height:19px;width:14px}
.ae .ae-property-info .ae-property-kind{position:absolute;left:calc(var(--label-width)*.28);top:1px;width:12px;height:16px;font-size:10px;color:#929292;display:flex;align-items:center}
.ae .ae-property-info>.track-name{position:absolute;left:calc(var(--label-width)*.312);top:0;line-height:19px;max-width:calc(var(--label-width)*.18);overflow:hidden;white-space:nowrap;font-size:11px!important}
.ae .ae-property-values{position:absolute;left:calc(var(--label-width)*.5);top:0;height:19px;gap:3px}
.ae .ae-property-values input{font:11px "Segoe UI",sans-serif;color:#45a6e8;width:43px}
.ae .ae-property-info .ae-expression{position:absolute;left:calc(var(--label-width)*.79);top:0;height:19px;line-height:19px;font-size:17px}
.ae .ae-property-row.selected .track-label,.ae .ae-property-row:hover .track-label{background:#262626}
.ae .ae-property-row.selected .track-area{background:#343434}
.ae .diamond{width:6px;height:6px;top:7px;background:#a6a6a6}
.ae .diamond.selected{background:#30a4f2}
.ae .ae-layer-info{height:19px;grid-template-columns:65px 12px 19px minmax(50px,1fr) 130px;gap:4px}
.ae .ae-layer-info .ae-layer-mode{display:none}
.ae .ae-layer-info.header{height:18px;font-size:10px;line-height:18px}
.ae .ae-layer-info.header .ae-layer-name{font-size:11px}
.ae .ae-layer-name .track-name{font-size:11px;line-height:19px}
.ae .ae-layer-name{height:19px;line-height:19px}
.ae .ae-switch-more{font-size:11px;height:18px;display:flex;align-items:center}
.ae .ae-switch-more svg{width:125px;height:14px;stroke:#969696;fill:none;stroke-width:1}
.ae .ae-parent select{font-size:11px;width:91px}
.ae .ae-parent{font-size:11px;gap:8px}
.ae .wave-row .track-label,.ae .wave-area{height:20px}
.ae .timeline.graph-mode .ae-graph-region{top:19px}
.ae .timeline-footer{height:16px;min-height:16px;padding:0;background:#232323;position:relative;display:block;font-size:10px}
.ae-footer-properties{position:absolute;left:0;top:0;width:var(--ae-controls-width);height:16px;display:flex;align-items:center;gap:7px;padding:0 5px}
.ae .ae-footer-properties #aeModesButton{position:absolute;left:50%;width:134px;height:15px;top:0;border:1px solid #3b3b3b;font-size:10px!important;color:#999;padding:0}
.ae .ae-footer-properties #alignButton{font-size:9px;height:16px;padding:0}
.ae .ae-footer-properties .ae-track-example{height:16px;font-size:9px;max-width:95px;padding:0 2px;border-color:#3c3c3c}
.ae-footer-zoom{position:absolute;left:calc(var(--ae-controls-width) + 6px);top:0;height:16px;display:flex;align-items:center;gap:6px;font:9px "Segoe UI",sans-serif;color:#888}
.ae .ae-footer-zoom #timelineZoom{width:67px;height:2px}
.ae .ae-footer-zoom #zoomValue{font-size:9px;min-width:24px}
.ae .timeline-footer>:not(.ae-footer-properties):not(.ae-footer-zoom){display:none}
.ae #aeEffectsPanel>summary #importButton{padding:0;color:#999;border:0;background:none;font-size:10px}
.ae #aeEffectsPanel .library-search{padding:2px 8px 5px}
.ae #aeEffectsPanel .searchbox{height:20px;border-color:#393939;border-radius:0;background:#191919;padding:1px 5px}
.ae #aeEffectsPanel .searchbox:focus-within{border-color:#626262}
.ae #aeEffectsPanel .pr-source-tabs{height:25px;margin:0;padding:0 8px;gap:17px;border-bottom:0}
.ae #aeEffectsPanel .pr-source-tabs .tab{font-size:9px;color:#929292}
.ae #aeEffectsPanel .pr-source-tabs .tab.active{color:#c2c2c2}
.ae #aeEffectsPanel .pr-source-tabs .tab.active:after{height:1px;background:#b1b1b1;bottom:2px}
.ae #aeEffectsPanel .filters{display:flex;flex-direction:column;gap:0;margin:1px 8px}
.ae #aeEffectsPanel .filter{border:0;border-radius:0;min-height:21px;padding:2px 0;font-size:10px;background:none;color:#aaa;border-bottom:1px solid #2b2b2b}
.ae #aeEffectsPanel .filter:not([data-category="全部"]){padding-left:12px}
.ae #aeEffectsPanel .filter:before{display:block;content:"›";font-size:15px;width:10px;color:#999}
.ae #aeEffectsPanel .filter[data-category="全部"]:before{content:"⌄"}
.ae #aeEffectsPanel .filter svg{width:12px;height:12px}
.ae #aeEffectsPanel .filter.active{background:#3b3b3b;color:#c4c4c4;border-color:#2b2b2b}
.ae #aeEffectsPanel .filter:hover{background:#333}
.ae #aeEffectsPanel .library-meta{height:25px;padding:0 8px 0 23px}
.ae-preset-views{border:0;background:none;border-radius:0;padding:0;gap:2px}
.ae-preset-views button{padding:0 3px;height:19px;color:#999}
.ae-preset-views button[aria-pressed="true"]{background:#464646;color:#ccc}
.ae #aeEffectsPanel .preset-grid{padding:0 8px 4px 23px;max-height:166px;gap:0}
.ae #aeEffectsPanel .preset{height:21px;min-height:21px;padding:0 4px;border:0;border-radius:0;background:none}
.ae #aeEffectsPanel .preset-info b{font-size:10px;line-height:21px;color:#aaa}
.ae #aeEffectsPanel .preset-info small{display:none}
.ae #aeEffectsPanel .preset.selected{border:0;background:#424242;box-shadow:none}
.ae #aeEffectsPanel .preset.selected .preset-info b{color:#c2c2c2}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset-grid{padding:3px 8px 7px;gap:5px;max-height:230px}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset{background:#252525;border-color:#414141;border-radius:0}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset .thumb{border-color:#393939}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset.selected{border:1px solid #929292;background:#3b3b3b}
.ae #aeEffectsPanel[data-preset-view="preview"] .preset:hover{border-color:#737373}
.ae #aeEffectsPanel .preset .thumb span{animation:none!important}
@media(max-width:1700px){.ae .ae-layer-info{grid-template-columns:58px 11px 17px minmax(45px,1fr) 75px;gap:3px}.ae .ae-switch-more svg{width:73px}.ae .ae-property-values input{width:40px}}
@media(max-width:1400px){.ae .ae-layer-info{grid-template-columns:55px 11px 17px minmax(45px,1fr);gap:3px}.ae .ae-switch-more{display:none}.ae .ae-property-info .ae-property-kind{display:none}}
@media(max-width:1100px){.ae .ae-layer-info{grid-template-columns:52px 10px 16px minmax(40px,1fr);gap:2px}.ae .ae-property-values input{width:37px}.ae .ae-track-tools{gap:5px;padding-left:7px;padding-right:9px}.ae .ae-track-tools .pr-sequence-time{min-width:94px;font-size:12px}.ae .ae-track-tools .ae-timeline-search{min-width:25px}.ae .ae-track-tools .iconbtn{width:16px}.ae .ae-time-header #ruler .tick{font-size:9px}}
@media(max-width:900px){.ae .workspace{grid-template-rows:420px 343px auto}}
@media(max-width:620px){.ae .workspace{grid-template-rows:360px 343px 330px auto}.ae .ae-layer-info{grid-template-columns:43px 9px 14px minmax(40px,1fr);gap:2px}.ae .ae-parent{display:none}.ae .ae-property-info>.track-name{left:29%;font-size:9px!important;max-width:27%}.ae .ae-property-values{left:57%;gap:0}.ae .ae-property-values input{width:30px;font-size:9px}.ae .ae-property-info .ae-expression{left:90%}.ae .ae-property-info .ae-property-kind{display:none}.ae .ae-property-info .ae-chrono{left:20%}.ae .ae-group-info{padding-left:35px}.ae .ae-track-tools .pr-sequence-time{font-size:11px;min-width:91px}.ae .ae-track-tools{gap:5px;padding-left:7px;padding-right:6px}.ae .ae-track-tools .ae-timeline-search{display:none}.ae .ae-track-tools .iconbtn{width:16px}.ae .ae-footer-properties #aeModesButton{left:46%;width:110px;font-size:9px!important}.ae .ae-footer-properties .ae-track-example{max-width:65px;font-size:8px}.ae .ae-footer-properties #alignButton{display:none}}
'''
source = source.replace('</style>',reference_css+'\n</style>',1)
reference_bridge = r'''
  // Retain canonical values and event handlers, but remove duplicate visible controls.
  const transformControls=$('positionX').closest('.pr-fx-group');transformControls.hidden=true;transformControls.setAttribute('aria-hidden','true');
  $('opacity').closest('.pr-fx-row').hidden=true;
  const blendGroup=$('blendMode').closest('.pr-fx-group');blendGroup.querySelector('.pr-group-title').childNodes.forEach(node=>{if(node.nodeType===Node.TEXT_NODE&&node.textContent.trim())node.textContent='合成'});
  document.querySelector('[data-inspector="keyframes"]').hidden=true;
  document.querySelector('.pr-curve-wrap').hidden=true;
  document.querySelector('.ae-graph-tools').prepend($('easing'));
  $('advancedControls').querySelector('summary').textContent='随机与时间偏移';
  effectPanel.querySelectorAll('[data-category]').forEach(button=>{
    button.replaceChildren(icon('folder'),document.createTextNode(({'全部':'预设','基础':'基础动画','歌词':'歌词与卡拉 OK','复杂':'复杂特效'})[button.dataset.category]));
  });
  aeRuler.querySelector('.ae-layer-name').textContent='源名称';
  document.querySelectorAll('.ae-property-info').forEach(info=>{
    const kind=document.createElement('span');kind.className='ae-property-kind';kind.textContent='▧';kind.setAttribute('aria-hidden','true');info.querySelector('.ae-chrono').after(kind);
  });
  const switchesSvg='<svg viewBox="0 0 125 14" aria-hidden="true"><g><path d="M3 1v12M0 7h6M1 3l4 8M1 11l4-8M14 2h10v10H14zM14 5h10M18 2v10M28 3l5 8 5-8M28 7h10M42 2h9M42 7h7M44 2v11M53 2l8 11M61 2l-8 11M66 3h10v9H66zM69 1v13M72 1v13"/><circle cx="84" cy="7" r="5"/><circle cx="88" cy="7" r="5"/><path d="M100 2a5 5 0 0 0 0 10V2ZM110 4l5-3 5 3v6l-5 3-5-3zM110 4l5 3 5-3M115 7v6"/></g></svg>';
  document.querySelectorAll('.ae-switch-more').forEach(item=>item.innerHTML=switchesSvg);
  document.querySelectorAll('.ae-parent').forEach(item=>item.remove());
  const timeHeader=document.createElement('div');timeHeader.className='ae-time-header';
  const overview=document.createElement('div');overview.className='ae-time-overview';timeHeader.append(overview,$('ruler'));
  const rulerHead=document.createElement('span');rulerHead.className='ae-ruler-indicator';rulerHead.setAttribute('aria-hidden','true');timeHeader.append(rulerHead);aeToolbar.append(timeHeader);
  const cacheRange=document.createElement('div');cacheRange.className='ae-cache-range';aeRuler.append(cacheRange);
  const secondsTicks=[...$('ruler').children].map((tick,i)=>{tick.textContent=(42+i)+'s';return tick.textContent});originalTicks.splice(0,originalTicks.length,...secondsTicks);
  const footer=document.querySelector('.timeline-footer'),footerProperties=document.createElement('div');footerProperties.className='ae-footer-properties';
  footerProperties.append(trackExample,$('alignButton'));footer.append(footerProperties);
  const footerZoom=document.createElement('div');footerZoom.className='ae-footer-zoom';footerZoom.append($('timelineZoom'),$('zoomValue'));footer.append(footerZoom);
  cueCount.hidden=true;
  function syncReferenceRuler(){
    const line=$('playhead').getBoundingClientRect(),header=timeHeader.getBoundingClientRect();rulerHead.style.left=(line.left-header.left)+'px';
    $('ruler').style.transform='translateX('+(-aeBody.scrollLeft)+'px)';
  }
  aeBody.addEventListener('scroll',syncReferenceRuler,{passive:true});
  new MutationObserver(syncReferenceRuler).observe($('timecode'),{childList:true,subtree:true});
  new ResizeObserver(syncReferenceRuler).observe(aeBody);
  zoomTimeline();syncReferenceRuler();
'''
source = source.replace('\n})();\n</script>', '\n'+reference_bridge+'\n})();\n</script>',1)
control_css = r'''
.ae .pr-fx-row{grid-template-columns:10px 18px minmax(0,1fr) minmax(78px,1fr) 18px;column-gap:4px}
.ae .pr-fx-row .pr-stopwatch{width:18px;height:18px;min-width:18px;position:relative}
.ae .pr-fx-row>label:not(.switch-label){min-width:0;overflow:hidden;text-overflow:ellipsis}
.ae .pr-fx-row .value-pair{min-width:0}
.ae .ae-subtitle-track-label{position:relative}
.ae .ae-subtitle-eye{position:absolute;left:3px;top:1px;width:16px;height:18px;padding:0;z-index:2;color:#aaa}
.ae .ae-subtitle-eye svg{width:12px;height:12px}
.ae .ae-subtitle-eye[aria-pressed="false"]{opacity:.3}
.ae .ae-subtitle-eye[aria-pressed="mixed"]{opacity:.65}
.ae .ae-subtitle-eye:focus-visible{outline:1px solid #6f9bbd;outline-offset:-1px}
.ae .ae-subtitle-track-label .ae-subtitle-select{padding-left:22px}
.ae .ae-subtitle-copy b{min-width:0}
.ae .ae-subtitle-copy small{flex:none}
.ae .ae-subtitle-clip[data-visible="false"]{opacity:.4}
.ae #scene.ae-subtitles-hidden #captionGroup,.ae #scene.ae-subtitles-hidden #particles,.ae #scene.ae-subtitles-hidden #pathOverlay{display:none!important}
'''
source = source.replace('</style>',control_css+'\n</style>',1)
(root / 'fx-animation-editor-ae.html').write_text(source,encoding='utf-8')
runtime=source.split('<script>',1)[1].split('</script>',1)[0]
(root / 'fx-ae-runtime.js').write_text(runtime,encoding='utf-8')
print(root / 'fx-animation-editor-ae.html')
print(f'{len(source.encode("utf-8"))} bytes before native newline conversion')
