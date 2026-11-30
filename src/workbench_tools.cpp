// SPDX-License-Identifier: ISC
#include "workbench_tools.h"
#include "workbench_process.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace workbench {
namespace {
struct Spec {
	std::string_view name, minimum;
	std::vector<std::string> args; // arguments that print the version
};
Spec const& Of(Tool tool) {
	static std::map<Tool, Spec> const specs{
		{Tool::YtDlp, {"yt-dlp", "2025.11.12", {"--version"}}},
		{Tool::Ffmpeg, {"ffmpeg", "", {"-version"}}},
		{Tool::Ffprobe, {"ffprobe", "", {"-version"}}},
		{Tool::Deno, {"deno", "2.3.0", {"--version"}}},
		{Tool::Node, {"node", "22.0.0", {"--version"}}},
		{Tool::QuickJs, {"qjs", "2023-12-09", {"-h"}}},
	};
	return specs.at(tool);
}

// The numbers of a version, in order: "v22.1.0" and "2025.11.12" and "2023-12-09" all compare part by part.
std::vector<long> Numbers(std::string_view text) {
	std::vector<long> numbers;
	for (size_t i = 0; i < text.size();) {
		if (!std::isdigit(static_cast<unsigned char>(text[i]))) { ++i; continue; }
		long value = 0;
		while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) value = value * 10 + (text[i++] - '0');
		numbers.push_back(value);
		if (i < text.size() && text[i] != '.' && text[i] != '-') break;
	}
	return numbers;
}

// The version in a tool's output, or empty when it does not look like this tool.
std::string Version(Tool tool, std::vector<std::string> const& lines) {
	std::string first = lines.empty() ? "" : lines.front();
	auto after = [&](std::string_view prefix) -> std::string {
		if (first.rfind(prefix, 0) != 0) return {};
		std::istringstream rest(first.substr(prefix.size()));
		std::string word;
		rest >> word;
		return word;
	};
	switch (tool) {
	case Tool::YtDlp:
		return !first.empty() && std::isdigit(static_cast<unsigned char>(first[0])) ? first : std::string();
	case Tool::Ffmpeg: return after("ffmpeg version ");
	case Tool::Ffprobe: return after("ffprobe version ");
	case Tool::Deno: return after("deno ");
	case Tool::Node: return first.size() > 1 && first[0] == 'v' ? first.substr(1) : std::string();
	case Tool::QuickJs:
		for (auto const& line : lines)
			for (std::string_view prefix : {"QuickJS-ng version ", "QuickJS version "})
				if (auto at = line.find(prefix); at != line.npos) {
					// QuickJS-NG counts its own versions, all of which are supported.
					auto word = line.substr(at + prefix.size());
					return std::string(prefix == "QuickJS-ng version " ? "ng " : "") + word.substr(0, word.find(' '));
				}
		return {};
	}
	return {};
}

bool OlderThan(std::string const& version, std::string_view minimum) {
	if (minimum.empty() || version.rfind("ng ", 0) == 0) return false;
	return Numbers(version) < Numbers(minimum);
}

bool Executable(Path const& path) {
	std::error_code ec;
	if (!std::filesystem::is_regular_file(path, ec)) return false;
#ifdef _WIN32
	return true;
#else
	return access(path.c_str(), X_OK) == 0;
#endif
}
}

std::string_view ToolName(Tool tool) { return Of(tool).name; }
std::string_view ToolMinimum(Tool tool) { return Of(tool).minimum; }

Path FindOnPath(std::string_view name) {
	auto value = std::getenv("PATH");
	if (!value) return {};
#ifdef _WIN32
	char separator = ';';
	std::string file = std::string(name) + ".exe";
#else
	char separator = ':';
	std::string file(name);
#endif
	std::string_view rest(value);
	while (!rest.empty()) {
		auto end = rest.find(separator);
		auto folder = rest.substr(0, end);
		rest = end == rest.npos ? std::string_view() : rest.substr(end + 1);
		if (folder.empty()) continue; // an empty entry would mean the working folder, which is never searched
		Path candidate = Path(std::string(folder)) / file;
		if (candidate.is_absolute() && Executable(candidate)) return candidate;
	}
	return {};
}

ToolStatus CheckTool(Tool tool, Path const& chosen, std::stop_token stop) {
	auto const& spec = Of(tool);
	ToolStatus status;
	status.tool = tool;
	status.chosen = !chosen.empty();
	status.path = status.chosen ? chosen : FindOnPath(spec.name);
	if (status.path.empty()) {
		status.problem = std::string(spec.name) + " was not found on the search path.";
		return status;
	}
	if (!status.path.is_absolute() || !Executable(status.path)) {
		status.problem = status.path.string() + " is not a program that can be run.";
		return status;
	}
	ProcessOptions options;
	options.argv = {status.path.string()};
	options.argv.insert(options.argv.end(), spec.args.begin(), spec.args.end());
	options.folder = status.path.parent_path();
	options.timeout = std::chrono::seconds(20);
	options.keep_lines = 20;
	try {
		auto result = RunProcess(options, stop);
		if (result.cancelled) { status.problem = "The check was cancelled."; return status; }
		if (result.timed_out) { status.problem = status.path.string() + " did not answer within 20 seconds."; return status; }
		auto lines = result.output;
		lines.insert(lines.end(), result.errors.begin(), result.errors.end());
		status.version = Version(tool, lines);
		// QuickJS prints its help and exits with 1.
		if (!result.Succeeded() && !(tool == Tool::QuickJs && !status.version.empty())) {
			status.problem = status.path.string() + " failed when asked for its version (exit code " + std::to_string(result.exit_code) + ").";
			return status;
		}
	}
	catch (std::exception const& e) {
		status.problem = e.what();
		return status;
	}
	if (status.version.empty())
		status.problem = status.path.string() + " does not report a version of " + std::string(spec.name) + ".";
	else if (OlderThan(status.version, spec.minimum))
		status.problem = std::string(spec.name) + " " + status.version + " is older than " + std::string(spec.minimum) + ", the oldest that works.";
	return status;
}

ToolSet CheckTools(std::map<Tool, Path> const& chosen, std::stop_token stop) {
	auto path = [&](Tool tool) { auto it = chosen.find(tool); return it == chosen.end() ? Path() : it->second; };
	ToolSet set;
	set.yt_dlp = CheckTool(Tool::YtDlp, path(Tool::YtDlp), stop);
	set.ffmpeg = CheckTool(Tool::Ffmpeg, path(Tool::Ffmpeg), stop);
	set.ffprobe = CheckTool(Tool::Ffprobe, path(Tool::Ffprobe), stop);
	// yt-dlp is told where FFmpeg is and takes ffprobe from the same folder.
	if (set.ffmpeg.Usable() && set.ffprobe.Usable() && set.ffmpeg.path.parent_path() != set.ffprobe.path.parent_path())
		set.ffprobe.problem = "ffprobe must be in the same folder as ffmpeg (" + set.ffmpeg.path.parent_path().string() + ").";
	std::vector<std::string> problems;
	for (auto tool : {Tool::Deno, Tool::Node, Tool::QuickJs}) {
		auto chosen_path = path(tool);
		// A runtime the user chose is the only one used.
		bool any_chosen = std::any_of(chosen.begin(), chosen.end(), [](auto const& item) {
			return item.first == Tool::Deno || item.first == Tool::Node || item.first == Tool::QuickJs; });
		if (any_chosen && chosen_path.empty()) continue;
		auto status = CheckTool(tool, chosen_path, stop);
		if (status.Usable()) { set.runtime = status; return set; }
		problems.push_back(status.problem);
		if (set.runtime.path.empty() && !status.path.empty()) set.runtime = status;
	}
	if (set.runtime.path.empty()) set.runtime.tool = Tool::Deno;
	std::string text = "No JavaScript runtime for YouTube can be used:";
	for (auto const& problem : problems) text += " " + problem;
	set.runtime.problem = text;
	return set;
}

std::vector<std::string> ToolSet::Arguments() const {
	std::vector<std::string> args{"--no-remote-components", "--no-js-runtimes"};
	if (runtime.Usable()) {
		std::string name = runtime.tool == Tool::QuickJs ? "quickjs" : std::string(ToolName(runtime.tool));
		args.insert(args.end(), {"--js-runtimes", name + ":" + runtime.path.string()});
	}
	if (ffmpeg.Usable()) args.insert(args.end(), {"--ffmpeg-location", ffmpeg.path.parent_path().string()});
	return args;
}
}
