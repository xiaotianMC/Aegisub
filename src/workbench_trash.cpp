// SPDX-License-Identifier: ISC
#include "workbench_trash.h"
#include "compat.h"
#include "workbench_internal.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

#include <wx/filefn.h>
#include <wx/intl.h>
#include <wx/log.h>
#include <stdexcept>

#if !defined(wxHAS_MOVE_TO_TRASH) && defined(__WXGTK__) && defined(__linux__)
#include <gio/gio.h>
#endif

void workbench::TrashFolder(Path const& folder) {
	wxString reason;
#ifdef wxHAS_MOVE_TO_TRASH
	wxLogCollector logs;
	if (wxMoveToTrash(to_wx(folder))) return;
	reason = logs.GetMessages();
	reason.Trim();
#elif defined(__WXGTK__) && defined(__linux__)
	// Older wxGTK releases lack wxMoveToTrash. Use the same GIO operation.
	auto file = g_file_new_for_path(folder.c_str());
	GError* error = nullptr;
	auto moved = g_file_trash(file, nullptr, &error);
	g_object_unref(file);
	std::unique_ptr<GError, decltype(&g_error_free)> details(error, g_error_free);
	if (moved) return;
	if (details) reason = wxString::FromUTF8(details->message);
#endif
	auto message = _("The system could not move the folder to Trash.");
	if (!reason.empty()) message += "\n" + reason;
	throw std::runtime_error(from_wx(message));
}

namespace {
namespace fs = std::filesystem;
using workbench::Path;

// The topmost directory of the volume that holds path, where per-volume trash folders live.
Path VolumeTop(Path const& path) {
	struct stat info{};
	auto top = path;
	if (::stat(top.c_str(), &info) != 0) return {};
	auto device = info.st_dev;
	while (top.has_relative_path()) {
		auto parent = top.parent_path();
		if (::stat(parent.c_str(), &info) != 0 || info.st_dev != device) break;
		top = parent;
	}
	return top;
}

bool Same(Path const& path, std::string const& identity) {
	try { return !workbench::detail::Linked(path) && workbench::detail::EntryIdentity(path) == identity; }
	catch (std::exception const&) { return false; }
}

#ifndef __APPLE__
// The Path= value of a .trashinfo file, percent-decoded, or empty.
std::string TrashInfoPath(Path const& info) {
	std::ifstream in(info, std::ios::binary);
	std::string line;
	bool section = false;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.starts_with("[")) { section = line == "[Trash Info]"; continue; }
		if (!section || !line.starts_with("Path=")) continue;
		std::string decoded;
		for (size_t i = 5; i < line.size(); ++i) {
			if (line[i] == '%' && i + 2 < line.size() && std::isxdigit(static_cast<unsigned char>(line[i + 1]))
			    && std::isxdigit(static_cast<unsigned char>(line[i + 2]))) {
				decoded += static_cast<char>(std::stoi(line.substr(i + 1, 2), nullptr, 16));
				i += 2;
			}
			else decoded += line[i];
		}
		return decoded;
	}
	return {};
}
#endif
}

std::optional<workbench::TrashedEntry> workbench::FindTrashed(Path const& original, std::string const& identity) {
	if (identity.empty()) return std::nullopt;
	auto uid = std::to_string(::getuid());
	auto top = VolumeTop(original.parent_path());
	std::vector<std::pair<Path, Path>> trashes; // the trash folder, and the folder its relative records start from
#ifdef __APPLE__
	if (auto home = std::getenv("HOME"); home && *home) trashes.emplace_back(Path(home) / ".Trash", Path());
	if (!top.empty()) trashes.emplace_back(top / ".Trashes" / uid, Path());
	for (auto const& [trash, base] : trashes) {
		std::error_code error;
		for (fs::directory_iterator it(trash, error), end; !error && it != end; it.increment(error)) {
			Path item(it->path());
			if (Same(item, identity)) return TrashedEntry{item, {}};
		}
	}
#else
	// The freedesktop.org trash: the home trash, then the trash folders at the top of the volume.
	if (auto data = std::getenv("XDG_DATA_HOME"); data && *data == '/') trashes.emplace_back(Path(data) / "Trash", Path());
	else if (auto home = std::getenv("HOME"); home && *home) trashes.emplace_back(Path(home) / ".local/share/Trash", Path());
	if (!top.empty()) {
		trashes.emplace_back(top / ".Trash" / uid, top);
		trashes.emplace_back(top / (".Trash-" + uid), top);
	}
	auto wanted = original.lexically_normal();
	for (auto const& [trash, base] : trashes) {
		std::error_code error;
		for (fs::directory_iterator it(trash / "info", error), end; !error && it != end; it.increment(error)) {
			Path info(it->path());
			if (info.extension() != ".trashinfo") continue;
			Path recorded(TrashInfoPath(info));
			if (recorded.empty()) continue;
			if (recorded.is_relative()) recorded = base / recorded;
			if (recorded.lexically_normal() != wanted) continue;
			auto item = trash / "files" / info.stem();
			if (Same(item, identity)) return TrashedEntry{item, info};
		}
	}
#endif
	return std::nullopt;
}
