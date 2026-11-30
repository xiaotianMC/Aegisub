// SPDX-License-Identifier: ISC
// Ordinary file operations on the folders of one project: listing, new folders and imports.
// Renaming changes the manifest as well and lives with it in workbench_store.cpp.
#include "workbench_internal.h"
#include <libaegisub/exception.h>

#include <chrono>
#include <fstream>
#include <stdexcept>

namespace workbench {
namespace fs = std::filesystem;
using namespace detail;
using Error = std::runtime_error;

Path detail::ProjectDirectory(Manifest const& project, Path const& relative) {
	auto text = relative.generic_string();
	if (project.kind != Kind::Project || relative.has_root_path() || (!relative.empty() && relative != relative.lexically_normal())
	    || text.find_first_of("\\:") != text.npos || text.find('\0') != text.npos || (!text.empty() && text.back() == '/'))
		throw Error("Expected a folder relative to this project");
	Path entry = project.root;
	if (Linked(entry)) throw Error("Linked project folder: " + entry.string());
	for (auto const& part : relative) {
		if (part.empty() || part == "." || part == ".." || InternalDirectoryName(Path(part))) throw Error("Invalid project folder path");
		entry /= part;
		if (Linked(entry)) throw Error("Linked project folder: " + entry.string());
		if (PathOccupied(entry / ".aeg")) throw Error("This folder belongs to a nested project: " + entry.string());
	}
	if (!fs::is_directory(fs::symlink_status(entry))) throw Error("Missing project folder: " + entry.string());
	return entry;
}

std::string detail::Numbered(std::string const& name, bool directory, int n) {
	if (n == 1) return name;
	auto dot = directory ? name.npos : name.rfind('.');
	if (dot == 0) dot = name.npos;
	auto suffix = " (" + std::to_string(n) + ")";
	return dot == name.npos ? name + suffix : name.substr(0, dot) + suffix + name.substr(dot);
}

namespace {
Manifest Current(Manifest const& expected) {
	auto current = Open(expected.root);
	if (current.kind != Kind::Project || current.id != expected.id || current.root != expected.root)
		throw Error("The project at this location has changed");
	return current;
}

// Files the workbench writes before moving them to their final names.
bool WorkingFile(Path const& name) {
	auto text = name.string();
	return text.starts_with(".aegisub-") && name.extension() == ".tmp";
}

int64_t Seconds(fs::file_time_type time) {
	using namespace std::chrono;
	auto system = system_clock::now() + duration_cast<system_clock::duration>(time - fs::file_time_type::clock::now());
	return duration_cast<seconds>(system.time_since_epoch()).count();
}

// Copies in pieces so that a long copy can stop between them, then keeps the source's modification time.
void CopyContents(Path const& from, Path const& to, std::stop_token const& stop) {
	std::ifstream in(from, std::ios::binary);
	if (!in) throw Error("Cannot read " + from.string());
	std::ofstream out(to, std::ios::binary | std::ios::trunc);
	if (!out) throw Error("Cannot write " + to.string());
	std::vector<char> buffer(1 << 20);
	while (in) {
		CheckStop(stop);
		in.read(buffer.data(), buffer.size());
		if (in.gcount() > 0 && !out.write(buffer.data(), in.gcount())) throw Error("Cannot write " + to.string());
	}
	if (in.bad() || !in.eof()) throw Error("Cannot read " + from.string());
	out.close();
	if (!out) throw Error("Cannot write " + to.string());
	std::error_code ignored;
	fs::last_write_time(to, fs::last_write_time(from), ignored);
}
}

std::vector<DirectoryEntry> ListDirectory(Manifest const& expected, Path const& relative) {
	auto folder = ProjectDirectory(Current(expected), relative);
	std::vector<DirectoryEntry> result;
	for (auto const& item : fs::directory_iterator(folder)) {
		Path path(item.path());
		auto name = path.filename();
		if (InternalDirectoryName(name) || WorkingFile(name) || Linked(path)) continue;
		std::error_code error;
		auto status = item.symlink_status(error);
		if (error) continue;
		bool directory = fs::is_directory(status);
		if (!directory && !fs::is_regular_file(status)) continue;
		if (directory && PathOccupied(path / ".aeg")) continue;
		int64_t bytes = 0;
		if (!directory) {
			auto size = item.file_size(error);
			bytes = error ? 0 : static_cast<int64_t>(size);
		}
		auto time = item.last_write_time(error);
		result.push_back({name, directory, bytes, error ? 0 : Seconds(time)});
	}
	return result;
}

Path CreateFolder(Manifest const& expected, Path const& parent, std::string const& name) {
	CheckPortableName(name);
	auto target = ProjectDirectory(Current(expected), parent) / name;
	std::error_code error;
	if (PathOccupied(target) || !fs::create_directory(target, error))
		throw Error(error ? "Cannot create " + target.string() + ": " + error.message()
		                  : "Something named " + name + " already exists in this folder");
	return parent / name;
}

namespace {
EntryResult Copy(Manifest const& expected, std::function<Path(Manifest const&)> const& locate, Path const& folder,
                 NameConflict conflict, std::stop_token const& stop) {
	EntryResult result;
	std::vector<Path> created;
	try {
		CheckStop(stop);
		auto current = Current(expected);
		auto source = locate(current);
		auto destination = ProjectDirectory(current, folder);
		if (!source.is_absolute() || Linked(source)) throw Error("Links cannot be copied");
		auto status = fs::symlink_status(source);
		bool directory = fs::is_directory(status);
		if (!directory && !fs::is_regular_file(status)) throw Error("Only files and folders can be imported");
		auto name = source.filename().string();
		CheckPortableName(name);
		if (directory) {
			if (PathOccupied(source / ".aeg")) throw Error("This folder is a project. Register it from the home page instead.");
			if (ContainsPath(Path(fs::canonical(source)), Path(fs::canonical(destination)))) throw Error("A folder cannot be copied into itself");
		}
		auto existing = destination / name;
		if (conflict == NameConflict::Skip && PathOccupied(existing)) {
			result.outcome = EntryResult::Skipped;
			return result;
		}
		bool replace = conflict == NameConflict::Replace && PathOccupied(existing);
		if (replace) {
			if (directory || Linked(existing) || !fs::is_regular_file(fs::symlink_status(existing)))
				throw Error("Only a file can replace a file. Choose Keep Both or Skip.");
			if (fs::equivalent(source, existing)) throw Error("A file cannot replace itself");
			auto relative = Path(existing.lexically_relative(current.root));
			if (RegisteredPath(current, relative))
				throw Error("Remove the registration of " + relative.generic_string() + " before replacing it");
		}

		Path target;
		auto claim = [&](auto&& place) {
			// Never replaces: each attempt either takes a free name or finds it already used.
			for (int n = 1; n <= 1000; ++n) {
				auto candidate = Numbered(name, directory, n);
				if (place(destination / candidate)) { target = destination / candidate; return true; }
				if (conflict == NameConflict::Skip) return false;
			}
			throw Error("No free name for " + name);
		};
		if (directory) {
			bool placed = claim([&](Path const& path) {
				std::error_code error;
				if (PathOccupied(path)) return false;
				if (fs::create_directory(path, error)) return true;
				if (PathOccupied(path)) return false;
				throw Error("Cannot create " + path.string() + ": " + error.message());
			});
			if (!placed) throw Error(name + " appeared in this folder during the copy");
			created.push_back(target);
			std::vector<std::string> left;
			for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
				CheckStop(stop);
				Path from(it->path());
				Path inner(from.lexically_relative(source));
				auto entry = fs::symlink_status(from);
				if (Linked(from) || InternalDirectoryName(from.filename()) || (fs::is_directory(entry) && PathOccupied(from / ".aeg"))) {
					left.push_back(inner.generic_string());
					if (fs::is_directory(entry) || Linked(from)) it.disable_recursion_pending();
					continue;
				}
				auto to = target / inner;
				if (fs::is_directory(entry)) {
					if (!fs::create_directory(to)) throw Error("Unexpected entry in the new folder: " + to.string());
					created.push_back(to);
				}
				else if (fs::is_regular_file(entry)) {
					if (PathOccupied(to)) throw Error("Unexpected entry in the new folder: " + to.string());
					created.push_back(to);
					CopyContents(from, to, stop);
					result.files.push_back({Path(to.lexically_relative(expected.root)), static_cast<int64_t>(fs::file_size(to))});
				}
				else left.push_back(inner.generic_string());
			}
			if (!left.empty()) {
				result.error = "Not copied (links, project data or special files):";
				for (auto const& item : left) result.error += " " + item;
			}
		}
		else {
			auto temp = destination / (".aegisub-import-" + NewId() + ".tmp");
			created.push_back(temp);
			CopyContents(source, temp, stop);
			CheckStop(stop);
			if (replace) {
				// The old file is set aside, never overwritten, and returns if the new one cannot take its name.
				auto aside = destination / (".aegisub-replace-" + NewId() + ".tmp");
				if (!MoveNoReplace(existing, aside)) throw Error("Cannot set aside " + existing.string());
				bool placed = false;
				try { placed = MoveNoReplace(temp, existing); } catch (...) {}
				if (!placed) {
					bool restored = false;
					try { restored = MoveNoReplace(aside, existing); } catch (...) {}
					throw Error(restored ? "Cannot replace " + existing.string()
					                     : name + " appeared during the copy. The replaced file is kept at " + aside.string() + ".");
				}
				std::error_code ignored;
				fs::remove(aside, ignored);
				target = existing;
			}
			else if (!claim([&](Path const& path) { return MoveNoReplace(temp, path); }))
				throw Error(name + " appeared in this folder during the copy");
			created.back() = target;
			result.files.push_back({Path(target.lexically_relative(expected.root)), static_cast<int64_t>(fs::file_size(target))});
		}
		result.relative = Path(target.lexically_relative(expected.root));
		result.outcome = EntryResult::Done;
		return result;
	}
	catch (agi::UserCancelException const&) { result.error = "Stopped"; }
	catch (agi::Exception const& e) { result.error = e.GetMessage(); }
	catch (std::exception const& e) { result.error = e.what(); }
	// Only what this import created goes; a folder that something else wrote into stays.
	for (auto it = created.rbegin(); it != created.rend(); ++it) {
		std::error_code ignored;
		fs::remove(*it, ignored);
	}
	result.outcome = EntryResult::Failed;
	result.files.clear();
	return result;
}
}

EntryResult ImportEntry(Manifest const& expected, Path const& source, Path const& folder, NameConflict conflict,
                        std::stop_token stop) {
	auto result = Copy(expected, [&](Manifest const&) { return source; }, folder, conflict, stop);
	result.source = source;
	return result;
}

EntryResult CopyEntry(Manifest const& expected, Path const& relative, Path const& folder, NameConflict conflict,
                      std::stop_token stop) {
	auto result = Copy(expected, [&](Manifest const& current) {
		if (relative.empty() || relative.filename().empty() || InternalDirectoryName(relative.filename()))
			throw Error("Choose a file or folder inside this project");
		return ProjectDirectory(current, relative.parent_path()) / relative.filename();
	}, folder, conflict, stop);
	result.source = relative;
	return result;
}
}
