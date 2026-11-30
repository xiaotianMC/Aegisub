// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

#include <map>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace workbench {
// The external tools downloads need. They are the user's own: found on the search path or chosen by path, never
// shipped or updated by the application.
enum class Tool { YtDlp, Ffmpeg, Ffprobe, Deno, Node, QuickJs };
std::string_view ToolName(Tool tool);       // the program's name, as on the search path
std::string_view ToolMinimum(Tool tool);    // the oldest version accepted, empty when any is
struct ToolStatus {
	Tool tool = Tool::YtDlp;
	Path path;            // empty when not found
	std::string version;  // as the tool reports it
	bool chosen = false;  // the user chose this path rather than it being found
	std::string problem;  // why it cannot be used; empty when it can
	bool Usable() const { return !path.empty() && problem.empty(); }
};
// The first executable file of that name in the search path (on Windows, with .exe), or empty.
Path FindOnPath(std::string_view name);
// Runs the tool to read its version. A chosen path is used as it is; otherwise the search path is looked in.
ToolStatus CheckTool(Tool tool, Path const& chosen = {}, std::stop_token stop = {});

struct ToolSet {
	ToolStatus yt_dlp, ffmpeg, ffprobe;
	// The JavaScript runtime yt-dlp needs for YouTube: a chosen one, else the first usable of Deno, Node and
	// QuickJS. Its problem lists what was looked for when none is usable.
	ToolStatus runtime;
	bool Ready() const { return yt_dlp.Usable() && ffmpeg.Usable() && ffprobe.Usable(); }
	// yt-dlp arguments naming exactly this runtime and FFmpeg, with no remote components.
	std::vector<std::string> Arguments() const;
};
ToolSet CheckTools(std::map<Tool, Path> const& chosen = {}, std::stop_token stop = {});
}
