[Files]
DestDir: {commontemplates}; Source: template.ass; DestName: Aegisub Workbench.ass; Tasks: fileassoc

[Registry]
; File type registration
; Only when the fileassoc task is chosen (Q01), under Aegisub Workbench's own ProgIDs. Classes\Applications\aegisub.exe
; is left out: it is named after the executable, so an installed Aegisub owns it too.
; Class for general subtitle formats
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub subtitle file"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10101"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Subtitle.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .ass files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub Advanced SSA subtitles"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10102"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.ASSA.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .ssa files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub SubStation Alpha subtitles"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10103"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.SSA.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .srt files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub SubRip text subtitles"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10104"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.SRT.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .ttxt files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub MPEG-4 timed text"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10105"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.TTXT.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .mks files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub Matroska subtitles"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10106"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.MKS.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for .txt files
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub raw text file"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10107"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.TXT.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for undecideable media file types
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Media.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub media file"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Media.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Media.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10108"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Media.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Media.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Media.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Media.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for audio file types
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub audio file"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10109"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Audio.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Class for video file types
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Video.1"; ValueType: string; ValueName: ""; ValueData: "Aegisub video file"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Video.1"; ValueType: dword; ValueName: "EditFlags"; ValueData: $af0; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Video.1"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "@{app}\aegisub.exe,-10110"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Video.1\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\aegisub.exe,0"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\AegisubWorkbench.Video.1\shell"; ValueType: string; ValueName: ""; ValueData: "open"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Video.1\shell\open"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\AegisubWorkbench.Video.1\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\aegisub.exe"" ""%L"""; Flags: uninsdeletekey; Tasks: fileassoc
; Default Programs registration
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities"; ValueType: none; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "@{app}\aegisub.exe,-10001"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: none; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: string; ValueName: ".ass"; ValueData: "AegisubWorkbench.ASSA.1"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: string; ValueName: ".ssa"; ValueData: "AegisubWorkbench.SSA.1"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: string; ValueName: ".srt"; ValueData: "AegisubWorkbench.SRT.1"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: string; ValueName: ".ttxt"; ValueData: "AegisubWorkbench.TTXT.1"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\AegisubWorkbench\Capabilities\FileAssociations"; ValueType: string; ValueName: ".mks"; ValueData: "AegisubWorkbench.MKS.1"; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\RegisteredApplications"; ValueType: string; ValueName: "Aegisub Workbench"; ValueData: "SOFTWARE\AegisubWorkbench\Capabilities"; Flags: uninsdeletevalue; Tasks: fileassoc
; Default handler for .ass
; Only register us as owner of the type if there isn't one already. Windows XP doesn't cooperate well when a type has no owner,
; even if everything else exists. If it already has an owner, use some other UI to take over ownership if the user desires.
; Only set perceived types for the main text-based subtitle formats.
; We only have a template file for .ass, that's the primary subtitle format.
; Register us as a valid ProgID for every type we can reasonably handle, and a few we might not be able to.
Root: HKLM; SubKey: "SOFTWARE\Classes\.ass"; ValueType: string; ValueData: "AegisubWorkbench.ASSA.1"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\.ass"; ValueType: string; ValueName: "PerceivedType"; ValueData: "text"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ass\AegisubWorkbench.ASSA.1"; ValueType: none; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ass\AegisubWorkbench.ASSA.1\ShellNew"; ValueType: string; ValueName: "FileName"; ValueData: "{commontemplates}\AegisubWorkbench.ass"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ass\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.ASSA.1"; Flags: uninsdeletevalue; Tasks: fileassoc
; Default handler for .ssa
Root: HKLM; SubKey: "SOFTWARE\Classes\.ssa"; ValueType: string; ValueData: "AegisubWorkbench.SSA.1"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\.ssa"; ValueType: string; ValueName: "PerceivedType"; ValueData: "text"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ssa\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.SSA.1"; Flags: uninsdeletevalue; Tasks: fileassoc
; Default handler for .srt
Root: HKLM; SubKey: "SOFTWARE\Classes\.srt"; ValueType: string; ValueData: "AegisubWorkbench.SRT.1"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\.srt"; ValueType: string; ValueName: "PerceivedType"; ValueData: "text"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.srt\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.SRT.1"; Flags: uninsdeletevalue; Tasks: fileassoc
; Default handler for .ttxt
Root: HKLM; SubKey: "SOFTWARE\Classes\.ttxt"; ValueType: string; ValueData: "AegisubWorkbench.TTXT.1"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\.ttxt"; ValueType: string; ValueName: "PerceivedType"; ValueData: "text"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ttxt\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.TTXT.1"; Flags: uninsdeletevalue; Tasks: fileassoc
; Default handler for .mks
Root: HKLM; SubKey: "SOFTWARE\Classes\.mks"; ValueType: string; ValueData: "AegisubWorkbench.MKS.1"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; SubKey: "SOFTWARE\Classes\.mks"; ValueType: string; ValueName: "PerceivedType"; ValueData: "text"; Flags: createvalueifdoesntexist; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.mks\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.MKS.1"; Flags: uninsdeletevalue; Tasks: fileassoc
; Support opening a bunch more types
Root: HKLM; Subkey: "SOFTWARE\Classes\.sub\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Subtitle.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.txt\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.TXT.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.mkv\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Video.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.mka\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.avi\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Video.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.mp3\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.mp4\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Media.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.aac\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.m4a\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.wav\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.ogg\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Media.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.avs\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Video.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.opus\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.h264\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Video.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.hevc\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Video.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.eac3\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Audio.1"; Flags: uninsdeletevalue; Tasks: fileassoc
Root: HKLM; Subkey: "SOFTWARE\Classes\.webm\OpenWithProgids"; ValueType: string; ValueName: "AegisubWorkbench.Media.1"; Flags: uninsdeletevalue; Tasks: fileassoc
