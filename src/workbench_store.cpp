// SPDX-License-Identifier: ISC
#include "workbench_internal.h"
#include "workbench_trash.h"
#include "workbench_backup.h"

#include <libaegisub/cajun/writer.h>
#include <libaegisub/io.h>
#include <libaegisub/json.h>
#include <libaegisub/option.h>
#include <libaegisub/option_value.h>
#include <libaegisub/path.h>
#include <libaegisub/sha256.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#undef GetMessage
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <linux/stat.h>
#include <sys/syscall.h>
#endif
#endif

namespace workbench {
namespace fs = std::filesystem;
using namespace detail;
using Error = std::runtime_error;
bool detail::Linked(Path const& path) {
#ifdef _WIN32
	auto attributes = GetFileAttributesW(path.c_str());
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
	return fs::is_symlink(path);
#endif
}

bool detail::PathOccupied(Path const& path) {
	return fs::exists(fs::symlink_status(path)) || Linked(path);
}

bool detail::ContainsPath(Path const& parent, Path const& child) {
	if (parent.empty() || child.empty()) return false;
	return std::mismatch(parent.begin(), parent.end(), child.begin(), child.end(),
	                     [](auto const& left, auto const& right) {
#ifdef _WIN32
		                     return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
		                     return left == right;
#endif
	                     }).first == parent.end();
}

namespace {
struct RemovalEntry {
	std::string volume, mount, identity, change;
	bool directory;
};

RemovalEntry InspectRemovalEntry(Path const& path) {
	if (Linked(path)) throw Error("Linked file or directory in the removal scope: " + path.string());
#ifdef _WIN32
	auto native = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                          nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (native == INVALID_HANDLE_VALUE) throw Error("Cannot inspect " + path.string());
	BY_HANDLE_FILE_INFORMATION info{};
	FILE_BASIC_INFO times{};
	bool valid = GetFileType(native) == FILE_TYPE_DISK && GetFileInformationByHandle(native, &info) &&
	             GetFileInformationByHandleEx(native, FileBasicInfo, &times, sizeof(times));
	CloseHandle(native);
	if (!valid || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw Error("Cannot inspect " + path.string());
	auto value = [](DWORD high, DWORD low) { return std::to_string((uint64_t(high) << 32) | low); };
	return {std::to_string(info.dwVolumeSerialNumber), {},
	        value(info.nFileIndexHigh, info.nFileIndexLow) + "/" + std::to_string(times.CreationTime.QuadPart),
	        value(info.nFileSizeHigh, info.nFileSizeLow) + "/" +
	        std::to_string(times.LastWriteTime.QuadPart) + "/" + std::to_string(times.ChangeTime.QuadPart),
	        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0};
#else
	struct stat info{};
	if (::lstat(path.c_str(), &info) != 0 || (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)))
		throw Error("Expected an ordinary file or directory: " + path.string());
	auto volume = std::to_string(info.st_dev);
	std::string mount_id;
	auto identity = std::to_string(info.st_ino);
#if defined(__linux__) && defined(SYS_statx) && defined(STATX_MNT_ID)
	// Bind mounts can have the same device and inode as their source.
	struct statx mount{};
	if (::syscall(SYS_statx, AT_FDCWD, path.c_str(), AT_SYMLINK_NOFOLLOW, STATX_MNT_ID | STATX_BTIME, &mount) == 0) {
		if (mount.stx_mask & STATX_MNT_ID) mount_id = std::to_string(mount.stx_mnt_id);
		if (mount.stx_mask & STATX_BTIME) identity += "/" + std::to_string(mount.stx_btime.tv_sec) + "/" + std::to_string(mount.stx_btime.tv_nsec);
	}
#endif
#if defined(__APPLE__) || defined(__NetBSD__)
	auto modified = info.st_mtimespec, changed = info.st_ctimespec;
	identity += "/" + std::to_string(info.st_birthtimespec.tv_sec) + "/" + std::to_string(info.st_birthtimespec.tv_nsec);
#else
	auto modified = info.st_mtim, changed = info.st_ctim;
#endif
	return {std::move(volume), std::move(mount_id), std::move(identity), std::to_string(info.st_size) + "/" +
	        std::to_string(modified.tv_sec) + "/" + std::to_string(modified.tv_nsec) + "/" +
	        std::to_string(changed.tv_sec) + "/" + std::to_string(changed.tv_nsec), S_ISDIR(info.st_mode)};
#endif
}
bool SameRemovalMount(RemovalEntry const& left, RemovalEntry const& right) {
	return left.volume == right.volume && left.mount == right.mount;
}
void CheckUnlinkedRemovalPath(Path const& root) {
	for (auto part = root; part != part.root_path(); part = part.parent_path())
		if (Linked(part)) throw Error("Linked project removal directory: " + part.string());
}
RemovalEntry InspectRemovalRoot(Path const& root) {
	if (!root.is_absolute() || root == root.root_path() || root != root.lexically_normal() || root.filename().empty())
		throw Error("Invalid project removal directory: " + root.string());
	CheckUnlinkedRemovalPath(root);
	auto folder = InspectRemovalEntry(root);
	if (!folder.directory || !SameRemovalMount(folder, InspectRemovalEntry(root.parent_path())))
		throw Error("The project directory crosses a filesystem boundary: " + root.string());
	return folder;
}
}

std::string detail::InspectRemovalIdentity(Path const& root) {
	auto folder = InspectRemovalRoot(root);
	return folder.volume + ":" + folder.identity;
}

std::string detail::EntryIdentity(Path const& path) {
	auto entry = InspectRemovalEntry(path);
	return entry.volume + ":" + entry.identity;
}

detail::FileOperationHooks detail::file_operation_hooks;

detail::RemovalScope detail::InspectRemovalScope(Path const& root) {
	auto folder = InspectRemovalRoot(root);
	RemovalScope result{0, folder.volume + ":" + folder.identity, {}};
	std::map<std::string, std::string> entries;
	for (auto const& item : fs::recursive_directory_iterator(root)) {
		Path path(item.path());
		Path relative(path.lexically_relative(root));
		if (InternalDirectoryName(path.filename()) && path != root / ".aeg")
			throw Error("The project contains nested managed metadata: " + path.parent_path().string());
#ifdef _WIN32
		if (relative == Path(".aeg/write.lock")) {
			if (Linked(path) || !fs::is_regular_file(item.symlink_status())) throw Error("Invalid project write lock: " + path.string());
			continue;
		}
#endif
		auto entry = InspectRemovalEntry(path);
		if (!SameRemovalMount(entry, folder)) throw Error("The project crosses a filesystem boundary: " + path.string());
		if (relative == Path(".aeg/write.lock")) {
			if (entry.directory) throw Error("Invalid project write lock: " + path.string());
			continue;
		}
		if (!entry.directory) ++result.files;
		entries.emplace(relative.generic_string(), (entry.directory ? "d" : "f") + entry.identity + "/" +
		                                            (entry.directory ? "" : entry.change));
	}
	auto current = InspectRemovalEntry(root);
	if (!SameRemovalMount(current, folder) || current.identity != folder.identity)
		throw Error("The project removal directory changed.");
	agi::Sha256 hash;
	for (auto const& [path, stamp] : entries) {
		hash.Update(path.data(), path.size() + 1);
		hash.Update(stamp.data(), stamp.size() + 1);
	}
	result.digest = hash.HexDigest();
	return result;
}

void detail::CreateRemovalStage(Path const& directory) {
#ifdef _WIN32
	if (CreateDirectoryW(directory.c_str(), nullptr)) return;
#else
	if (::mkdir(directory.c_str(), 0700) == 0) return;
#endif
	throw Error("Cannot reserve a directory for project removal: " + directory.string());
}

bool detail::MoveNoReplace(Path const& source, Path const& destination) {
#ifdef _WIN32
	DWORD error = 0;
	for (int attempt = 0; attempt <= 10; ++attempt) {
		if (MoveFileW(source.c_str(), destination.c_str())) return true;
		error = GetLastError();
		if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) return false;
		// Directory watchers and file scanners can briefly hold a handle without delete sharing.
		if (attempt == 10 || (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION)) break;
		Sleep(50);
	}
	throw Error("Cannot move " + source.string() + " to " + destination.string() + " (Windows error " + std::to_string(error) + ")");
#elif defined(__linux__) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
	if (::syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) == 0) return true;
	if (errno == EEXIST) return false;
#elif defined(__APPLE__)
	if (::renamex_np(source.c_str(), destination.c_str(), RENAME_EXCL) == 0) return true;
	if (errno == EEXIST) return false;
#endif
	throw Error("Cannot move " + source.string() + " to " + destination.string());
}

void detail::MoveRemovalFolder(Path const& source, Path const& destination) {
	try { if (MoveNoReplace(source, destination)) return; }
	catch (Error const&) {}
	throw Error("Cannot move the project directory from " + source.string() + " to " + destination.string());
}
static char const *KindName(Kind kind) { return kind == Kind::Project ? "project" : "series"; }
static Path Filename(Kind kind) { return std::string(KindName(kind)) + ".json"; }
int64_t detail::Now() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string detail::NewId() {
	std::array<unsigned char, 16> bytes;
	std::random_device rng;
	std::uniform_int_distribution<unsigned> next(0, 255);
	for (auto& byte : bytes) byte = static_cast<unsigned char>(next(rng));
	bytes[6] = (bytes[6] & 15) | 0x40;
	bytes[8] = (bytes[8] & 63) | 0x80;
	char const hex[] = "0123456789abcdef";
	std::string result;
	for (size_t i = 0; i < bytes.size(); ++i) {
		if (i == 4 || i == 6 || i == 8 || i == 10) result += '-';
		result += hex[bytes[i] >> 4];
		result += hex[bytes[i] & 15];
	}
	return result;
}

bool detail::ValidId(std::string const& id) {
	if (id.size() != 36) return false;
	for (size_t i = 0; i < id.size(); ++i) {
		if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return false; }
		else if (!std::isxdigit(static_cast<unsigned char>(id[i]))) return false;
	}
	return true;
}

bool detail::ValidDisplayName(std::string const& name) {
	return name.find_first_not_of(' ') != name.npos &&
	       std::none_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; });
}

void detail::CheckPortableName(std::string const& name) {
	if (name.empty() || name.back() == ' ' || name.back() == '.' || name.find_first_of("/\\:<>|\"?*") != name.npos
	    || std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32; }))
		throw Error("Invalid portable folder name: " + name);
	std::string stem = name.substr(0, name.find('.'));
	std::string upper = name;
	auto uppercase = [](unsigned char c) { return char(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); };
	std::transform(upper.begin(), upper.end(), upper.begin(), uppercase);
	std::transform(stem.begin(), stem.end(), stem.begin(), uppercase);
	if (upper == ".AEG" || stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL"
	    || (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' && stem[3] <= '9'))
		throw Error("Reserved folder name: " + name);
}

namespace {
void CheckComponent(std::string const& name) { CheckPortableName(name); }

json::Object CheckedFolders(Kind kind, Folders const& folders) {
	auto roles = DefaultFolders(kind);
	if (folders.size() != roles.size()) throw Error("Unexpected template folder roles");
	std::set<std::string> seen;
	json::Object result;
	for (auto const& [role, value] : folders) {
		if (!roles.contains(role)) throw Error("Unknown template folder role: " + role);
		// Native path iterators can skip empty components between separators.
		if (value.empty() || value.starts_with('/') || value.ends_with('/') || value.find("//") != value.npos)
			throw Error("Empty folder name in template path: " + value);
		Path relative(value);
		if (relative.is_absolute() || relative.generic_string() != value)
			throw Error("Expected a relative folder path: " + value);
		for (auto const& part : relative) CheckComponent(Path(part).string());
		std::string folded = value;
		std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char c) { return char(std::tolower(c)); });
		if (!seen.insert(folded).second) throw Error("Duplicate template folder: " + value);
		result[role] = value;
	}
	return result;
}

Folders ReadFolders(json::Object const& values, Kind kind) {
	Folders folders;
	for (auto const& [role, value] : values) folders.emplace(role, static_cast<json::String const&>(value));
	CheckedFolders(kind, folders);
	return folders;
}

}

std::string detail::ReadBytes(Path const& file) {
	if (!fs::is_regular_file(file)) throw Error("Expected a regular file: " + file.string());
	auto in = agi::io::Open(file, true);
	std::array<char, 8192> buffer;
	std::string text;
	do {
		in->read(buffer.data(), buffer.size());
		text.append(buffer.data(), static_cast<size_t>(in->gcount()));
	} while (*in);
	if (in->bad() || !in->eof()) throw Error("Could not read " + file.string());
	return text;
}

static json::UnknownElement Parse(std::string const& bytes) {
	std::istringstream input(bytes);
	return agi::json_util::parse(input);
}

static void WriteJson(Path const& path, json::Object const& object) {
	agi::io::Save out(path, true);
	agi::JsonWriter::Write(object, out.Get());
	out.Commit();
}

// Keep the lock file in place. Both OSes release the lock on process exit.
detail::WriteLock::WriteLock(Path const& path, bool allow_busy) {
#ifdef _WIN32
	auto native = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (native == INVALID_HANDLE_VALUE) {
		if (allow_busy && GetLastError() == ERROR_SHARING_VIOLATION) return;
		throw Error("Cannot lock " + path.string());
	}
	BY_HANDLE_FILE_INFORMATION info{};
	if (GetFileType(native) != FILE_TYPE_DISK || !GetFileInformationByHandle(native, &info) ||
	    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
		CloseHandle(native);
		throw Error("Invalid lock file: " + path.string());
	}
	handle = reinterpret_cast<intptr_t>(native);
#else
	int fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
	if (fd == -1) throw Error("Cannot open lock " + path.string());
	struct stat info{};
	if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
		::close(fd);
		throw Error("Invalid lock file: " + path.string());
	}
	if (flock(fd, LOCK_EX | LOCK_NB) == -1) {
		auto error = errno;
		::close(fd);
		if (allow_busy && (error == EWOULDBLOCK || error == EAGAIN)) return;
		throw Error("Cannot lock " + path.string());
	}
	handle = fd;
#endif
}

detail::WriteLock::~WriteLock() {
	if (!Acquired()) return;
#ifdef _WIN32
	CloseHandle(reinterpret_cast<HANDLE>(handle));
#else
	::close(static_cast<int>(handle));
#endif
}

static Path ManifestPath(Path const& root, Kind kind) { return root / ".aeg" / Filename(kind); }

Roots Roots::Resolve(agi::Path const& paths) {
	auto user = paths.Decode("?user"), data = paths.Decode("?data");
	auto state = paths.Decode("?state"), cache = paths.Decode("?cache");
	Path machine;
	if (user == data && state == data && cache == data) machine = data;
	else {
#ifdef _WIN32
		PWSTR local = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
			throw Error("Cannot locate Local AppData");
		std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(local, &CoTaskMemFree);
		machine = Path(fs::path(local)) / "AegisubWorkbench";
#elif defined(__APPLE__)
		machine = Path(state.parent_path()) / "AegisubWorkbench";
#else
		machine = state;
		if (machine == cache) {
			auto xdg = std::getenv("XDG_STATE_HOME");
			auto home = std::getenv("HOME");
			if (xdg && Path(xdg).is_absolute()) machine = Path(xdg) / "aegisub-workbench";
			else if (home && Path(home).is_absolute()) machine = Path(home) / ".local/state/aegisub-workbench";
			else throw Error("Cannot locate the workbench state directory");
		}
#endif
	}
	return {user / "workbench/templates", machine / "workbench/workbench.sqlite"};
}

Folders DefaultFolders(Kind kind) {
	if (kind == Kind::Series) return {{"episodes", "episodes"}};
	return {{"video", "video"}, {"audio", "audio"}, {"subtitles", "subtitles"}, {"translations", "translations"}, {"exports", "exports"}};
}

namespace {
Folders TemplateFolders(json::Object const& fields, Kind kind) {
	if (static_cast<json::Integer const&>(fields.at("schema_version")) != 1) throw Error("Unsupported template version");
	if (auto i = fields.find("kind"); i != fields.end() && static_cast<json::String const&>(i->second) != KindName(kind))
		throw Error("The template belongs to a different project type");
	if (auto i = fields.find("template_id"); i != fields.end() && !ValidId(static_cast<json::String const&>(i->second)))
		throw Error("Invalid directory template ID");
	if (auto i = fields.find("revision"); i != fields.end() && static_cast<json::Integer const&>(i->second) < 1)
		throw Error("Invalid directory template revision");
	return ReadFolders(fields.at("folders"), kind);
}
void WriteTemplate(Path const& file, Kind kind, Folders const& folders, DirectoryTemplate const* expected) {
	if (Linked(file)) throw Error("Linked directory template: " + file.string());
	bool existed = fs::exists(file);
	auto bytes = existed ? ReadBytes(file) : std::string{};
	if (expected && (existed != expected->bytes.has_value() || (existed && bytes != *expected->bytes)))
		throw Error("The directory template changed. Reopen it before saving.");
	auto json = existed ? Parse(bytes) : json::UnknownElement(json::Object{});
	auto& fields = static_cast<json::Object&>(json);
	auto previous = existed ? TemplateFolders(fields, kind) : DefaultFolders(kind);
	auto checked = CheckedFolders(kind, folders);
	if (fields.contains("revision") && previous == folders) return;
	int64_t revision = fields.contains("revision") ? static_cast<json::Integer const&>(fields.at("revision")) : 0;
	if (revision == (std::numeric_limits<int64_t>::max)()) throw Error("Template revision limit reached");
	if (!fields.contains("template_id")) fields["template_id"] = NewId();
	fields["kind"] = KindName(kind);
	fields["schema_version"] = 1;
	fields["revision"] = revision + 1;
	fields["folders"] = std::move(checked);
	agi::io::Save out(file, true);
	agi::JsonWriter::Write(fields, out.Get());
	if (Linked(file) || fs::exists(file) != existed || (existed && ReadBytes(file) != bytes))
		throw Error("The template changed while it was being saved.");
	out.Commit();
}
}
Folders ImportTemplate(Path const& file, Kind kind) {
	if (Linked(file)) throw Error("Linked directory template: " + file.string());
	auto const json = Parse(ReadBytes(file));
	return TemplateFolders(json, kind);
}
DirectoryTemplate LoadTemplate(Path const& directory, Kind kind) {
	auto file = directory / Filename(kind);
	if (Linked(file)) throw Error("Linked directory template: " + file.string());
	if (!fs::exists(file)) return {DefaultFolders(kind), {}};
	auto bytes = ReadBytes(file);
	auto const json = Parse(bytes);
	return {TemplateFolders(json, kind), std::move(bytes)};
}
void SaveTemplate(Path const& directory, Kind kind, Folders const& folders, DirectoryTemplate const& expected) {
	fs::create_directories(directory);
	WriteLock lock(directory / "write.lock");
	WriteTemplate(directory / Filename(kind), kind, folders, &expected);
}
void ExportTemplate(Path const& file, Kind kind, Folders const& folders) {
	if (file.filename() == Filename(kind)) {
		auto directory = file.parent_path();
		SaveTemplate(directory, kind, folders, LoadTemplate(directory, kind));
		return;
	}
	WriteTemplate(file, kind, folders, nullptr);
}

namespace {
// These independent editor switches can be imported into a running session.
// Machine paths, external commands and account settings have their own lifecycles.
constexpr char const *editor_switches[] = {
	"App/Call Tips", "App/Show Toolbar", "Audio/Auto/Focus", "Audio/Auto/Scroll",
	"Subtitle/Edit Box/Auto Completion", "Subtitle/Edit Box/Fields Below Text",
	"Subtitle/Edit Box/Soft Line Break", "Subtitle/Grid/Alternate Rows",
	"Subtitle/Grid/Highlight Subtitles in Frame", "Subtitle/Highlight/Syntax",
	"Subtitle/Show Original", "Subtitle/Time Edit/Insert Mode",
	"Video/Overscan Mask", "Video/Slider/Show Keyframes",
};

json::UnknownElement const* FindOption(json::Object const& object, std::string_view key) {
	auto slash = key.find('/');
	auto item = object.find(key.substr(0, slash));
	if (item == object.end()) return nullptr;
	if (slash == key.npos) return &item->second;
	return FindOption(static_cast<json::Object const&>(item->second), key.substr(slash + 1));
}
void PutOption(json::Object& object, std::string_view key, bool value) {
	auto slash = key.find('/');
	auto& entry = object[std::string(key.substr(0, slash))];
	if (slash == key.npos) entry = value;
	else PutOption(static_cast<json::Object&>(entry), key.substr(slash + 1), value);
}
std::optional<std::string> ExistingConfig(Path const& path) {
	if (Linked(path)) throw Error("Cannot replace a linked configuration: " + path.string());
	if (!fs::exists(path)) return {};
	if (!fs::is_regular_file(path)) throw Error("Invalid configuration file: " + path.string());
	return ReadBytes(path);
}
}

PreferenceImport PreviewPreferences(Path const& source, Path const& destination, agi::Options& active) {
	if (fs::exists(destination) && fs::equivalent(source, destination)) throw Error("This configuration is already active.");
	auto const imported = Parse(ReadBytes(source));
	auto const& fields = static_cast<json::Object const&>(imported);
	PreferenceImport preview{source, destination, ExistingConfig(destination), {}};
	if (preview.previous_file) {
		auto const parsed = Parse(*preview.previous_file);
		(void)static_cast<json::Object const&>(parsed);
	}
	for (auto key : editor_switches) {
		auto incoming = FindOption(fields, key);
		if (!incoming) continue;
		bool value = static_cast<json::Boolean const&>(*incoming);
		bool current = active.Get(key)->GetBool();
		if (value != current) preview.choices.push_back({key, current, value});
	}
	return preview;
}

Path ImportPreferences(PreferenceImport const& preview, std::vector<size_t> const& selected, agi::Options& active) {
	if (selected.empty()) return {};
	auto directory = preview.destination.parent_path() / "workbench";
	fs::create_directories(directory);
	WriteLock lock(directory / "preferences.lock");
	if (ExistingConfig(preview.destination) != preview.previous_file) throw Error("The active configuration changed. Preview the import again.");
	auto json = preview.previous_file ? Parse(*preview.previous_file) : json::UnknownElement(json::Object{});
	auto& fields = static_cast<json::Object&>(json);
	std::vector<std::pair<agi::OptionValue*, PreferenceChange const*>> changes;
	for (auto i : selected) {
		auto const& change = preview.choices.at(i);
		auto option = active.Get(change.key);
		if (option->GetBool() != change.current) throw Error("An editor preference changed. Preview the import again.");
		PutOption(fields, change.key, change.incoming);
		changes.emplace_back(option, &change);
	}
	Path backup;
	if (preview.previous_file) {
		auto backups = directory / "backups";
		fs::create_directories(backups);
		backup = backups / ("config-before-import-" + NewId() + ".json");
		agi::io::Save out(backup, true);
		out.Get() << *preview.previous_file;
		out.Commit();
	}
	size_t applied = 0;
	try {
		while (applied < changes.size()) {
			auto [option, change] = changes[applied++];
			option->SetBool(change->incoming);
		}
		WriteJson(preview.destination, fields);
	}
	catch (...) {
		while (applied) {
			auto [option, change] = changes[--applied];
			option->SetBool(change->current);
		}
		throw;
	}
	return backup;
}

namespace {
void ValidateMetadata(Metadata const& values) {
	auto const& status = values.status;
	if (status != "todo" && status != "doing" && status != "review" && status != "done" && status != "paused")
		throw Error("Invalid project status: " + status);
	auto single_line = [](std::string const& value) {
		return std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
	};
	for (auto* field : {&values.source, &values.source_language, &values.target_language, &values.owner})
		if (!single_line(*field)) throw Error("Expected a single line of project metadata");
	for (auto const& tag : values.tags)
		if (!ValidDisplayName(tag)) throw Error("Invalid project tag");
	if (values.description.find('\0') != std::string::npos) throw Error("Invalid project description");
}
void CheckEpisodePath(Path const& relative) {
	if (relative.empty() || relative.has_root_path() || relative != relative.lexically_normal())
		throw Error("Expected a project folder inside this series");
	for (auto const& component : relative) CheckComponent(Path(component).string());
}

std::vector<Episode> ReadEpisodes(json::Array const& records) {
	std::set<std::string> ids, paths;
	std::vector<Episode> result;
	for (json::Object const& row : records) {
		auto const& path = static_cast<json::String const&>(row.at("path"));
		Episode ep{row.at("project_id"), row.at("label"), row.at("name"), Path(path)};
		CheckEpisodePath(ep.relative);
		if (!ValidId(ep.project_id) || !ValidDisplayName(ep.label) || !ValidDisplayName(ep.name) || path != ep.relative.generic_string()
		    || !ids.insert(ep.project_id).second || !paths.insert(path).second)
			throw Error("Invalid or duplicate series episode");
		result.push_back(std::move(ep));
	}
	// Compare decimal labels without converting them to a bounded integer.
	// Specials retain their manifest order after the numbered episodes.
	auto number = [](std::string_view label) -> std::optional<std::string_view> {
		if (label.find_first_not_of("0123456789") != label.npos) return {};
		auto pos = label.find_first_not_of('0');
		return label.substr(pos == label.npos ? label.size() - 1 : pos);
	};
	std::stable_sort(result.begin(), result.end(), [&](Episode const& a, Episode const& b) {
		auto lhs = number(a.label), rhs = number(b.label);
		if (!lhs || !rhs) return lhs.has_value() && !rhs.has_value();
		return lhs->size() == rhs->size() ? *lhs < *rhs : lhs->size() < rhs->size();
	});
	return result;
}

Metadata ReadMetadata(json::Object const& fields) {
	auto optional_text = [&](char const* key) -> std::string {
		auto it = fields.find(key);
		return it == fields.end() ? std::string{} : static_cast<json::String const&>(it->second);
	};
	Metadata values;
	values.description = optional_text("description");
	values.source = optional_text("source");
	values.source_language = optional_text("source_language");
	values.target_language = optional_text("target_language");
	values.owner = optional_text("owner");
	values.status = static_cast<json::String const&>(fields.at("status"));
	if (auto it = fields.find("tags"); it != fields.end())
		for (json::String const& tag : static_cast<json::Array const&>(it->second)) values.tags.push_back(tag);
	ValidateMetadata(values);
	return values;
}
}

Manifest Open(Path const& directory) {
	Path root(fs::canonical(directory));
	auto metadata = root / ".aeg";
	if (Linked(metadata) || !fs::is_directory(metadata)) throw Error("Missing local .aeg directory: " + root.string());
	auto project = ManifestPath(root, Kind::Project), series = ManifestPath(root, Kind::Series);
	if (Linked(project) || Linked(series)) throw Error("Linked manifest in " + metadata.string());
	bool has_project = fs::exists(project), has_series = fs::exists(series);
	if (has_project == has_series) throw Error("Expected one project.json or series.json in " + metadata.string());
	auto kind = has_project ? Kind::Project : Kind::Series;
	auto file = has_project ? project : series;
	if (!fs::is_regular_file(file)) throw Error("Invalid manifest file: " + file.string());
	auto bytes = ReadBytes(file);
	auto const json = Parse(bytes);
	auto const& fields = static_cast<json::Object const&>(json);
	if (static_cast<json::Integer const&>(fields.at("schema_version")) != 1) throw Error("Unsupported manifest version: " + file.string());
	auto id = static_cast<json::String const&>(fields.at(std::string(KindName(kind)) + "_id"));
	auto name = static_cast<json::String const&>(fields.at("name"));
	auto revision = static_cast<json::Integer const&>(fields.at("revision"));
	if (!ValidId(id) || revision < 1 || !ValidDisplayName(name)) throw Error("Invalid manifest identity, name or revision: " + file.string());
	auto metadata_values = ReadMetadata(fields);
	(void)static_cast<json::Array const&>(fields.at("history"));
	std::vector<Episode> episodes;
	if (kind == Kind::Series) episodes = ReadEpisodes(fields.at("episodes"));
	else (void)static_cast<json::Array const&>(fields.at("assets"));
	auto folders = ReadFolders(fields.at("template_snapshot"), kind);
	Path cover;
	if (auto it = fields.find("cover"); it != fields.end()) {
		auto const& value = static_cast<json::String const&>(it->second);
		if (!value.empty()) {
			cover = Path(value);
			if (cover.parent_path() != Path(".aeg/covers") || cover.generic_string() != value)
				throw Error("Invalid project cover path");
			CheckComponent(cover.filename().string());
		}
	}
	return {root, kind, id, name, revision, std::move(folders), std::move(bytes), std::move(cover), std::move(metadata_values), std::move(episodes),
	        static_cast<json::Integer const&>(fields.at("updated_at"))};
}

Path ResolveProjectFile(Manifest const& expected, Path const& relative) {
	auto current = Open(expected.root);
	if (current.id != expected.id || current.root != expected.root || Linked(expected.root))
		throw Error("The project at this location has changed");
	auto path = ProjectFile(current, relative);
	if (!fs::is_regular_file(path)) throw Error("Missing project file: " + path.string());
	return path;
}

namespace {
Manifest Initialize(Path const& root, std::string const& name, Kind kind, Folders const& folders, bool create_root) {
	if (!ValidDisplayName(name)) throw Error("Invalid project display name");
	json::Object fields;
	fields["template_snapshot"] = CheckedFolders(kind, folders);
	fields[std::string(KindName(kind)) + "_id"] = NewId();
	fields["schema_version"] = 1;
	fields["revision"] = 1;
	fields["name"] = name;
	fields["created_at"] = Now();
	fields["updated_at"] = Now();
	fields["status"] = "todo";
	fields["description"] = "";
	fields["source"] = "";
	fields["source_language"] = "";
	fields["target_language"] = "";
	fields["tags"] = json::Array{};
	fields["owner"] = "";
	fields["cover"] = "";
	fields["history"] = json::Array{};
	fields[kind == Kind::Project ? "assets" : "episodes"] = json::Array{};
	std::vector<Path> created;
	if (create_root) {
		if (!fs::create_directory(root)) throw Error("This project directory already exists: " + root.string());
		created.push_back(root);
	}
	try {
		if (!fs::create_directory(root / ".aeg")) throw Error("This folder already contains .aeg metadata: " + root.string());
		created.push_back(root / ".aeg");
		auto make = [&](Path const& relative) {
			Path dir = root;
			for (auto const& part : relative) {
				dir /= part;
				if (fs::create_directory(dir)) created.push_back(dir);
				else if (Linked(dir) || !fs::is_directory(dir)) throw Error("Invalid folder: " + dir.string());
			}
		};
		make(".aeg/covers");
		make(".aeg/backups/config");
		if (create_root)
			for (auto const& folder : folders) make(folder.second);
		WriteJson(ManifestPath(root, kind), fields);
	}
	catch (...) {
		std::error_code ignored;
		for (auto it = created.rbegin(); it != created.rend(); ++it) fs::remove(*it, ignored);
		throw;
	}
	return Open(root);
}
}

Manifest Create(Path const& parent, std::string const& name, Kind kind, Folders const& folders) {
	CheckComponent(name);
	return Initialize(Path(fs::canonical(parent)) / name, name, kind, folders, true);
}

Manifest RegisterFolder(Path const& directory, std::string const& name, Kind kind, Folders const& folders) {
	Path root(fs::canonical(directory));
	if (!fs::is_directory(root)) throw Error("Expected a project directory");
	return Initialize(root, name, kind, folders, false);
}

namespace {
std::unique_ptr<agi::io::Save> PrepareChange(Manifest const& current, json::Object& fields, json::Object history) {
	if (current.revision == (std::numeric_limits<int64_t>::max)()) throw Error("Manifest revision limit reached");
	auto metadata = current.root / ".aeg";
	auto now = Now();
	history["at"] = now;
	if (!history.contains("event_id")) history["event_id"] = NewId();
	static_cast<json::Array&>(fields.at("history")).emplace_back(std::move(history));
	fields["revision"] = current.revision + 1;
	fields["updated_at"] = now;
	auto backups = metadata / "backups/config";
	for (auto const& dir : {metadata / "backups", backups}) {
		if (Linked(dir)) throw Error("Invalid backup directory: " + dir.string());
		fs::create_directory(dir);
	}
	auto backup = backups / (std::string(KindName(current.kind)) + "-r" + std::to_string(current.revision) + ".json");
	if (Linked(backup)) throw Error("Linked backup: " + backup.string());
	if (fs::exists(backup)) {
		if (!fs::is_regular_file(backup) || ReadBytes(backup) != current.bytes) throw Error("Conflicting backup: " + backup.string());
	}
	else {
		agi::io::Save out(backup, true);
		out.Get() << current.bytes;
		out.Commit();
		PruneConfigSnapshots(backups, now);
	}
	auto file = ManifestPath(current.root, current.kind);
	auto out = std::make_unique<agi::io::Save>(file, true);
	std::ostream& stream = out->Get();
	agi::JsonWriter::Write(fields, stream);
	if (!stream.flush()) throw Error("Cannot prepare manifest update: " + file.string());
	return out;
}
void CommitChange(Manifest const& current, json::Object& fields, json::Object history, std::function<void()> verify = {}) {
	auto out = PrepareChange(current, fields, std::move(history));
	if (verify) verify();
	if (Open(current.root).bytes != current.bytes) throw Error("The manifest changed while saving.");
	out->Commit();
}

Path LockPath(Path const& root) {
	auto metadata = root / ".aeg";
	if (!fs::is_directory(metadata) || Linked(metadata)) throw Error("Invalid project metadata directory");
	return metadata / "write.lock";
}
Manifest OpenExpected(Manifest const& expected) {
	auto current = Open(expected.root);
	if (current.kind != expected.kind || current.bytes != expected.bytes)
		throw Error("The manifest changed on disk. Reopen it before saving.");
	return current;
}
std::string AssetString(json::Object const& asset, char const *key) {
	auto it = asset.find(key);
	return it == asset.end() ? std::string{} : static_cast<json::String const&>(it->second);
}
bool FindOutput(json::Array const& assets, std::string const& task, RegistrationOutput const& out, bool check_conflicts) {
	auto path = out.relative.generic_string();
	bool found = false;
	for (json::Object const& asset : assets) {
		if (AssetString(asset, "origin_task_id") == task && AssetString(asset, "output_id") == out.id) {
			if (found || AssetString(asset, "asset_id") != out.asset_id || AssetString(asset, "path") != path ||
			    AssetString(asset, "sha256") != out.sha256 || static_cast<json::Integer const&>(asset.at("size")) != out.bytes)
				throw Error("The registered output differs from the pending output");
			found = true;
		}
		else if (check_conflicts && (AssetString(asset, "asset_id") == out.asset_id || AssetString(asset, "path") == path))
			throw Error("A different asset is already registered for this file");
	}
	return found;
}
}

Path detail::ProjectWriteLock(Path const& root) {
	CheckUnlinkedRemovalPath(root);
	return LockPath(root);
}

namespace {
Manifest CurrentSeries(Manifest const& expected) {
	if (expected.kind != Kind::Series || Linked(expected.root)) throw Error("Invalid series location");
	auto current = Open(expected.root);
	if (current.kind != Kind::Series || current.id != expected.id || current.root != expected.root)
		throw Error("This folder no longer contains the selected series");
	return current;
}
Path MemberDirectory(Manifest const& series, Path const& relative, bool create_parent = false) {
	CheckEpisodePath(relative);
	Path dir = series.root;
	for (auto const& part : relative) {
		dir /= part;
		if (Linked(dir)) throw Error("Linked episode directory: " + dir.string());
		if (create_parent) fs::create_directory(dir);
		if ((create_parent || dir != series.root / relative) && (Linked(dir / ".aeg") || fs::exists(dir / ".aeg")))
			throw Error("Episode path crosses another project: " + dir.string());
	}
	return dir;
}
Manifest ReadChild(Manifest const& series, Episode const& ep) {
	auto dir = MemberDirectory(series, ep.relative);
	auto child = Open(dir);
	if (child.kind != Kind::Project || child.id != ep.project_id || child.root != dir)
		throw Error("The folder contains a different project: " + dir.string());
	return child;
}
}

SeriesOverview InspectSeries(Manifest const& expected, std::stop_token stop) {
	SeriesOverview overview{CurrentSeries(expected), {}};
	for (auto const& episode : overview.series.episodes) {
		CheckStop(stop);
		try {
			auto child = ReadChild(overview.series, episode);
			overview.states.push_back({std::move(child.name), std::move(child.metadata.status), {}});
		}
		catch (agi::Exception const& e) { overview.states.push_back({episode.name, {}, e.GetMessage()}); }
		catch (std::exception const& e) { overview.states.push_back({episode.name, {}, e.what()}); }
	}
	return overview;
}

Manifest OpenEpisode(Manifest const& expected, Episode const& episode) {
	auto current = CurrentSeries(expected);
	for (auto const& member : current.episodes)
		if (member.project_id == episode.project_id && member.relative == episode.relative) return ReadChild(current, member);
	throw Error("The episode membership changed. Refresh the series.");
}

Manifest CreateEpisodeProject(Manifest const& expected, std::string const& name, Folders const& folders) {
	CheckComponent(name);
	WriteLock lock(LockPath(expected.root));
	auto series = CurrentSeries(expected);
	if (series.bytes != expected.bytes) throw Error("The series changed. Refresh it before creating an episode.");
	auto parent = MemberDirectory(series, series.folders.at("episodes"), true);
	return Create(parent, name, Kind::Project, folders);
}

Manifest detail::LinkEpisode(Manifest const& expected, Manifest const& child, std::string const& label) {
	if (child.kind != Kind::Project || !ValidDisplayName(label)) throw Error("Choose a project and enter an episode number or label");
	WriteLock lock(LockPath(expected.root));
	auto current = CurrentSeries(expected);
	Episode ep{child.id, label, child.name, Path(child.root.lexically_relative(current.root))};
	auto confirmed = ReadChild(current, ep);
	for (auto const& member : current.episodes) {
		if (member.project_id == ep.project_id && member.relative == ep.relative && member.label == label) return current;
		if (member.project_id == ep.project_id || member.relative == ep.relative) throw Error("The episode is already linked with different details");
	}
	if (current.bytes != expected.bytes) throw Error("The series changed. Refresh it before adding an episode.");
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	json::Object row;
	row["project_id"] = ep.project_id; row["name"] = confirmed.name;
	row["label"] = label; row["path"] = ep.relative.generic_string();
	static_cast<json::Array&>(fields.at("episodes")).emplace_back(std::move(row));
	json::Object history;
	history["operation"] = "add_episode"; history["project_id"] = ep.project_id; history["label"] = label;
	CommitChange(current, fields, std::move(history), [&] { ReadChild(current, ep); });
	return Open(current.root);
}

std::unique_ptr<agi::io::Save> detail::PrepareEpisodeRemoval(Manifest const& current, std::string const& project_id, Path const& relative) {
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	auto& episodes = static_cast<json::Array&>(fields.at("episodes"));
	auto row = std::find_if(episodes.begin(), episodes.end(), [&](json::Object const& entry) {
		return static_cast<json::String const&>(entry.at("project_id")) == project_id;
	});
	if (row == episodes.end()) return {};
	auto const& member = static_cast<json::Object const&>(*row);
	auto path = static_cast<json::String const&>(member.at("path"));
	if (Path(path) != relative) throw Error("The episode membership changed. Refresh the series.");
	json::Object history;
	history["operation"] = "remove_episode";
	history["project_id"] = project_id;
	history["label"] = static_cast<json::String const&>(member.at("label"));
	history["path"] = path;
	episodes.erase(row);
	return PrepareChange(current, fields, std::move(history));
}

void detail::CommitEpisodeRemoval(Manifest const& series, agi::io::Save& output) {
	if (CurrentSeries(series).bytes != series.bytes) throw Error("The series changed while removing the episode.");
	output.Commit();
}

std::string detail::EpisodeMembership(Manifest const& series, std::string const& project_id, Path const& relative) {
	auto member = std::find_if(series.episodes.begin(), series.episodes.end(), [&](Episode const& episode) {
		return episode.project_id == project_id && episode.relative == relative;
	});
	if (member == series.episodes.end()) return {};
	auto json = Parse(series.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	std::string event;
	for (auto row = history.rbegin(); row != history.rend(); ++row) {
		try {
			auto const& fields = static_cast<json::Object const&>(*row);
			if (AssetString(fields, "project_id") != project_id) continue;
			auto operation = AssetString(fields, "operation");
			if (operation != "add_episode" && operation != "remove_episode") continue;
			if (operation == "add_episode") event = AssetString(fields, "event_id");
			break;
		}
		catch (json::Exception const&) { /* History from older manifests can contain unrelated entries. */ }
	}
	// A fresh add_episode event distinguishes a re-added member at the same path.
	// For a manually authored manifest, use the actual member fields.
	agi::Sha256 hash;
	for (auto const& field : {event, member->label, member->name}) hash.Update(field.data(), field.size() + 1);
	return hash.HexDigest();
}

std::optional<Manifest> detail::ParentSeries(Manifest const& project) {
	std::optional<Manifest> parent;
	for (auto root = project.root.parent_path(); !root.empty(); root = root.parent_path()) {
		auto metadata = root / ".aeg";
		if (Linked(metadata)) throw Error("Linked ancestor project metadata: " + metadata.string());
		if (PathOccupied(metadata / "series.json")) {
			auto series = Open(root);
			Path relative(project.root.lexically_relative(root));
			for (auto const& member : series.episodes) {
				bool match_id = member.project_id == project.id;
				bool match_path = member.relative == relative;
				if (!match_id && !match_path) continue;
				if (!match_id || !match_path || parent) throw Error("Conflicting parent series membership for " + project.root.string());
				parent = std::move(series);
				break;
			}
		}
		if (root == root.root_path()) break;
	}
	return parent;
}

Manifest RemoveEpisode(Manifest const& expected, std::string const& project_id) {
	WriteLock lock(LockPath(expected.root));
	auto current = CurrentSeries(expected);
	auto member = std::find_if(current.episodes.begin(), current.episodes.end(), [&](Episode const& ep) {
		return ep.project_id == project_id;
	});
	if (member == current.episodes.end()) return current;
	if (current.bytes != expected.bytes) throw Error("The series changed. Refresh it before removing an episode.");
	auto output = PrepareEpisodeRemoval(current, project_id, member->relative);
	CommitEpisodeRemoval(current, *output);
	return Open(current.root);
}

Manifest Rename(Manifest const& expected, std::string const& name) {
	if (!ValidDisplayName(name)) throw Error("Invalid project display name");
	WriteLock lock(LockPath(expected.root));
	auto current = OpenExpected(expected);
	if (name == current.name) return current;
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	json::Object history;
	history["operation"] = "rename";
	history["previous_name"] = current.name;
	history["name"] = name;
	fields["name"] = name;
	CommitChange(current, fields, std::move(history));
	return Open(current.root);
}

Manifest NewIdentity(Manifest const& copy) {
	if (copy.kind != Kind::Project) throw Error("Only a copy of a project can get its own ID.");
	WriteLock lock(LockPath(copy.root));
	auto current = OpenExpected(copy);
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	fields["project_id"] = NewId();
	json::Object history;
	history["operation"] = "new_identity";
	history["previous_id"] = current.id;
	CommitChange(current, fields, std::move(history));
	return Open(current.root);
}

Manifest UpdateMetadata(Manifest const& expected, Metadata const& values) {
	ValidateMetadata(values);
	WriteLock lock(LockPath(expected.root));
	auto current = OpenExpected(expected);
	if (current.metadata == values) return current;
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	auto const& previous = current.metadata;
	json::Array changed;
	auto set = [&](char const* key, std::string const& old_value, std::string const& value) {
		if (old_value == value) return;
		fields[key] = value;
		changed.emplace_back(key);
	};
	set("description", previous.description, values.description);
	set("source", previous.source, values.source);
	set("source_language", previous.source_language, values.source_language);
	set("target_language", previous.target_language, values.target_language);
	set("owner", previous.owner, values.owner);
	set("status", previous.status, values.status);
	if (values.tags != previous.tags) {
		json::Array tags;
		for (auto const& value : values.tags) tags.emplace_back(value);
		fields["tags"] = std::move(tags);
		changed.emplace_back("tags");
	}
	json::Object history;
	history["operation"] = "edit_metadata";
	history["fields"] = std::move(changed);
	if (previous.status != values.status) {
		history["previous_status"] = previous.status;
		history["status"] = values.status;
	}
	CommitChange(current, fields, std::move(history));
	return Open(current.root);
}

Path CoverFile(Manifest const& manifest) {
	if (manifest.cover.empty()) return {};
	auto file = manifest.root / manifest.cover;
	if (Linked(manifest.root / ".aeg") || Linked(file.parent_path()) || Linked(file) || !fs::is_regular_file(file)) return {};
	return file;
}

Manifest SetCover(Manifest const& expected, Path const& source,
                  std::function<bool(std::string const&)> const& can_decode) {
	auto bytes = ReadBytes(source);
	auto extension = bytes.starts_with("\x89PNG\r\n\x1a\n") ? ".png"
	               : bytes.starts_with("\xff\xd8\xff") ? ".jpg" : "";
	if (!*extension || !can_decode(bytes)) throw Error("Cannot read this PNG or JPEG cover");
	agi::Sha256 hash;
	hash.Update(bytes);
	auto relative = Path(".aeg/covers") / (hash.HexDigest() + extension);
	WriteLock lock(LockPath(expected.root));
	auto current = OpenExpected(expected);
	auto target = current.root / relative;
	auto publish_image = [&] {
		if (Linked(current.root / ".aeg") || Linked(target.parent_path()) || Linked(target)) throw Error("Invalid cover location");
		fs::create_directory(target.parent_path());
		if (fs::exists(target)) {
			if (ReadBytes(target) != bytes) throw Error("A different file occupies the cover location");
			return;
		}
		agi::io::Save output(target, true);
		output.Get().write(bytes.data(), bytes.size());
		output.Commit();
	};
	if (relative == current.cover) {
		publish_image();
		return current;
	}
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	fields["cover"] = relative.generic_string();
	json::Object history;
	history["operation"] = "set_cover";
	history["previous_cover"] = current.cover.generic_string();
	history["cover"] = relative.generic_string();
	CommitChange(current, fields, std::move(history), publish_image);
	return Open(current.root);
}

bool detail::ContainsOutput(Manifest const& project, std::string const& task, RegistrationOutput const& output) {
	WriteLock lock(LockPath(project.root));
	auto current = Open(project.root);
	if (current.kind != Kind::Project || current.id != project.id) throw Error("The project at this location changed");
	auto const json = Parse(current.bytes);
	return FindOutput(static_cast<json::Object const&>(json).at("assets"), task, output, false);
}

bool detail::PublishAsset(Manifest const& project, std::string const& task, RegistrationOutput const& output,
                          FileStamp const& verified, bool existing_only) {
	WriteLock lock(LockPath(project.root));
	auto current = Open(project.root);
	if (current.kind != Kind::Project || current.id != project.id) throw Error("The project at this location changed");
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	auto& assets = static_cast<json::Array&>(fields.at("assets"));
	auto path = output.relative.generic_string();
	auto verify = [&] {
		if (InspectFile(current, output.relative) != verified) throw Error("The project file changed before registration");
	};
	verify();
	if (FindOutput(assets, task, output, !existing_only)) return true;
	if (existing_only) return false;

	std::string kind = "file";
	size_t matched = 0;
	for (auto const& [role, folder] : current.folders) {
		if (folder.size() > matched && path.starts_with(folder + "/")) {
			kind = role; matched = folder.size();
		}
	}
	json::Object asset;
	asset["asset_id"] = output.asset_id;
	asset["kind"] = kind;
	asset["path"] = path;
	asset["size"] = output.bytes;
	asset["sha256"] = output.sha256;
	asset["origin_task_id"] = task;
	asset["output_id"] = output.id;
	assets.emplace_back(std::move(asset));
	json::Object history;
	history["operation"] = "register_asset";
	history["asset_id"] = output.asset_id;
	history["path"] = path;
	CommitChange(current, fields, std::move(history), verify);
	return true;
}

namespace {
bool Under(std::string const& path, std::string const& prefix) {
	return path == prefix || (path.size() > prefix.size() && path.starts_with(prefix) && path[prefix.size()] == '/');
}

json::Array& Assets(json::UnknownElement& json) { return static_cast<json::Array&>(static_cast<json::Object&>(json).at("assets")); }

// A file or folder of the project, checked while the caller holds the manifest write lock.
struct Entry {
	Manifest current;
	Path parent, source;
	bool directory;
};
Entry Inspect(Manifest const& expected, Path const& relative) {
	auto leaf = relative.filename();
	if (relative.empty() || leaf.empty() || relative.has_root_path() || relative != relative.lexically_normal()
	    || leaf == "." || leaf == ".." || InternalDirectoryName(leaf))
		throw Error("Choose a file or folder inside this project");
	auto current = Open(expected.root);
	if (current.kind != Kind::Project || current.id != expected.id || current.root != expected.root || Linked(current.root))
		throw Error("The project at this location changed");
	auto parent = ProjectDirectory(current, relative.parent_path());
	auto source = parent / leaf;
	if (Linked(source)) throw Error("Linked project file or folder: " + source.string());
	auto status = fs::symlink_status(source);
	bool directory = fs::is_directory(status);
	if (!fs::is_regular_file(status) && !directory) throw Error("Missing project file or folder: " + source.string());
	if (directory && PathOccupied(source / ".aeg")) throw Error("This folder is a nested project: " + source.string());
	return {std::move(current), std::move(parent), std::move(source), directory};
}

// Another project inside a folder would be carried off or deleted with it.
void CheckNoNestedProject(Entry const& entry) {
	if (!entry.directory) return;
	for (fs::recursive_directory_iterator it(entry.source), end; it != end; ++it) {
		Path path(it->path());
		if (Linked(path)) { it.disable_recursion_pending(); continue; }
		if (it->is_directory() && PathOccupied(path / ".aeg"))
			throw Error("This folder contains another project: " + path.string() + ". Move or remove that project from the home page first.");
	}
}

// JSON elements move but never copy.
json::Object Clone(json::Object const& object) {
	std::ostringstream text;
	agi::JsonWriter::Write(object, text);
	auto copy = Parse(text.str());
	return std::move(static_cast<json::Object&>(copy));
}

void Step(std::string_view name) {
	if (file_operation_hooks.step) file_operation_hooks.step(name);
}

bool SameVolume(Path const& a, Path const& b) {
	if (file_operation_hooks.same_volume) return file_operation_hooks.same_volume(a, b);
	return SameRemovalMount(InspectRemovalEntry(a), InspectRemovalEntry(b));
}

bool Flag(json::Object const& object, char const *key) {
	auto it = object.find(key);
	return it != object.end() && static_cast<json::Boolean const&>(it->second);
}

// Whether the entry at path is the one an operation recorded.
bool Matches(Path const& path, std::string const& identity) {
	if (identity.empty() || !PathOccupied(path) || Linked(path)) return false;
	try { return EntryIdentity(path) == identity; }
	catch (std::exception const&) { return false; }
}

std::string Relative(Manifest const& project, Path const& path) { return Path(path.lexically_relative(project.root)).generic_string(); }

void RewritePaths(json::UnknownElement& json, std::string const& from, std::string const& next) {
	auto& fields = static_cast<json::Object&>(json);
	auto moved = [&](json::String& path) { if (Under(path, from)) path = next + path.substr(from.size()); };
	for (json::Object& asset : Assets(json))
		moved(static_cast<json::String&>(asset.at("path")));
	for (auto& [role, folder] : static_cast<json::Object&>(fields.at("template_snapshot")))
		moved(static_cast<json::String&>(folder));
}

bool HasEvent(Manifest const& project, std::string const& id) {
	auto json = Parse(project.bytes);
	for (json::Object const& event : static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history")))
		if (AssetString(event, "event_id") == id) return true;
	return false;
}

// Checkpoints live with the manifest they describe, so they move with the project and are read under its lock.
Path PendingDirectory(Manifest const& project) { return project.root / ".aeg" / "pending"; }
void SavePending(Manifest const& project, json::Object const& step) {
	auto directory = PendingDirectory(project);
	if (Linked(directory)) throw Error("Invalid checkpoint directory: " + directory.string());
	fs::create_directory(directory);
	WriteJson(directory / (AssetString(step, "id") + ".json"), step);
}
void ClearPending(Manifest const& project, std::string const& id) {
	std::error_code ignored;
	fs::remove(PendingDirectory(project) / (id + ".json"), ignored);
}

// Moves the entry to `to` (relative to the project) and rewrites the manifest records under it. The rename itself
// never replaces anything: a file being replaced is first set aside under a working name and put back if the move or
// the manifest save fails. A checkpoint covers the time between the rename and the manifest save.
Manifest Relocate(Entry const& entry, Path const& relative, Path const& to, bool replace,
                  std::function<bool(Path const&)> const& in_use, json::Object history) {
	auto const& current = entry.current;
	auto destination = ProjectDirectory(current, to.parent_path());
	auto target = destination / to.filename();
	auto name = to.filename().string();
	// A change of letter case alone names the same entry on a case-insensitive volume.
	bool case_only = PathOccupied(target) && fs::equivalent(entry.source, target);
	bool occupied = PathOccupied(target) && !case_only;
	if (occupied && !replace) throw Error("Something named " + name + " already exists in this folder");
	if (entry.directory && ContainsPath(entry.source, destination)) throw Error("A folder cannot be moved into itself");
	if (occupied) {
		if (entry.directory || Linked(target) || !fs::is_regular_file(fs::symlink_status(target)))
			throw Error("Only a file can replace a file: " + target.string());
		if (RegisteredPath(current, to)) throw Error("Remove the registration of " + to.generic_string() + " before replacing it");
		if (in_use && in_use(target)) throw Error("Close it in the editor before replacing it: " + target.string());
	}
	if (in_use && in_use(entry.source)) throw Error("Close it in the editor before moving or renaming it: " + entry.source.string());
	CheckNoNestedProject(entry);

	auto from = relative.generic_string(), next = to.generic_string();
	auto json = Parse(current.bytes);
	auto& fields = static_cast<json::Object&>(json);
	RewritePaths(json, from, next);
	auto id = NewId();
	history["event_id"] = id;
	history["from"] = from;
	history["to"] = next;
	history["identity"] = EntryIdentity(entry.source);
	if (occupied) history["replaced"] = true;
	Path aside;
	if (occupied) aside = destination / (".aegisub-replace-" + id + ".tmp");
	json::Object step;
	step["id"] = id;
	step["kind"] = "relocate";
	step["revision"] = current.revision;
	step["history"] = Clone(history);
	if (occupied) step["aside"] = Relative(current, aside);
	auto out = PrepareChange(current, fields, std::move(history));
	if (Open(current.root).bytes != current.bytes) throw Error("The manifest changed while saving.");
	SavePending(current, step);
	auto move = [&](Path const& a, Path const& b) {
		if (!case_only) return MoveNoReplace(a, b);
		auto temp = entry.parent / (".aegisub-rename-" + NewId() + ".tmp");
		if (!MoveNoReplace(a, temp)) return false;
		bool done = false;
		try { done = MoveNoReplace(temp, b); }
		catch (...) { MoveNoReplace(temp, a); throw; }
		if (!done) MoveNoReplace(temp, a);
		return done;
	};
	bool set_aside = false;
	auto put_back = [&] {
		if (!set_aside) return true;
		try { return MoveNoReplace(aside, target); } catch (...) { return false; }
	};
	auto unrecovered = [&] { return set_aside ? " The replaced file is kept at " + aside.string() + "." : std::string(); };
	// Once the entry is back where it was, the checkpoint has nothing left to finish.
	auto rolled_back = [&] { ClearPending(current, id); };
	if (occupied) {
		bool ok = false;
		try { ok = MoveNoReplace(target, aside); } catch (...) {}
		if (!ok) { rolled_back(); throw Error("Cannot set aside " + target.string()); }
		set_aside = true;
	}
	bool done = false;
	try { done = move(entry.source, target); }
	catch (...) {
		if (!put_back()) throw Error("Cannot move " + entry.source.string() + "." + unrecovered());
		rolled_back();
		throw;
	}
	if (!done) {
		if (!put_back()) throw Error(name + " appeared in this folder during the move." + unrecovered());
		rolled_back();
		throw Error("Something named " + name + " already exists in this folder");
	}
	Step("relocate:moved");
	try { out->Commit(); }
	catch (std::exception const& e) {
		bool restored = false;
		try { restored = move(target, entry.source); } catch (...) {}
		if (!restored)
			throw Error("Moved to " + target.string() + ", but the project record could not be saved (" + e.what()
			            + "). Move it back to " + entry.source.string() + "." + unrecovered());
		if (!put_back()) throw Error(std::string(e.what()) + unrecovered());
		rolled_back();
		throw;
	}
	if (set_aside) {
		std::error_code ignored;
		fs::remove(aside, ignored);
	}
	ClearPending(current, id);
	return Open(current.root);
}

// What a move between volumes found at its source: each entry's path inside it, and the state it must still have
// to be removed afterwards. Folders are compared by identity only, since new files change their times.
struct TreeItem {
	std::string path;
	bool directory;
	std::string state;
	bool operator==(TreeItem const&) const = default;
};
std::string ItemState(Path const& path, bool directory) {
	auto entry = InspectRemovalEntry(path);
	if (entry.directory != directory) return {};
	return entry.volume + ":" + entry.identity + (directory ? "" : "/" + entry.change);
}
std::vector<TreeItem> Snapshot(Path const& source) {
	std::vector<TreeItem> items;
	auto add = [&](Path const& path, std::string relative) {
		RemovalEntry entry;
		try { entry = InspectRemovalEntry(path); }
		catch (std::exception const&) { throw Error("Only ordinary files and folders can move to another volume: " + path.string()); }
		items.push_back({std::move(relative), entry.directory, ItemState(path, entry.directory)});
	};
	add(source, {});
	if (fs::is_directory(fs::symlink_status(source)))
		for (auto const& item : fs::recursive_directory_iterator(source))
			add(Path(item.path()), Path(Path(item.path()).lexically_relative(source)).generic_string());
	return items;
}
Path ItemPath(Path const& base, TreeItem const& item) { return item.path.empty() ? base : base / Path(item.path); }
std::string FileSha256(Path const& file) {
	std::ifstream in(file, std::ios::binary);
	if (!in) throw Error("Cannot read " + file.string());
	agi::Sha256 hash;
	std::vector<char> buffer(1 << 20);
	while (in) {
		in.read(buffer.data(), buffer.size());
		if (in.gcount() > 0) hash.Update(buffer.data(), static_cast<size_t>(in.gcount()));
	}
	if (in.bad()) throw Error("Cannot read " + file.string());
	return hash.HexDigest();
}
json::Array ItemsJson(std::vector<TreeItem> const& items) {
	json::Array result;
	for (auto const& item : items) {
		json::Object value;
		value["path"] = item.path;
		value["directory"] = item.directory;
		value["state"] = item.state;
		result.emplace_back(std::move(value));
	}
	return result;
}
std::vector<TreeItem> ReadItems(json::Object const& step) {
	std::vector<TreeItem> items;
	for (json::Object const& value : static_cast<json::Array const&>(step.at("items")))
		items.push_back({AssetString(value, "path"), Flag(value, "directory"), AssetString(value, "state")});
	return items;
}

// Removes from the old place only what is still as it was copied, deepest first, and folders only once empty.
// Returns what stayed, relative to the project.
std::vector<Path> CleanSource(Manifest const& project, Path const& source, std::vector<TreeItem> const& items) {
	for (auto it = items.rbegin(); it != items.rend(); ++it) {
		auto path = ItemPath(source, *it);
		if (!PathOccupied(path) || Linked(path)) continue;
		std::string state;
		try { state = ItemState(path, it->directory); } catch (std::exception const&) { continue; }
		std::error_code ignored;
		if (state == it->state) fs::remove(path, ignored);
	}
	std::vector<Path> left;
	if (!PathOccupied(source)) return left;
	std::error_code error;
	if (fs::is_directory(fs::symlink_status(source))) {
		for (fs::recursive_directory_iterator it(source, fs::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)) {
			if (left.size() >= 50) break;
			if (!it->is_directory(error)) left.emplace_back(Relative(project, Path(it->path())));
		}
	}
	if (left.empty()) left.emplace_back(Relative(project, source));
	return left;
}

MoveOutcome MoveAcross(Entry const& entry, Path const& relative, Path const& to, std::function<bool(Path const&)> const& in_use,
                       std::stop_token stop, CopyProgress const& progress) {
	auto const& current = entry.current;
	auto destination = ProjectDirectory(current, to.parent_path());
	auto target = destination / to.filename();
	auto name = to.filename().string();
	if (PathOccupied(target)) throw Error("Something named " + name + " already exists in this folder");
	if (in_use && in_use(entry.source)) throw Error("Close it in the editor before moving it: " + entry.source.string());
	CheckNoNestedProject(entry);
	auto items = Snapshot(entry.source);

	auto id = NewId();
	auto from = relative.generic_string(), next = to.generic_string();
	json::Object history;
	history["operation"] = "move_entry";
	history["event_id"] = id;
	history["from"] = from;
	history["to"] = next;
	history["across_volumes"] = true;
	auto temp = destination / (".aegisub-move-" + id + ".tmp");
	json::Object step;
	step["id"] = id;
	step["kind"] = "across";
	step["revision"] = current.revision;
	step["history"] = Clone(history);
	step["temp"] = Relative(current, temp);
	step["items"] = ItemsJson(items);
	SavePending(current, step);
	auto discard = [&](Path const& copy) {
		std::error_code ignored;
		fs::remove_all(copy, ignored);
		ClearPending(current, id);
	};
	try {
		int64_t done = 0, total = static_cast<int64_t>(std::count_if(items.begin(), items.end(), [](auto const& i) { return !i.directory; }));
		for (auto const& item : items) {
			CheckStop(stop);
			auto copy = ItemPath(temp, item);
			if (item.directory) {
				if (!fs::create_directory(copy)) throw Error("Unexpected entry in the new folder: " + copy.string());
				continue;
			}
			if (PathOccupied(copy)) throw Error("Unexpected entry in the new folder: " + copy.string());
			auto original = ItemPath(entry.source, item);
			if (progress) progress(done, total);
			CopyContents(original, copy, stop);
			++done;
			if (FileSha256(original) != FileSha256(copy)) throw Error("The copy of " + original.string() + " does not match it.");
		}
		if (Snapshot(entry.source) != items) throw Error(from + " changed during the move. Nothing was moved.");
		step["copy_identity"] = EntryIdentity(temp);
		SavePending(current, step);
	}
	catch (...) { discard(temp); throw; }
	Step("across:copied");
	bool placed = false;
	try { placed = MoveNoReplace(temp, target); }
	catch (...) { discard(temp); throw; }
	if (!placed) {
		discard(temp);
		throw Error(name + " appeared in this folder during the move. Nothing was moved.");
	}
	auto json = Parse(current.bytes);
	RewritePaths(json, from, next);
	// Until the record is saved the source is untouched, so the copy is what goes.
	try { CommitChange(current, static_cast<json::Object&>(json), std::move(history)); }
	catch (...) { discard(target); throw; }
	Step("across:committed");
	auto left = CleanSource(current, entry.source, items);
	ClearPending(current, id);
	return {Open(current.root), to, std::move(left)};
}

// Why an operation in the history cannot be undone now, or empty when it can.
std::string UndoBlocker(Manifest const& project, json::Object const& event, bool undone) {
	auto operation = AssetString(event, "operation");
	if (undone) return "Already undone.";
	if (operation == "delete_entry") return "Permanent deletion cannot be undone.";
	if (operation == "unregister_assets") return "Register the files again to bring the records back.";
	if (operation != "rename_entry" && operation != "move_entry" && operation != "trash_entry") return "This undid an earlier operation.";
	if (Flag(event, "across_volumes")) return "A move between volumes cannot be undone. Move it back instead.";
	if (Flag(event, "replaced")) return "The file it replaced is gone, so this cannot be undone.";
	auto identity = AssetString(event, "identity");
	if (identity.empty()) return "Recorded before undo was available.";
	Path from(AssetString(event, operation == "trash_entry" ? "path" : "from"));
	try { ProjectDirectory(project, from.parent_path()); }
	catch (std::exception const&) { return "The folder " + from.parent_path().generic_string() + " is no longer there."; }
	if (PathOccupied(project.root / from)) return from.generic_string() + " is now taken by another file or folder.";
	if (operation == "trash_entry") {
		if (!FindTrashed(project.root / from, identity)) return "It is no longer in the system Trash.";
		return {};
	}
	auto to = AssetString(event, "to");
	if (!Matches(project.root / Path(to), identity)) return to + " is no longer there, or something else has its name.";
	return {};
}

std::set<std::string> UndoneEvents(json::Array const& history) {
	std::set<std::string> undone;
	for (json::Object const& event : history)
		if (auto id = AssetString(event, "undoes"); !id.empty()) undone.insert(id);
	return undone;
}

bool FileOperation(std::string const& operation) {
	for (auto name : {"rename_entry", "move_entry", "trash_entry", "delete_entry", "unregister_assets", "undo_rename",
	                  "undo_move", "restore_entry"})
		if (operation == name) return true;
	return false;
}

UndoOutcome RestoreTrashed(Manifest const& current, json::Object const& event) {
	Path relative(AssetString(event, "path"));
	auto original = current.root / relative;
	auto found = FindTrashed(original, AssetString(event, "identity"));
	if (!found) throw Error("It is no longer in the system Trash.");
	if (!MoveNoReplace(found->item, original)) throw Error(relative.generic_string() + " is now taken by another file or folder.");
	UndoOutcome result{current, {}, relative, true, {}};
	try {
		auto json = Parse(current.bytes);
		auto& assets = Assets(json);
		json::Array ids;
		auto removed = event.find("removed");
		if (removed != event.end()) {
			for (json::Object const& asset : static_cast<json::Array const&>(removed->second)) {
				auto path = AssetString(asset, "path"), id = AssetString(asset, "asset_id");
				auto file = current.root / Path(path);
				std::error_code error;
				if (!Under(path, relative.generic_string()) || Linked(file) || !fs::is_regular_file(fs::symlink_status(file))
				    || static_cast<int64_t>(fs::file_size(file, error)) != static_cast<json::Integer const&>(asset.at("size")) || error)
					continue;
				bool taken = false;
				for (json::Object const& existing : assets)
					taken = taken || AssetString(existing, "asset_id") == id || AssetString(existing, "path") == path;
				if (taken) continue;
				assets.emplace_back(Clone(asset));
				ids.emplace_back(id);
				result.assets.push_back({id, AssetString(asset, "origin_task_id"), AssetString(asset, "output_id"), Path(path)});
			}
		}
		json::Object history;
		history["operation"] = "restore_entry";
		history["path"] = relative.generic_string();
		history["undoes"] = AssetString(event, "event_id");
		history["assets"] = std::move(ids);
		CommitChange(current, static_cast<json::Object&>(json), std::move(history));
	}
	catch (...) {
		try { MoveNoReplace(original, found->item); } catch (...) {}
		throw;
	}
	if (!found->info.empty()) {
		std::error_code ignored;
		fs::remove(found->info, ignored);
	}
	result.project = Open(current.root);
	return result;
}

Manifest CurrentProject(Manifest const& expected) {
	auto current = Open(expected.root);
	if (current.kind != Kind::Project || current.id != expected.id || current.root != expected.root)
		throw Error("The project at this location changed");
	return current;
}

InterruptedOperation ResumeOne(Manifest const& current, json::Object const& step) {
	auto const& history = static_cast<json::Object const&>(step.at("history"));
	Path from(AssetString(history, "from")), to(AssetString(history, "to"));
	InterruptedOperation result{AssetString(step, "id"), AssetString(history, "operation"), from, to, InterruptedOperation::NeedsCheck, {}};
	bool committed = HasEvent(current, result.id);
	if (AssetString(step, "kind") == "across") {
		Path temp = current.root / Path(AssetString(step, "temp"));
		if (committed) {
			result.left = CleanSource(current, current.root / from, ReadItems(step));
			result.state = InterruptedOperation::Finished;
			return result;
		}
		// The copy was never recorded, so the source is whole and the copy goes.
		std::error_code ignored;
		if (PathOccupied(temp)) fs::remove_all(temp, ignored);
		if (Matches(current.root / to, AssetString(step, "copy_identity"))) fs::remove_all(current.root / to, ignored);
		result.state = InterruptedOperation::RolledBack;
		return result;
	}
	auto identity = AssetString(history, "identity");
	Path aside = step.contains("aside") ? current.root / Path(AssetString(step, "aside")) : Path();
	auto remove_aside = [&] {
		std::error_code ignored;
		if (!aside.empty() && PathOccupied(aside)) fs::remove(aside, ignored);
	};
	if (committed) {
		remove_aside();
		result.state = InterruptedOperation::Finished;
		return result;
	}
	if (current.revision == static_cast<json::Integer const&>(step.at("revision"))) {
		auto source = current.root / from, target = current.root / to;
		if (Matches(source, identity)) {
			if (!aside.empty() && PathOccupied(aside) && !PathOccupied(target) && !MoveNoReplace(aside, target)) {
				result.left.push_back(Relative(current, aside));
				return result;
			}
			result.state = InterruptedOperation::RolledBack;
			return result;
		}
		if (Matches(target, identity) && !PathOccupied(source)) {
			auto json = Parse(current.bytes);
			RewritePaths(json, from.generic_string(), to.generic_string());
			auto record = Clone(history);
			record["recovered"] = true;
			CommitChange(current, static_cast<json::Object&>(json), std::move(record));
			remove_aside();
			result.state = InterruptedOperation::Finished;
			return result;
		}
	}
	if (!aside.empty() && PathOccupied(aside)) result.left.push_back(Relative(current, aside));
	return result;
}
}

bool detail::RegisteredPath(Manifest const& project, Path const& relative) {
	auto json = Parse(project.bytes);
	auto path = relative.generic_string();
	for (json::Object const& asset : Assets(json))
		if (AssetString(asset, "path") == path) return true;
	return false;
}

size_t CountAssets(Manifest const& project, Path const& relative) {
	auto json = Parse(project.bytes);
	auto path = relative.generic_string();
	size_t count = 0;
	for (json::Object const& asset : Assets(json))
		count += path.empty() || Under(AssetString(asset, "path"), path);
	return count;
}

Manifest RenameEntry(Manifest const& expected, Path const& relative, std::string const& name,
                     std::function<bool(Path const&)> const& in_use) {
	CheckPortableName(name);
	WriteLock lock(LockPath(expected.root));
	auto entry = Inspect(expected, relative);
	if (name == relative.filename().string()) return entry.current;
	json::Object history;
	history["operation"] = "rename_entry";
	return Relocate(entry, relative, relative.parent_path() / name, false, in_use, std::move(history));
}

MoveOutcome MoveEntry(Manifest const& expected, Path const& relative, Path const& folder, NameConflict conflict,
                      std::function<bool(Path const&)> const& in_use, std::stop_token stop, CopyProgress const& progress) {
	WriteLock lock(LockPath(expected.root));
	auto entry = Inspect(expected, relative);
	auto destination = ProjectDirectory(entry.current, folder);
	if (folder == relative.parent_path()) return {entry.current, relative, {}};
	bool across = !SameVolume(entry.parent, destination);
	if (across && conflict == NameConflict::Replace)
		throw Error("A move to another volume cannot replace a file. Choose Keep Both or Skip.");
	auto name = relative.filename().string();
	if (PathOccupied(destination / name)) {
		if (conflict == NameConflict::Skip) return {entry.current, std::nullopt, {}};
		if (conflict == NameConflict::KeepBoth) {
			for (int n = 2; PathOccupied(destination / name); ++n) {
				if (n > 1000) throw Error("No free name for " + relative.filename().string());
				name = Numbered(relative.filename().string(), entry.directory, n);
			}
		}
	}
	auto to = folder / name;
	if (across) {
		if (entry.directory && ContainsPath(entry.source, destination)) throw Error("A folder cannot be moved into itself");
		return MoveAcross(entry, relative, to, in_use, stop, progress);
	}
	json::Object history;
	history["operation"] = "move_entry";
	return {Relocate(entry, relative, to, conflict == NameConflict::Replace, in_use, std::move(history)), to, {}};
}

RemovalOutcome RemoveEntry(Manifest const& expected, Path const& relative, EntryRemoval mode,
                           std::function<void(Path const&)> const& dispose, std::function<bool(Path const&)> const& in_use) {
	WriteLock lock(LockPath(expected.root));
	auto entry = Inspect(expected, relative);
	auto const& current = entry.current;
	auto path = relative.generic_string();
	auto json = Parse(current.bytes);
	auto& assets = Assets(json);
	std::string identity;
	auto save = [&](auto&& drop, char const *operation, bool complete) {
		RemovalOutcome result{current, {}, complete};
		json::Array kept, ids, removed;
		for (json::Object& asset : assets) {
			if (drop(asset)) {
				result.assets.push_back(AssetString(asset, "asset_id"));
				ids.emplace_back(result.assets.back());
				removed.emplace_back(Clone(asset));
			}
			else kept.emplace_back(std::move(asset));
		}
		if (result.assets.empty() && !complete) return result;
		assets = std::move(kept);
		json::Object history;
		history["operation"] = operation;
		history["path"] = path;
		history["assets"] = std::move(ids);
		// What a restore from the Trash needs to find the entry and bring its records back.
		if (mode == EntryRemoval::Trash && complete) {
			history["identity"] = identity;
			history["removed"] = std::move(removed);
		}
		CommitChange(current, static_cast<json::Object&>(json), std::move(history));
		result.project = Open(current.root);
		return result;
	};
	if (mode == EntryRemoval::Unregister)
		return save([&](json::Object const& asset) { return Under(AssetString(asset, "path"), path); }, "unregister_assets", false);

	if (in_use && in_use(entry.source)) throw Error("Close it in the editor before removing it: " + entry.source.string());
	CheckNoNestedProject(entry);
	identity = EntryIdentity(entry.source);
	std::exception_ptr failure;
	try {
		if (dispose) dispose(entry.source);
		else if (mode == EntryRemoval::Permanent) fs::remove_all(entry.source);
		else throw Error("The system Trash is not available");
	}
	catch (...) { failure = std::current_exception(); }
	bool removed = !PathOccupied(entry.source);
	// A partly finished removal forgets only the assets whose files are already gone.
	auto gone = [&](json::Object const& asset) {
		auto asset_path = AssetString(asset, "path");
		return Under(asset_path, path) && !PathOccupied(current.root / asset_path);
	};
	RemovalOutcome result;
	try { result = save(gone, mode == EntryRemoval::Trash ? "trash_entry" : "delete_entry", removed); }
	catch (std::exception const& e) {
		if (failure) std::rethrow_exception(failure);
		throw Error("Removed " + entry.source.string() + ", but the project record could not be saved: " + e.what());
	}
	if (failure) std::rethrow_exception(failure);
	return result;
}

std::vector<FileHistoryEntry> FileHistory(Manifest const& project, size_t limit) {
	auto json = Parse(project.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	auto undone = UndoneEvents(history);
	std::vector<FileHistoryEntry> result;
	for (auto it = history.rbegin(); it != history.rend() && result.size() < limit; ++it) {
		auto const& event = static_cast<json::Object const&>(*it);
		FileHistoryEntry entry;
		entry.operation = AssetString(event, "operation");
		if (!FileOperation(entry.operation)) continue;
		entry.event_id = AssetString(event, "event_id");
		if (auto at = event.find("at"); at != event.end()) entry.at = static_cast<json::Integer const&>(at->second);
		bool removal = event.contains("path");
		entry.from = Path(AssetString(event, removal ? "path" : "from"));
		if (!removal) entry.to = Path(AssetString(event, "to"));
		if (auto assets = event.find("assets"); assets != event.end()) entry.assets = static_cast<json::Array const&>(assets->second).size();
		entry.undone = undone.contains(entry.event_id);
		try { entry.blocked = UndoBlocker(project, event, entry.undone); }
		catch (std::exception const& e) { entry.blocked = e.what(); }
		result.push_back(std::move(entry));
	}
	return result;
}

UndoOutcome UndoFileOperation(Manifest const& expected, std::string const& event_id, std::function<bool(Path const&)> const& in_use) {
	WriteLock lock(LockPath(expected.root));
	auto current = CurrentProject(expected);
	auto json = Parse(current.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	auto undone = UndoneEvents(history);
	for (json::Object const& event : history) {
		if (AssetString(event, "event_id") != event_id) continue;
		auto operation = AssetString(event, "operation");
		if (auto blocked = UndoBlocker(current, event, undone.contains(event_id)); !blocked.empty()) throw Error(blocked);
		if (operation == "trash_entry") {
			if (in_use && in_use(current.root / Path(AssetString(event, "path"))))
				throw Error("Close it in the editor before restoring it.");
			return RestoreTrashed(current, event);
		}
		Path from(AssetString(event, "from")), to(AssetString(event, "to"));
		auto entry = Inspect(current, to);
		json::Object record;
		record["operation"] = operation == "rename_entry" ? "undo_rename" : "undo_move";
		record["undoes"] = event_id;
		auto project = Relocate(entry, to, from, false, in_use, std::move(record));
		return {std::move(project), to, from, false, {}};
	}
	throw Error("This operation is no longer in the project history.");
}

std::vector<InterruptedOperation> ResumeFileOperations(Manifest const& expected) {
	if (!PathOccupied(PendingDirectory(expected))) return {};
	WriteLock lock(LockPath(expected.root));
	auto current = CurrentProject(expected);
	auto directory = PendingDirectory(current);
	if (Linked(directory) || !fs::is_directory(fs::symlink_status(directory))) throw Error("Invalid checkpoint directory: " + directory.string());
	std::vector<Path> files;
	for (auto const& item : fs::directory_iterator(directory)) {
		Path file(item.path());
		if (file.extension() == ".json" && ValidId(file.stem().string()) && !Linked(file)) files.push_back(file);
	}
	std::sort(files.begin(), files.end());
	std::vector<InterruptedOperation> result;
	for (auto const& file : files) {
		InterruptedOperation outcome;
		outcome.id = file.stem().string();
		try {
			auto json = Parse(ReadBytes(file));
			outcome = ResumeOne(current, static_cast<json::Object const&>(json));
			current = Open(current.root);
		}
		catch (std::exception const&) { outcome.state = InterruptedOperation::NeedsCheck; }
		if (outcome.state != InterruptedOperation::NeedsCheck) ClearPending(current, outcome.id);
		result.push_back(std::move(outcome));
	}
	return result;
}

void DismissFileOperation(Manifest const& expected, std::string const& id) {
	if (!ValidId(id)) throw Error("Invalid operation id");
	WriteLock lock(LockPath(expected.root));
	ClearPending(CurrentProject(expected), id);
}

namespace {
// The media paths an Aegisub subtitle file keeps in its project section.
std::vector<std::string> StoredMedia(Path const& subtitle) {
	std::vector<std::string> paths;
	std::ifstream in(subtitle, std::ios::binary);
	std::string line;
	bool garbage = false;
	for (int n = 0; std::getline(in, line) && n < 20000; ++n) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (!line.empty() && line.front() == '[') { garbage = line == "[Aegisub Project Garbage]"; continue; }
		if (!garbage) continue;
		for (auto key : {"Audio File: ", "Video File: ", "Timecodes File: ", "Keyframes File: "})
			if (std::string_view prefix(key); line.starts_with(prefix) && line.size() > prefix.size()
			    && !line.substr(prefix.size()).starts_with("?dummy"))
				paths.push_back(line.substr(prefix.size()));
	}
	return paths;
}
bool SubtitleFile(Path const& path) {
	auto ext = path.extension().string();
	std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return ext == ".ass" || ext == ".ssa";
}
}

FolderMovePreview PreviewFolderMove(Manifest const& expected, Path const& parent) {
	auto folder = Open(expected.root);
	if (folder.id != expected.id || folder.kind != expected.kind || folder.bytes != expected.bytes)
		throw Error("The folder changed. Open it again.");
	if (folder.kind == Kind::Project)
		if (auto series = ParentSeries(folder))
			throw Error(folder.name + " is an episode of " + series->name + ". Move the series, or remove the episode from it first.");
	if (!parent.is_absolute() || Linked(parent) || !fs::is_directory(parent)) throw Error("Choose an existing folder to move it into.");
	Path target_parent(fs::canonical(parent));
	if (ContainsPath(folder.root, target_parent)) throw Error("A folder cannot be moved into itself.");
	FolderMovePreview preview{folder, target_parent / folder.root.filename(), false, 0, {}, {}};
	if (target_parent == folder.root.parent_path()) throw Error("It is already in this folder.");
	if (PathOccupied(preview.target)) throw Error("Something named " + folder.root.filename().string() + " already exists there.");
	preview.across_volumes = !SameVolume(folder.root, target_parent);
	for (auto const& episode : folder.episodes) {
		try {
			auto child = Open(folder.root / episode.relative);
			if (child.id == episode.project_id) preview.episodes.push_back(std::move(child));
		}
		catch (std::exception const&) {}
	}
	for (fs::recursive_directory_iterator it(folder.root), end; it != end; ++it) {
		if (Linked(Path(it->path()))) { it.disable_recursion_pending(); continue; }
		if (!it->is_regular_file()) continue;
		++preview.files;
		Path subtitle(it->path());
		if (!SubtitleFile(subtitle) || preview.external.size() >= 100) continue;
		for (auto const& stored : StoredMedia(subtitle)) {
			Path media(stored);
			auto resolved = media.is_absolute() ? media : Path((subtitle.parent_path() / media).lexically_normal());
			if (!ContainsPath(folder.root, resolved))
				preview.external.push_back(Path(subtitle.lexically_relative(folder.root)).generic_string() + " → " + stored);
		}
	}
	return preview;
}

FolderMoveOutcome MoveFolder(FolderMovePreview const& preview, std::function<void(Manifest const&)> const& registered,
                             std::stop_token stop, CopyProgress const& progress) {
	auto const& folder = preview.folder;
	auto current = Open(folder.root);
	if (current.bytes != folder.bytes) throw Error("The folder changed. Open it again.");
	auto parent = preview.target.parent_path();
	if (PathOccupied(preview.target)) throw Error("Something named " + preview.target.filename().string() + " already exists there.");
	auto id = NewId();
	json::Object history;
	history["operation"] = "move_folder";
	history["event_id"] = id;
	history["from"] = folder.root.string();
	history["to"] = preview.target.string();
	FolderMoveOutcome outcome;
	auto record = [&](Path const& root) {
		WriteLock lock(LockPath(root));
		auto moved = Open(root);
		if (preview.across_volumes) history["across_volumes"] = true;
		auto json = Parse(moved.bytes);
		CommitChange(moved, static_cast<json::Object&>(json), std::move(history));
		return Open(root);
	};
	if (!preview.across_volumes) {
		CheckStop(stop);
		if (!MoveNoReplace(folder.root, preview.target)) throw Error("Something named " + preview.target.filename().string() + " appeared there.");
		outcome.moved = record(preview.target);
		if (registered) registered(outcome.moved);
		return outcome;
	}
	auto items = Snapshot(folder.root);
	auto temp = parent / (".aegisub-move-" + id + ".tmp");
	auto discard = [&](Path const& copy) { std::error_code ignored; fs::remove_all(copy, ignored); };
	try {
		int64_t done = 0, total = static_cast<int64_t>(std::count_if(items.begin(), items.end(), [](auto const& i) { return !i.directory; }));
		for (auto const& item : items) {
			CheckStop(stop);
			auto copy = ItemPath(temp, item);
			if (item.directory) {
				if (!fs::create_directory(copy)) throw Error("Unexpected entry in the new folder: " + copy.string());
				continue;
			}
			auto original = ItemPath(folder.root, item);
			if (progress) progress(done, total);
			CopyContents(original, copy, stop);
			++done;
			if (FileSha256(original) != FileSha256(copy)) throw Error("The copy of " + original.string() + " does not match it.");
		}
		if (Snapshot(folder.root) != items) throw Error(folder.name + " changed during the move. Nothing was moved.");
	}
	catch (...) { discard(temp); throw; }
	Step("folder:copied");
	bool placed = false;
	try { placed = MoveNoReplace(temp, preview.target); }
	catch (...) { discard(temp); throw; }
	if (!placed) {
		discard(temp);
		throw Error("Something named " + preview.target.filename().string() + " appeared there. Nothing was moved.");
	}
	// Until the registration follows the copy, the old folder is untouched and the copy is what goes.
	try {
		outcome.moved = record(preview.target);
		Step("folder:recorded");
		if (registered) registered(outcome.moved);
	}
	catch (...) { discard(preview.target); throw; }
	Step("folder:registered");
	// Only what is still as it was copied goes, deepest first, folders once empty.
	for (auto it = items.rbegin(); it != items.rend(); ++it) {
		auto path = ItemPath(folder.root, *it);
		if (!PathOccupied(path) || Linked(path)) continue;
		std::string state;
		try { state = ItemState(path, it->directory); } catch (std::exception const&) { continue; }
		std::error_code ignored;
		if (state == it->state) fs::remove(path, ignored);
	}
	std::error_code error;
	if (PathOccupied(folder.root))
		for (fs::recursive_directory_iterator it(folder.root, fs::directory_options::skip_permission_denied, error), end;
		     !error && it != end && outcome.left.size() < 50; it.increment(error))
			if (!it->is_directory(error)) outcome.left.emplace_back(it->path());
	if (PathOccupied(folder.root) && outcome.left.empty()) outcome.left.push_back(folder.root);
	return outcome;
}

Path MovedMedia(Path const& subtitle, std::string const& stored) {
	if (stored.empty() || stored.starts_with("?")) return {};
	std::optional<Manifest> project;
	for (auto root = subtitle.parent_path(); !root.empty(); root = root.parent_path()) {
		std::error_code error;
		if (fs::is_regular_file(root / ".aeg/project.json", error) || fs::is_regular_file(root / ".aeg/series.json", error)) {
			try { project = Open(root); } catch (std::exception const&) {}
			break;
		}
		if (root == root.root_path()) break;
	}
	if (!project) return {};
	auto json = Parse(project->bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	Path media(stored);
	auto inside = Path(subtitle.lexically_relative(project->root));
	// Newest first: each earlier place of the folder, as the subtitle saw it there.
	for (auto it = history.rbegin(); it != history.rend(); ++it) {
		auto const& event = static_cast<json::Object const&>(*it);
		if (AssetString(event, "operation") != "move_folder") continue;
		Path old_root(AssetString(event, "from"));
		if (!old_root.is_absolute()) continue;
		Path candidate;
		if (media.is_absolute()) {
			if (!ContainsPath(old_root, media)) continue;
			candidate = project->root / Path(media.lexically_relative(old_root));
		}
		else candidate = Path(((old_root / inside).parent_path() / media).lexically_normal());
		std::error_code error;
		if (fs::is_regular_file(candidate, error)) return candidate;
	}
	return {};
}
}
