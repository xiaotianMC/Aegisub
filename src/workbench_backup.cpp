// SPDX-License-Identifier: ISC
#include "workbench_backup.h"
#include "workbench_internal.h"

#include <libaegisub/cajun/writer.h>
#include <libaegisub/exception.h>
#include <libaegisub/io.h>
#include <libaegisub/json.h>
#include <libaegisub/sha256.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <cctype>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace workbench {
namespace fs = std::filesystem;
using namespace detail;
using Error = std::runtime_error;

namespace {
constexpr char legacy_list_name[] = "aegisub-backup.json";
// Backup payloads can only contain project metadata and covers under .aeg.
constexpr char list_name[] = ".aeg/aegisub-backup.json";
constexpr int64_t legacy_format = 1, format = 2;
constexpr size_t max_entries = 200000, max_name = 1024;

// The standard path, which the file streams take on every platform.
fs::path const& Native(Path const& path) { return path; }
std::string Lower(std::string text) {
	std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return text;
}
bool IsVideo(Path const& path) {
	static const std::set<std::string> video{".mkv", ".mp4", ".m4v", ".webm", ".avi", ".mov", ".flv", ".ts", ".m2ts", ".mts",
	                                         ".wmv", ".mpg", ".mpeg", ".ogv", ".3gp", ".vob", ".rmvb", ".rm", ".divx", ".y4m"};
	return video.count(Lower(path.extension().string())) > 0;
}
bool IsText(Path const& path) {
	static const std::set<std::string> text{".ass", ".ssa", ".srt", ".vtt", ".sub", ".sbv", ".lrc", ".ttml", ".dfxp", ".txt", ".md"};
	return text.count(Lower(path.extension().string())) > 0;
}
bool Unfinished(Path const& name) {
	auto ext = Lower(name.extension().string());
	return WorkingFile(name) || ext == ".part" || ext == ".ytdl";
}
bool IsInternal(std::string const& part) { return InternalDirectoryName(Path(part)); }

json::UnknownElement Parse(std::string const& bytes) {
	std::istringstream input(bytes);
	return agi::json_util::parse(input);
}
std::string Text(json::Object const& object, char const* key) {
	auto it = object.find(key);
	if (it == object.end()) throw Error(std::string("The backup list has no ") + key);
	return static_cast<json::String const&>(it->second);
}
int64_t Integer(json::Object const& object, char const* key) {
	auto it = object.find(key);
	if (it == object.end()) throw Error(std::string("The backup list has no ") + key);
	return static_cast<json::Integer const&>(it->second);
}

// ---- What goes into a backup -------------------------------------------------------------------------------------

struct Walk {
	Manifest const& folder;
	BackupOptions const& options;
	std::set<std::string> episodes; // relative paths of a series' episode folders
	BackupPlan plan;
	std::vector<std::pair<std::string, int64_t>> manifests; // path, revision
	std::stop_token stop;

	void Exclude(std::string path, char const* reason, int64_t size) {
		plan.excluded.push_back({std::move(path), reason, size});
		plan.excluded_bytes += size;
	}
	static int64_t TreeSize(Path const& directory) {
		int64_t total = 0;
		std::error_code error;
		for (fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, error), end;
		     !error && it != end; it.increment(error))
			if (it->is_regular_file(error) && !it->is_symlink(error)) total += static_cast<int64_t>(it->file_size(error));
		return total;
	}
	// A folder's .aeg: the manifest and covers go, snapshots and pending steps never do.
	void Metadata(Path const& directory, std::string const& prefix) {
		auto relative = prefix + ".aeg/";
		auto pending = directory / "pending";
		if (fs::is_directory(fs::symlink_status(pending)) && !fs::is_empty(pending))
			throw Error("A file operation in " + (prefix.empty() ? folder.name : prefix) + " is unfinished. Open its files page to finish it, then back up.");
		plan.directories.push_back(prefix + ".aeg");
		for (auto const& item : fs::directory_iterator(directory)) {
			auto name = item.path().filename().string();
			Path path(item.path());
			if (Linked(path)) { Exclude(relative + name, "link", 0); continue; }
			if (name == "project.json" || name == "series.json") {
				if (!item.is_regular_file()) throw Error("Invalid manifest: " + path.string());
				auto size = static_cast<int64_t>(item.file_size());
				plan.files.push_back({relative + name, size});
				plan.bytes += size;
				auto json = Parse(ReadBytes(path));
				manifests.emplace_back(relative + name, static_cast<json::Integer const&>(static_cast<json::Object const&>(json).at("revision")));
			}
			else if (name == "covers" && item.is_directory()) {
				plan.directories.push_back(relative + "covers");
				for (auto const& cover : fs::directory_iterator(path)) {
					auto cover_name = cover.path().filename().string();
					if (Linked(Path(cover.path())) || !cover.is_regular_file()) { Exclude(relative + "covers/" + cover_name, "link", 0); continue; }
					auto size = static_cast<int64_t>(cover.file_size());
					plan.files.push_back({relative + "covers/" + cover_name, size});
					plan.bytes += size;
				}
			}
			else if (name == "backups") Exclude(relative + name, "snapshots", TreeSize(path));
			else if (name == "pending" || name.ends_with(".lock")) continue;
			else Exclude(relative + name, "internal", item.is_directory() ? TreeSize(path) : static_cast<int64_t>(item.file_size()));
		}
	}
	void Directory(Path const& directory, std::string const& prefix) {
		CheckStop(stop);
		std::vector<fs::directory_entry> items(fs::directory_iterator(directory), fs::directory_iterator{});
		std::sort(items.begin(), items.end(), [](auto const& a, auto const& b) { return a.path().filename() < b.path().filename(); });
		for (auto const& item : items) {
			Path path(item.path());
			auto name = path.filename().string();
			auto relative = prefix + name;
			if (IsInternal(name)) {
				if (!fs::is_directory(fs::symlink_status(path)) || Linked(path)) throw Error("Invalid metadata folder: " + path.string());
				Metadata(path, prefix);
				continue;
			}
			if (Linked(path)) { Exclude(relative, "link", 0); continue; }
			if (item.is_directory()) {
				if (Unfinished(path.filename())) { Exclude(relative, "unfinished", TreeSize(path)); continue; }
				if (PathOccupied(path / ".aeg") && !episodes.count(relative)) { Exclude(relative, "other_project", TreeSize(path)); continue; }
				plan.directories.push_back(relative);
				Directory(path, relative + "/");
				continue;
			}
			if (!item.is_regular_file()) { Exclude(relative, "link", 0); continue; }
			auto size = static_cast<int64_t>(item.file_size());
			if (Unfinished(path.filename())) Exclude(relative, "unfinished", size);
			else if (options.light && !IsText(path)) Exclude(relative, "light", size);
			else if (!options.light && !options.include_video && IsVideo(path)) Exclude(relative, "video", size);
			else { plan.files.push_back({relative, size}); plan.bytes += size; }
		}
	}
};

struct PlanWithRevisions {
	BackupPlan plan;
	std::vector<std::pair<std::string, int64_t>> manifests;
};
PlanWithRevisions Plan(Manifest const& expected, BackupOptions const& options, std::stop_token stop) {
	auto folder = Open(expected.root);
	Walk walk{folder, options, {}, {}, {}, stop};
	walk.plan.folder = folder;
	walk.plan.options = options;
	for (auto const& episode : folder.episodes) walk.episodes.insert(episode.relative.generic_string());
	walk.Directory(folder.root, "");
	return {std::move(walk.plan), std::move(walk.manifests)};
}

// What the backup holds, to see whether anything changed while it was written.
std::vector<std::string> State(BackupPlan const& plan, Path const& root) {
	std::vector<std::string> state;
	for (auto const& file : plan.files) {
		auto stamp = EntryIdentity(root / Path(file.path));
		std::error_code error;
		auto time = fs::last_write_time(root / Path(file.path), error).time_since_epoch().count();
		state.push_back(file.path + '\0' + std::to_string(file.size) + '\0' + std::to_string(static_cast<long long>(time)) + '\0' + stamp);
	}
	for (auto const& directory : plan.directories) state.push_back(directory + '/');
	return state;
}

// ---- Zip, stored entries, ZIP64 throughout ------------------------------------------------------------------------

std::array<uint32_t, 256> const& CrcTable() {
	static auto table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t c = i;
			for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			t[i] = c;
		}
		return t;
	}();
	return table;
}
uint32_t Crc(uint32_t crc, char const* data, size_t size) {
	auto const& table = CrcTable();
	crc = ~crc;
	for (size_t i = 0; i < size; ++i) crc = table[(crc ^ static_cast<unsigned char>(data[i])) & 0xFF] ^ (crc >> 8);
	return ~crc;
}
void Put16(std::string& out, uint32_t v) { out += static_cast<char>(v & 0xFF); out += static_cast<char>((v >> 8) & 0xFF); }
void Put32(std::string& out, uint32_t v) { Put16(out, v & 0xFFFF); Put16(out, v >> 16); }
void Put64(std::string& out, uint64_t v) { Put32(out, static_cast<uint32_t>(v)); Put32(out, static_cast<uint32_t>(v >> 32)); }
uint64_t Get(std::string_view data, size_t at, int bytes) {
	if (at + bytes > data.size()) throw Error("The backup is damaged: a record is cut short.");
	uint64_t v = 0;
	for (int i = bytes - 1; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(data[at + i]);
	return v;
}

// DOS date and time of a Unix time, in UTC.
std::pair<uint16_t, uint16_t> DosTime(int64_t unix_time) {
	int64_t days = unix_time / 86400, seconds = unix_time % 86400;
	// Civil from days (Howard Hinnant).
	days += 719468;
	int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	int64_t doe = days - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
	if (m <= 2) ++y;
	y = std::clamp<int64_t>(y, 1980, 2107);
	auto date = static_cast<uint16_t>(((y - 1980) << 9) | (m << 5) | d);
	auto time = static_cast<uint16_t>(((seconds / 3600) << 11) | (((seconds / 60) % 60) << 5) | ((seconds % 60) / 2));
	return {time, date};
}

struct Entry {
	std::string name;
	uint64_t size = 0, offset = 0, data = 0;
	uint32_t crc = 0;
	bool directory = false;
};

class ZipWriter {
	std::ofstream out;
	Path path;
	std::vector<Entry> entries;
	uint64_t position = 0;
	uint16_t time, date;
	void Write(std::string const& bytes) {
		out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
		if (!out) throw Error("Could not write " + path.string());
		position += bytes.size();
	}
	std::string Local(Entry const& entry) {
		std::string header;
		Put32(header, 0x04034b50); Put16(header, 45); Put16(header, 0x0800); Put16(header, 0);
		Put16(header, time); Put16(header, date); Put32(header, entry.crc);
		Put32(header, 0xFFFFFFFF); Put32(header, 0xFFFFFFFF);
		Put16(header, static_cast<uint32_t>(entry.name.size())); Put16(header, 20);
		header += entry.name;
		Put16(header, 1); Put16(header, 16); Put64(header, entry.size); Put64(header, entry.size);
		return header;
	}
public:
	ZipWriter(Path const& file, int64_t now) : out(Native(file), std::ios::binary | std::ios::trunc), path(file) {
		if (!out) throw Error("Could not create " + file.string());
		std::tie(time, date) = DosTime(now);
	}
	void AddDirectory(std::string const& name) {
		Entry entry{name + "/", 0, position, 0, 0, true};
		Write(Local(entry));
		entries.push_back(entry);
	}
	// Streams the file in and returns its SHA-256; the header is completed once the size and CRC are known.
	std::string AddFile(std::string const& name, Path const& source, int64_t expected, std::stop_token const& stop,
	                    std::function<void(int64_t)> const& advanced) {
		Entry entry{name, 0, position, 0, 0, false};
		Write(Local(entry));
		entry.data = position;
		std::ifstream in(Native(source), std::ios::binary);
		if (!in) throw Error("Cannot read " + source.string());
		agi::Sha256 hash;
		std::vector<char> buffer(1 << 20);
		while (in) {
			CheckStop(stop);
			in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
			auto got = static_cast<size_t>(in.gcount());
			if (!got) break;
			hash.Update(buffer.data(), got);
			entry.crc = Crc(entry.crc, buffer.data(), got);
			out.write(buffer.data(), static_cast<std::streamsize>(got));
			if (!out) throw Error("Could not write " + path.string() + ". Is the disk full?");
			entry.size += got;
			position += got;
			if (advanced) advanced(static_cast<int64_t>(got));
		}
		if (in.bad()) throw Error("Cannot read " + source.string());
		if (static_cast<int64_t>(entry.size) != expected) throw agi::InvalidInputException(name + " changed while it was backed up.");
		out.seekp(static_cast<std::streamoff>(entry.offset));
		Write(Local(entry));
		position -= Local(entry).size();
		out.seekp(static_cast<std::streamoff>(position));
		entries.push_back(entry);
		return hash.HexDigest();
	}
	void AddBytes(std::string const& name, std::string const& bytes) {
		Entry entry{name, bytes.size(), position, 0, Crc(0, bytes.data(), bytes.size()), false};
		Write(Local(entry));
		Write(bytes);
		entries.push_back(entry);
	}
	void Finish() {
		uint64_t directory = position;
		std::string central;
		for (auto const& entry : entries) {
			Put32(central, 0x02014b50); Put16(central, 45); Put16(central, 45); Put16(central, 0x0800); Put16(central, 0);
			Put16(central, time); Put16(central, date); Put32(central, entry.crc);
			Put32(central, 0xFFFFFFFF); Put32(central, 0xFFFFFFFF);
			Put16(central, static_cast<uint32_t>(entry.name.size())); Put16(central, 28); Put16(central, 0);
			Put16(central, 0); Put16(central, 0); Put32(central, entry.directory ? 0x10 : 0); Put32(central, 0xFFFFFFFF);
			central += entry.name;
			Put16(central, 1); Put16(central, 24); Put64(central, entry.size); Put64(central, entry.size); Put64(central, entry.offset);
		}
		Write(central);
		uint64_t record = position;
		std::string end;
		Put32(end, 0x06064b50); Put64(end, 44); Put16(end, 45); Put16(end, 45); Put32(end, 0); Put32(end, 0);
		Put64(end, entries.size()); Put64(end, entries.size()); Put64(end, central.size()); Put64(end, directory);
		Put32(end, 0x07064b50); Put32(end, 0); Put64(end, record); Put32(end, 1);
		Put32(end, 0x06054b50); Put16(end, 0); Put16(end, 0); Put16(end, 0xFFFF); Put16(end, 0xFFFF);
		Put32(end, 0xFFFFFFFF); Put32(end, 0xFFFFFFFF); Put16(end, 0);
		Write(end);
		out.close();
		if (!out) throw Error("Could not finish " + path.string());
	}
};

// Only what a backup holds: relative paths without '.', '..', drive letters, backslashes or control characters, and
// .aeg folders holding nothing but a manifest and covers.
void CheckEntryName(std::string const& name, bool directory) {
	if (name.empty() || name.size() > max_name || name.front() == '/') throw Error("The backup holds an invalid path.");
	std::vector<std::string> parts;
	size_t start = 0;
	while (start <= name.size()) {
		auto slash = name.find('/', start);
		if (slash == std::string::npos) slash = name.size();
		parts.push_back(name.substr(start, slash - start));
		start = slash + 1;
	}
	for (auto const& part : parts) {
		if (part.empty() || part == "." || part == ".." || part.size() > 255) throw Error("The backup holds an invalid path: " + name);
		for (unsigned char c : part)
			if (c < 32 || c == 127 || c == '\\' || c == ':') throw Error("The backup holds an invalid path: " + name);
	}
	for (size_t i = 0; i < parts.size(); ++i) {
		if (!IsInternal(parts[i])) continue;
		auto after = parts.size() - i - 1;
		bool fine = directory ? after == 0 || (after == 1 && parts[i + 1] == "covers")
		                      : (after == 1 && (parts[i + 1] == "project.json" || parts[i + 1] == "series.json"))
		                        || (after == 2 && parts[i + 1] == "covers");
		if (!fine) throw Error("The backup holds an unexpected metadata file: " + name);
	}
}

struct Package {
	std::vector<Entry> entries;
	json::UnknownElement document;
	uint64_t size = 0;
	json::Object const& list() const { return static_cast<json::Object const&>(document); }
};
Package ReadPackage(Path const& file) {
	std::ifstream in(Native(file), std::ios::binary);
	if (!in) throw Error("Cannot read " + file.string());
	in.seekg(0, std::ios::end);
	auto size = static_cast<uint64_t>(in.tellg());
	if (size < 98) throw Error("This is not a workbench backup.");
	auto read = [&](uint64_t at, size_t bytes) {
		if (at > size || bytes > size - at) throw Error("The backup is damaged: a record points past its end.");
		std::string data(bytes, '\0');
		in.seekg(static_cast<std::streamoff>(at));
		in.read(data.data(), static_cast<std::streamsize>(bytes));
		if (!in) throw Error("Cannot read " + file.string());
		return data;
	};
	auto tail = read(size - 98, 98);
	if (Get(tail, 76, 4) != 0x06054b50 || Get(tail, 56, 4) != 0x07064b50 || Get(tail, 0, 4) != 0x06064b50)
		throw Error("This is not a workbench backup, or it is damaged.");
	auto count = Get(tail, 32, 8), central_size = Get(tail, 40, 8), central_at = Get(tail, 48, 8);
	if (Get(tail, 64, 8) != size - 98 || count == 0 || count > max_entries || central_at + central_size != size - 98)
		throw Error("The backup is damaged: its directory does not fit.");
	auto central = read(central_at, static_cast<size_t>(central_size));
	Package package;
	package.size = size;
	size_t at = 0;
	uint64_t next = 0;
	std::set<std::string> names;
	for (uint64_t i = 0; i < count; ++i) {
		if (Get(central, at, 4) != 0x02014b50 || Get(central, at + 10, 2) != 0) throw Error("The backup is damaged or uses compression.");
		auto name_size = Get(central, at + 28, 2), extra_size = Get(central, at + 30, 2), comment = Get(central, at + 32, 2);
		Entry entry;
		entry.crc = static_cast<uint32_t>(Get(central, at + 16, 4));
		entry.name = central.substr(at + 46, static_cast<size_t>(name_size));
		if (entry.name.size() != name_size || extra_size != 28 || comment != 0 || Get(central, at + 46 + name_size, 2) != 1)
			throw Error("The backup is damaged: an entry is not one this program writes.");
		entry.size = Get(central, at + 46 + name_size + 4, 8);
		entry.offset = Get(central, at + 46 + name_size + 20, 8);
		at += 46 + name_size + extra_size;
		entry.directory = entry.name.ends_with('/');
		if (entry.directory) entry.name.pop_back();
		if (entry.offset != next) throw Error("The backup is damaged: its entries overlap.");
		auto local = read(entry.offset, 30 + static_cast<size_t>(name_size));
		if (Get(local, 0, 4) != 0x04034b50 || Get(local, 26, 2) != name_size || Get(local, 28, 2) != 20
		    || local.substr(30) != (entry.directory ? entry.name + "/" : entry.name))
			throw Error("The backup is damaged: an entry header does not match.");
		entry.data = entry.offset + 30 + name_size + 20;
		if (entry.data > central_at || entry.size > central_at - entry.data) throw Error("The backup is damaged: an entry is cut short.");
		next = entry.data + entry.size;
		if (entry.directory && entry.size) throw Error("The backup is damaged: a folder entry has contents.");
		if (!names.insert(Lower(entry.name)).second) throw Error("The backup holds a path twice: " + entry.name);
		package.entries.push_back(std::move(entry));
	}
	if (next != central_at) throw Error("The backup is damaged: there are bytes between its entries.");
	auto const& last = package.entries.back();
	if (last.directory || (last.name != list_name && last.name != legacy_list_name) || last.size > 64 * 1024 * 1024)
		throw Error("This is not a workbench backup: it has no list.");
	auto bytes = read(last.data, static_cast<size_t>(last.size));
	if (Crc(0, bytes.data(), bytes.size()) != last.crc) throw Error("The backup list is damaged.");
	package.document = Parse(bytes);
	auto version = Integer(package.list(), "format");
	if (version != legacy_format && version != format) throw Error("This backup was made by a newer version. Update Aegisub to restore it.");
	if (last.name != (version == legacy_format ? legacy_list_name : list_name))
		throw Error("The backup list is damaged.");
	package.entries.pop_back();
	for (auto const& entry : package.entries) CheckEntryName(entry.name, entry.directory);
	return package;
}

// Each file's recorded size and digest, by path.
std::map<std::string, std::pair<int64_t, std::string>> Listed(json::Object const& list) {
	std::map<std::string, std::pair<int64_t, std::string>> files;
	for (json::Object const& file : static_cast<json::Array const&>(list.at("files")))
		if (!files.emplace(Text(file, "path"), std::make_pair(Integer(file, "size"), Text(file, "sha256"))).second)
			throw Error("The backup list names a file twice.");
	return files;
}

// Reads an entry's data in pieces, giving each piece to `take`, and checks its CRC.
void ReadEntry(std::ifstream& in, Entry const& entry, std::stop_token const& stop, std::function<void(char const*, size_t)> const& take) {
	in.seekg(static_cast<std::streamoff>(entry.data));
	std::vector<char> buffer(1 << 20);
	uint64_t left = entry.size;
	uint32_t crc = 0;
	while (left) {
		CheckStop(stop);
		auto want = static_cast<size_t>(std::min<uint64_t>(left, buffer.size()));
		in.read(buffer.data(), static_cast<std::streamsize>(want));
		if (static_cast<size_t>(in.gcount()) != want) throw Error("The backup is cut short at " + entry.name);
		crc = Crc(crc, buffer.data(), want);
		take(buffer.data(), want);
		left -= want;
	}
	if (crc != entry.crc) throw Error("The backup is damaged at " + entry.name);
}

void CheckContents(Path const& file, Package const& package, std::stop_token const& stop) {
	auto files = Listed(package.list());
	std::ifstream in(Native(file), std::ios::binary);
	size_t seen = 0;
	for (auto const& entry : package.entries) {
		if (entry.directory) continue;
		auto it = files.find(entry.name);
		if (it == files.end() || static_cast<int64_t>(entry.size) != it->second.first) throw Error("The backup list does not match " + entry.name);
		agi::Sha256 hash;
		ReadEntry(in, entry, stop, [&](char const* data, size_t size) { hash.Update(data, size); });
		if (hash.HexDigest() != it->second.second) throw Error("The backup does not match its list at " + entry.name);
		++seen;
	}
	if (seen != files.size()) throw Error("The backup list names files the backup does not hold.");
}

std::string PackageName(std::string name) {
	for (auto& c : name)
		if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
	while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
	if (name.empty()) name = "backup";
	if (name.size() > 120) name.resize(120);
	return name;
}
}
std::string detail::LocalStamp(int64_t now) {
	auto time = static_cast<std::time_t>(now);
	std::tm parts{};
#ifdef _WIN32
	localtime_s(&parts, &time);
#else
	localtime_r(&time, &parts);
#endif
	char text[32];
	std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &parts);
	return text;
}
std::string detail::LocalDay(int64_t time) { return LocalStamp(time).substr(0, 8); }
int64_t detail::ModifiedAt(Path const& path) {
	std::error_code error;
	auto modified = fs::last_write_time(path, error);
	if (error) return -1;
	auto age = std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - modified).count();
	return Now() - age;
}
namespace {

BackupResult WriteOnce(Manifest const& expected, BackupOptions const& options, Path const& destination,
                       std::stop_token const& stop, CopyProgress const& progress) {
	auto [plan, manifests] = Plan(expected, options, stop);
	auto const& folder = plan.folder;
	auto before = State(plan, folder.root);
	auto now = Now();
	auto id = NewId();
	auto temp = destination / (".aegisub-backup-" + id + ".tmp");
	auto discard = [&] { std::error_code ignored; fs::remove(temp, ignored); };
	json::Object list;
	try {
		ZipWriter zip(temp, now);
		for (auto const& directory : plan.directories) zip.AddDirectory(directory);
		int64_t done = 0;
		json::Array files;
		for (auto const& file : plan.files) {
			if (progress) progress(done, plan.bytes);
			auto digest = zip.AddFile(file.path, folder.root / Path(file.path), file.size, stop, [&](int64_t n) { done += n; });
			json::Object row;
			row["path"] = file.path;
			row["size"] = file.size;
			row["sha256"] = digest;
			files.emplace_back(std::move(row));
		}
		if (progress) progress(done, plan.bytes);
		// Nothing may have changed meanwhile: not the files, not the folders, not the manifests' revisions.
		auto [again, revisions] = Plan(folder, options, stop);
		if (State(again, folder.root) != before || revisions != manifests)
			throw agi::InvalidInputException("The folder changed while it was backed up.");
		list["format"] = format;
		list["kind"] = std::string(folder.kind == Kind::Series ? "series" : "project");
		list["id"] = folder.id;
		list["name"] = folder.name;
		list["revision"] = folder.revision;
		list["folder_name"] = folder.root.filename().string();
		list["created_at"] = now;
		list["mode"] = std::string(options.light ? "light" : "full");
		list["video"] = !options.light && options.include_video;
		list["files"] = std::move(files);
		json::Array directories;
		for (auto const& directory : plan.directories) directories.emplace_back(directory);
		list["directories"] = std::move(directories);
		json::Array excluded;
		for (auto const& item : plan.excluded) {
			json::Object row;
			row["path"] = item.path;
			row["reason"] = item.reason;
			row["size"] = item.size;
			excluded.emplace_back(std::move(row));
		}
		list["excluded"] = std::move(excluded);
		json::Array episodes;
		for (auto const& episode : folder.episodes) {
			json::Object row;
			row["id"] = episode.project_id;
			row["path"] = episode.relative.generic_string();
			episodes.emplace_back(std::move(row));
		}
		list["episodes"] = std::move(episodes);
		json::Array revision_list;
		for (auto const& [path, revision] : manifests) {
			json::Object row;
			row["path"] = path;
			row["revision"] = revision;
			revision_list.emplace_back(std::move(row));
		}
		list["manifests"] = std::move(revision_list);
		std::ostringstream text;
		agi::JsonWriter::Write(list, text);
		zip.AddBytes(list_name, text.str());
		zip.Finish();
		// Read back: every entry against the list, as a restore would.
		CheckContents(temp, ReadPackage(temp), stop);
	}
	catch (...) { discard(); throw; }
	auto base = PackageName(folder.root.filename().string()) + "-" + LocalStamp(now);
	for (int n = 1; n < 1000; ++n) {
		auto target = destination / (Numbered(base, true, n) + ".zip");
		bool placed = false;
		try {
			CheckStop(stop);
			placed = MoveNoReplace(temp, target);
		}
		catch (...) { discard(); throw; }
		if (placed) return {target, static_cast<int64_t>(plan.files.size()), plan.bytes};
	}
	discard();
	throw Error("Could not find a free name for the backup in " + destination.string());
}

// Gives a restored copy new IDs, and records the restore in each manifest's history.
void Rewrite(Path const& file, char const* id_key, std::string const& id, std::string const& previous, std::string const& package,
             std::map<std::string, std::string> const& episode_ids) {
	auto json = Parse(ReadBytes(file));
	auto& fields = static_cast<json::Object&>(json);
	fields[id_key] = id;
	if (!episode_ids.empty())
		for (json::Object& row : static_cast<json::Array&>(fields.at("episodes"))) {
			auto it = episode_ids.find(static_cast<json::String const&>(row.at("project_id")));
			if (it == episode_ids.end()) throw Error("The backup's series lists an unknown episode.");
			row["project_id"] = it->second;
		}
	auto now = Now();
	json::Object history;
	history["operation"] = "restore_backup";
	history["event_id"] = NewId();
	history["at"] = now;
	history["package"] = package;
	if (previous != id) history["previous_id"] = previous;
	static_cast<json::Array&>(fields.at("history")).emplace_back(std::move(history));
	fields["revision"] = static_cast<int64_t>(static_cast<json::Integer const&>(fields.at("revision"))) + 1;
	fields["updated_at"] = now;
	agi::io::Save out(file, true);
	agi::JsonWriter::Write(fields, out.Get());
	out.Commit();
}
}

BackupPlan PlanBackup(Manifest const& folder, BackupOptions const& options, std::stop_token stop) {
	return Plan(folder, options, stop).plan;
}

BackupResult WriteBackup(Manifest const& folder, BackupOptions const& options, Path const& destination,
                         std::stop_token stop, CopyProgress const& progress) {
	if (!fs::is_directory(destination) || Linked(destination)) throw Error("Choose an existing folder for the backup.");
	Path target(fs::canonical(destination)), root(fs::canonical(folder.root));
	if (target == root || ContainsPath(root, target)) throw Error("Choose a folder outside the project for the backup.");
	try { return WriteOnce(folder, options, target, stop, progress); }
	catch (agi::InvalidInputException const&) {}
	try { return WriteOnce(folder, options, target, stop, progress); }
	catch (agi::InvalidInputException const&) {
		throw Error("Files in " + folder.name + " kept changing while it was backed up, so no backup was kept. "
		            "Close what writes to it and try again.");
	}
}

BackupInfo InspectBackup(Path const& package_file) {
	auto package = ReadPackage(package_file);
	auto const& list = package.list();
	BackupInfo info;
	auto kind = Text(list, "kind");
	if (kind != "project" && kind != "series") throw Error("The backup holds an unknown kind of folder.");
	info.kind = kind == "series" ? Kind::Series : Kind::Project;
	info.id = Text(list, "id");
	info.name = Text(list, "name");
	info.folder_name = Text(list, "folder_name");
	info.revision = Integer(list, "revision");
	info.created_at = Integer(list, "created_at");
	info.light = Text(list, "mode") == "light";
	info.video = static_cast<json::Boolean const&>(list.at("video"));
	if (!ValidId(info.id) || !ValidDisplayName(info.name)) throw Error("The backup list is damaged.");
	CheckEntryName(info.folder_name, true);
	auto files = Listed(list);
	for (auto const& [path, item] : files) {
		CheckEntryName(path, false);
		if (item.first < 0 || item.second.size() != 64) throw Error("The backup list is damaged.");
		++info.files;
		info.bytes += item.first;
	}
	std::set<std::string> held;
	for (auto const& entry : package.entries) {
		held.insert(entry.name);
		if (!entry.directory && !files.count(entry.name)) throw Error("The backup holds a file its list does not name: " + entry.name);
	}
	for (auto const& [path, item] : files)
		if (!held.count(path)) throw Error("The backup list names a file the backup does not hold: " + path);
	auto manifest = std::string(".aeg/") + kind + ".json";
	if (!files.count(manifest)) throw Error("The backup holds no " + manifest);
	for (json::Object const& row : static_cast<json::Array const&>(list.at("episodes"))) {
		auto id = Text(row, "id");
		if (!ValidId(id)) throw Error("The backup list is damaged.");
		info.episode_ids.push_back(id);
	}
	for (json::Object const& row : static_cast<json::Array const&>(list.at("excluded")))
		info.excluded.push_back({Text(row, "path"), Text(row, "reason"), Integer(row, "size")});
	return info;
}

Manifest RestoreBackup(Path const& package_file, Path const& parent, std::string const& folder_name, RestoreIdentity identity,
                       std::stop_token stop, CopyProgress const& progress) {
	auto info = InspectBackup(package_file);
	auto package = ReadPackage(package_file);
	CheckPortableName(folder_name);
	if (!fs::is_directory(parent) || Linked(parent)) throw Error("Choose an existing folder to restore into.");
	auto target = parent / folder_name;
	if (PathOccupied(target)) throw Error(folder_name + " already exists there. Choose another name or folder.");
	std::error_code error;
	auto space = fs::space(parent, error);
	if (!error && space.available < static_cast<uintmax_t>(info.bytes) + (64u << 20))
		throw Error("There is not enough free space in " + parent.string() + " to restore this backup.");
	auto files = Listed(package.list());
	auto temp = parent / (".aegisub-restore-" + NewId() + ".tmp");
	auto discard = [&] { std::error_code ignored; fs::remove_all(temp, ignored); };
	if (!fs::create_directory(temp)) throw Error("Could not prepare the restore in " + parent.string());
	try {
		std::ifstream in(Native(package_file), std::ios::binary);
		int64_t done = 0;
		for (auto const& entry : package.entries) {
			CheckStop(stop);
			auto path = temp / Path(entry.name);
			if (!ContainsPath(temp, path)) throw Error("The backup holds an invalid path: " + entry.name);
			if (entry.directory) { fs::create_directories(path); continue; }
			fs::create_directories(path.parent_path());
			if (PathOccupied(path)) throw Error("The backup holds a path twice: " + entry.name);
			if (progress) progress(done, info.bytes);
			std::ofstream out(Native(path), std::ios::binary);
			if (!out) throw Error("Could not write " + path.string());
			agi::Sha256 hash;
			ReadEntry(in, entry, stop, [&](char const* data, size_t size) {
				hash.Update(data, size);
				out.write(data, static_cast<std::streamsize>(size));
				done += static_cast<int64_t>(size);
			});
			out.close();
			if (!out) throw Error("Could not write " + path.string() + ". Is the disk full?");
			if (hash.HexDigest() != files.at(entry.name).second) throw Error("The backup does not match its list at " + entry.name);
		}
		if (progress) progress(done, info.bytes);
		CheckStop(stop);
		auto restored = Open(temp);
		if (restored.kind != info.kind || restored.id != info.id) throw Error("The backup's manifest does not match its list.");
		fs::create_directories(temp / ".aeg/backups/config");
		auto name = package_file.filename().string();
		if (info.kind == Kind::Series) {
			std::map<std::string, std::string> ids;
			for (auto const& episode : restored.episodes) {
				auto root = temp / episode.relative;
				if (!fs::exists(root / ".aeg/project.json")) continue; // left out of the backup: it stays missing
				auto child = Open(root);
				if (child.id != episode.project_id) throw Error("An episode in the backup does not match its series.");
				fs::create_directories(root / ".aeg/backups/config");
				auto id = identity == RestoreIdentity::NewCopy ? NewId() : child.id;
				ids[child.id] = id;
				Rewrite(root / ".aeg/project.json", "project_id", id, child.id, name, {});
			}
			for (auto const& episode : restored.episodes)
				if (!ids.count(episode.project_id))
					ids[episode.project_id] = identity == RestoreIdentity::NewCopy ? NewId() : episode.project_id;
			Rewrite(temp / ".aeg/series.json", "series_id", identity == RestoreIdentity::NewCopy ? NewId() : info.id, info.id, name, ids);
		}
		else Rewrite(temp / ".aeg/project.json", "project_id", identity == RestoreIdentity::NewCopy ? NewId() : info.id, info.id, name, {});
		CheckStop(stop);
		if (!MoveNoReplace(temp, target)) throw Error(folder_name + " appeared there during the restore. Nothing was restored.");
	}
	catch (...) { discard(); throw; }
	return Open(target);
}

// ---- Configuration snapshots -------------------------------------------------------------------------------------

void detail::PruneConfigSnapshots(Path const& directory, int64_t now) {
	struct Snapshot { int64_t revision; Path path; int64_t time; };
	std::vector<Snapshot> snapshots;
	std::error_code error;
	for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
		auto name = it->path().filename().string();
		auto dash = name.rfind("-r");
		if (dash == std::string::npos || !name.ends_with(".json") || Linked(Path(it->path()))) continue;
		auto digits = name.substr(dash + 2, name.size() - dash - 7);
		if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos || digits.size() > 18) continue;
		auto seconds = ModifiedAt(Path(it->path()));
		if (seconds < 0) return;
		snapshots.push_back({std::stoll(digits), Path(it->path()), seconds});
	}
	std::sort(snapshots.begin(), snapshots.end(), [](auto const& a, auto const& b) { return a.revision > b.revision; });
	std::set<std::string> days;
	for (size_t i = 0; i < snapshots.size(); ++i) {
		auto const& snapshot = snapshots[i];
		if (i < 20) { days.insert(LocalDay(snapshot.time)); continue; }
		// The newest of each day, for 30 days.
		if (now - snapshot.time <= 30 * 86400 && days.insert(LocalDay(snapshot.time)).second) continue;
		fs::remove(snapshot.path, error);
	}
}

std::string detail::RedactSensitiveQuery(std::string const& url) {
	auto query = url.find('?');
	if (query == std::string::npos) return url;
	auto fragment = url.find('#', query);
	auto end = fragment == std::string::npos ? url.size() : fragment;
	static const std::set<std::string> sensitive{"token", "access_token", "auth", "authorization", "key", "api_key", "apikey",
	                                             "sig", "signature", "session", "sessionid", "sessdata", "password", "secret",
	                                             "code", "ticket", "expires", "policy", "x-amz-signature", "x-amz-credential"};
	std::string result = url.substr(0, query + 1);
	size_t at = query + 1;
	bool first = true;
	while (at < end) {
		auto amp = url.find('&', at);
		if (amp == std::string::npos || amp > end) amp = end;
		auto pair = url.substr(at, amp - at);
		auto eq = pair.find('=');
		auto name = Lower(pair.substr(0, eq));
		if (!first) result += '&';
		first = false;
		result += sensitive.count(name) && eq != std::string::npos ? pair.substr(0, eq + 1) : pair;
		at = amp + 1;
	}
	if (fragment != std::string::npos) result += url.substr(fragment);
	return result;
}
}
