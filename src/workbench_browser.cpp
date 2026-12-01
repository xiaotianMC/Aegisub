// SPDX-License-Identifier: ISC
#include "workbench_browser.h"
#include "workbench_internal.h"
#include "workbench_process.h"

#include <libaegisub/fs.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <cstring>
#include <cctype>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace workbench {
using namespace detail;
using Error = std::runtime_error;

namespace {
// An environment variable holding a folder, read as Unicode on Windows.
Path EnvironmentFolder(char const* name) {
#ifdef _WIN32
	std::wstring wide(name, name + strlen(name));
	if (auto value = _wgetenv(wide.c_str()); value && *value) return Path(fs::path(value));
#else
	if (auto value = std::getenv(name); value && *value) return Path(value);
#endif
	return {};
}

#ifndef _WIN32
// A folder only this user can enter, made so if it is ours; false when it cannot be.
bool MakePrivate(Path const& folder) {
	std::error_code ec;
	fs::create_directories(folder, ec);
	struct stat info{};
	if (::lstat(folder.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != ::geteuid()) return false;
	if ((info.st_mode & 077) != 0 && ::chmod(folder.c_str(), 0700) != 0) return false;
	return ::lstat(folder.c_str(), &info) == 0 && (info.st_mode & 077) == 0;
}
#endif
}

Path PrivateArea(Path const& database) {
#ifdef _WIN32
	(void)database;
	// Local AppData belongs to the user alone, also for a portable library on a shared or removable drive. LOCALAPPDATA,
	// when it names an existing absolute folder, is the user's word on where that is, as it is for other programs.
	fs::path local;
	if (auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0); size > 1) {
		std::wstring named(size, L'\0');
		named.resize(GetEnvironmentVariableW(L"LOCALAPPDATA", named.data(), size));
		std::error_code ec;
		if (fs::path(named).is_absolute() && fs::is_directory(named, ec)) local = named;
	}
	if (local.empty()) {
		PWSTR known = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)))
			throw Error("Cannot locate Local AppData for private temporary files");
		std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(known, &CoTaskMemFree);
		local = known;
	}
	auto area = Path(local) / "AegisubWorkbench" / "private-tmp";
	std::error_code ec;
	fs::create_directories(area, ec);
	if (!fs::is_directory(area) || Linked(area)) throw Error("Cannot create the private temporary folder " + area.string());
	return area;
#else
	auto area = database.parent_path() / "private-tmp";
	if (!Linked(area) && MakePrivate(area)) return area;
	// A library on a drive without permissions, such as a portable one on FAT, uses the user's runtime folder.
	if (auto runtime = EnvironmentFolder("XDG_RUNTIME_DIR"); !runtime.empty()) {
		auto fallback = runtime / "aegisub-workbench";
		if (!Linked(fallback) && MakePrivate(fallback)) return fallback;
	}
	throw Error("No folder only you can read is available for private temporary files. Move the workbench data to a "
	            "drive that keeps file permissions: " + area.string());
#endif
}

struct PrivateFolder::Lock { detail::WriteLock lock; explicit Lock(Path const& p) : lock(p) {} };

PrivateFolder::PrivateFolder(Path const& area) {
	auto id = NewId();
	lock = std::make_unique<Lock>(area / (id + ".lock"));
	folder = area / id;
	if (!fs::create_directory(folder)) throw Error("Cannot create a private temporary folder");
#ifndef _WIN32
	if (!MakePrivate(folder)) throw Error("Cannot protect the private temporary folder");
#endif
}

bool PrivateFolder::Remove() {
	if (folder.empty()) return true;
	std::error_code ec;
	fs::remove_all(folder, ec);
	if (fs::exists(folder, ec)) return false;
	auto lock_file = Path(folder.parent_path() / (folder.filename().string() + ".lock"));
	folder.clear();
	lock.reset();
	fs::remove(lock_file, ec);
	return true;
}

PrivateFolder::~PrivateFolder() { Remove(); }

SweepResult SweepPrivateArea(Path const& area) {
	SweepResult result;
	std::error_code ec;
	if (!fs::is_directory(area, ec)) return result;
	std::vector<Path> folders;
	for (auto const& entry : fs::directory_iterator(area, ec))
		if (entry.is_directory(ec) && !entry.is_symlink(ec)) folders.push_back(Path(entry.path()));
	for (auto const& folder : folders) {
		auto lock_file = Path(area / (folder.filename().string() + ".lock"));
		detail::WriteLock owner(lock_file, true);
		if (!owner.Acquired()) continue; // a running instance still uses it
		fs::remove_all(folder, ec);
		if (fs::exists(folder, ec)) ++result.left;
		else ++result.removed;
	}
	// Locks whose folder is gone, such as those of a use that ended between the two removals.
	for (auto const& entry : fs::directory_iterator(area, ec)) {
		auto path = Path(entry.path());
		if (path.extension() != ".lock" || fs::exists(area / path.stem(), ec)) continue;
		// Released before it goes: Windows does not delete a file this process holds open. No use starts on an old name.
		if (!detail::WriteLock(path, true).Acquired()) continue;
		fs::remove(path, ec);
	}
	return result;
}

std::vector<Browser> const& Browsers() {
	static std::vector<Browser> const all{Browser::Firefox, Browser::Chrome, Browser::Edge};
	return all;
}

std::string_view BrowserId(Browser browser) {
	switch (browser) {
	case Browser::Firefox: return "firefox";
	case Browser::Chrome: return "chrome";
	case Browser::Edge: return "edge";
	}
	return "firefox";
}

std::string_view BrowserName(Browser browser) {
	switch (browser) {
	case Browser::Firefox: return "Firefox";
	case Browser::Chrome: return "Google Chrome";
	case Browser::Edge: return "Microsoft Edge";
	}
	return "Firefox";
}

std::vector<BrowserProfile> FindBrowserProfiles(Browser browser) {
	std::vector<Path> roots;
	auto home = EnvironmentFolder(
#ifdef _WIN32
		"USERPROFILE"
#else
		"HOME"
#endif
	);
#ifdef _WIN32
	auto roaming = EnvironmentFolder("APPDATA"), local = EnvironmentFolder("LOCALAPPDATA");
	if (browser == Browser::Firefox && !roaming.empty()) roots.push_back(roaming / "Mozilla" / "Firefox" / "Profiles");
	if (browser == Browser::Chrome && !local.empty()) roots.push_back(local / "Google" / "Chrome" / "User Data");
	if (browser == Browser::Edge && !local.empty()) roots.push_back(local / "Microsoft" / "Edge" / "User Data");
#elif defined(__APPLE__)
	auto support = home / "Library" / "Application Support";
	if (browser == Browser::Firefox) roots.push_back(support / "Firefox" / "Profiles");
	if (browser == Browser::Chrome) roots.push_back(support / "Google" / "Chrome");
	if (browser == Browser::Edge) roots.push_back(support / "Microsoft Edge");
#else
	auto config = EnvironmentFolder("XDG_CONFIG_HOME");
	if (config.empty()) config = home / ".config";
	if (browser == Browser::Firefox) {
		roots = {home / ".mozilla" / "firefox", config / "mozilla" / "firefox",
		         home / "snap" / "firefox" / "common" / ".mozilla" / "firefox",
		         home / ".var" / "app" / "org.mozilla.firefox" / ".mozilla" / "firefox",
		         home / ".var" / "app" / "org.mozilla.firefox" / "config" / "mozilla" / "firefox"};
	}
	if (browser == Browser::Chrome) roots = {config / "google-chrome"};
	if (browser == Browser::Edge) roots = {config / "microsoft-edge"};
#endif
	std::vector<BrowserProfile> found;
	for (auto const& root : roots) {
		if (home.empty() && !root.is_absolute()) continue;
		std::error_code ec;
		if (!fs::is_directory(root, ec)) continue;
		std::vector<BrowserProfile> here;
		for (auto const& entry : fs::directory_iterator(root, ec)) {
			if (!entry.is_directory(ec)) continue;
			auto name = Path(entry.path().filename()).string();
			auto path = Path(entry.path());
			bool cookies = browser == Browser::Firefox
				? fs::is_regular_file(path / "cookies.sqlite", ec)
				: (name == "Default" || name.starts_with("Profile ")) &&
				  (fs::is_regular_file(path / "Network" / "Cookies", ec) || fs::is_regular_file(path / "Cookies", ec));
			if (cookies) here.push_back({browser, name, path});
		}
		std::sort(here.begin(), here.end(), [](auto const& a, auto const& b) { return a.name < b.name; });
		found.insert(found.end(), here.begin(), here.end());
	}
	return found;
}

std::vector<std::string> const& BrowserKeyrings() {
	static std::vector<std::string> const keyrings{"basictext", "gnomekeyring", "kwallet", "kwallet5", "kwallet6"};
	return keyrings;
}

namespace {
bool Trimmed(std::string_view text) {
	auto space = [](char c) { return c == ' ' || c == '\t'; };
	return !text.empty() && !space(text.front()) && !space(text.back());
}
bool Printable(std::string_view text) {
	return std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}
}

std::string BrowserSpec(BrowserSource const& source) {
	std::string spec(BrowserId(source.browser));
	if (!source.keyring.empty()) {
		auto const& known = BrowserKeyrings();
		if (source.browser == Browser::Firefox || std::find(known.begin(), known.end(), source.keyring) == known.end())
			throw Error("Unsupported keyring for this browser");
		std::string upper = source.keyring;
		for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		spec += "+" + upper;
	}
	auto profile = source.profile.string();
	if (profile.empty()) throw Error("Choose the browser profile to read.");
	if (!source.profile.is_absolute() || !Trimmed(profile) || !Printable(profile) || profile.find("::") != profile.npos)
		throw Error("The browser profile folder cannot be passed to yt-dlp safely: " + profile);
	spec += ":" + profile;
	if (!source.container.empty()) {
		auto const& c = source.container;
		auto lower = c;
		for (auto& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		if (source.browser != Browser::Firefox || !Trimmed(c) || !Printable(c) || c.find(':') != c.npos || lower == "none")
			throw Error("Unsupported container name");
		spec += "::" + c;
	}
	return spec;
}

std::string BrowserLabel(BrowserSource const& source) {
	std::string label(BrowserName(source.browser));
	label += " · " + source.profile.filename().string();
	if (!source.container.empty()) label += " · " + source.container;
	if (!source.keyring.empty()) label += " · " + source.keyring;
	return label;
}

BrowserProblem ClassifyBrowserOutput(std::vector<std::string> const& errors, size_t* read, size_t* undecrypted) {
	BrowserProblem problem = BrowserProblem::None;
	size_t extracted = 0, failed = 0;
	bool found_count = false, decryption = false;
	auto worse = [&](BrowserProblem p) { if (problem == BrowserProblem::None || problem == BrowserProblem::Failed) problem = p; };
	for (auto const& line : errors) {
		if (auto at = line.find("Extracted "); at != line.npos && line.find(" cookies from ", at) != line.npos) {
			found_count = true;
			extracted = std::strtoull(line.c_str() + at + 10, nullptr, 10);
			if (auto open = line.find(" (", at); open != line.npos && line.find("could not be decrypted", open) != line.npos)
				failed = std::strtoull(line.c_str() + open + 2, nullptr, 10);
			continue;
		}
		if (line.find("could not find") != line.npos && (line.find("cookies database") != line.npos ||
		    line.find("container") != line.npos) ) worse(BrowserProblem::NoProfile);
		else if (line.find("could not read containers.json") != line.npos || line.find("does not support profiles") != line.npos)
			worse(BrowserProblem::NoProfile);
		else if (line.find("Could not copy Chrome cookie database") != line.npos || line.find("database is locked") != line.npos ||
		         line.find("Permission denied") != line.npos || line.find("PermissionError") != line.npos)
			worse(BrowserProblem::InUse);
		else if (line.find("decrypt") != line.npos || line.find("keyring") != line.npos || line.find("secretstorage") != line.npos ||
		         line.find("kwallet") != line.npos || line.find("Local State") != line.npos || line.find("encrypted key") != line.npos)
			decryption = true;
		else if (line.starts_with("ERROR:") && line.find("You must provide at least one URL") == line.npos &&
		         line.find("failed to load cookies") == line.npos)
			worse(BrowserProblem::Failed);
	}
	if (read) *read = extracted;
	if (undecrypted) *undecrypted = failed;
	if (problem != BrowserProblem::None) return problem;
	if (found_count && failed > 0) return extracted > 0 ? BrowserProblem::Partial : BrowserProblem::Decryption;
	if (decryption) return found_count && extracted > 0 ? BrowserProblem::Partial : BrowserProblem::Decryption;
	return BrowserProblem::None;
}

BrowserRead ReadBrowserCookies(ToolStatus const& yt_dlp, BrowserSource const& source, SitePolicy const& site,
                               Path const& area, int64_t now, std::stop_token stop) {
	BrowserRead result;
	if (!yt_dlp.Usable()) {
		result.problem = BrowserProblem::MissingTool;
		result.detail = yt_dlp.problem;
		return result;
	}
	auto spec = BrowserSpec(source);
	PrivateFolder folder(area);
	auto exported = folder.Get() / "cookies.txt";
	ProcessOptions options;
	// No address: yt-dlp reads the profile, saves the cookie jar on exit and stops with "provide a URL". No
	// configuration or plugins of the user's are loaded, and any connection would go to a closed local port.
	options.argv = {yt_dlp.path.string(), "--ignore-config", "--no-plugin-dirs", "--no-cache-dir",
	                "--cookies-from-browser", spec, "--cookies", exported.string()};
	options.folder = folder.Get();
	auto tmp = folder.Get().string();
	options.environment = {{"TMPDIR", tmp}, {"TEMP", tmp}, {"TMP", tmp},
	                       {"http_proxy", "http://127.0.0.1:9"}, {"https_proxy", "http://127.0.0.1:9"},
	                       {"HTTP_PROXY", "http://127.0.0.1:9"}, {"HTTPS_PROXY", "http://127.0.0.1:9"},
	                       {"all_proxy", "http://127.0.0.1:9"}, {"no_proxy", ""}, {"NO_PROXY", ""}};
#ifndef _WIN32
	// Chromium keys on Linux come from the desktop's keyring over D-Bus.
	for (auto name : {"DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR", "XDG_CURRENT_DESKTOP", "DESKTOP_SESSION",
	                  "KDE_FULL_SESSION", "XDG_CONFIG_HOME", "XDG_DATA_HOME"})
		if (auto value = std::getenv(name)) options.environment.emplace_back(name, value);
#endif
	options.timeout = std::chrono::minutes(2);
	ProcessResult run;
	try { run = RunProcess(options, stop); }
	catch (...) {
		result.cleanup_failed = !folder.Remove();
		throw;
	}
	std::vector<std::string> lines = run.errors;
	lines.insert(lines.end(), run.output.begin(), run.output.end());
	result.problem = ClassifyBrowserOutput(lines, &result.read, &result.undecrypted);
	for (auto const& line : run.errors)
		if (line.starts_with("ERROR:") && line.find("You must provide at least one URL") == line.npos) {
			if (!result.detail.empty()) result.detail += "\n";
			result.detail += line;
		}
	std::string text;
	std::error_code ec;
	if (run.cancelled) result.problem = BrowserProblem::Cancelled;
	else if (run.timed_out) { result.problem = BrowserProblem::Failed; result.detail = "yt-dlp did not finish reading the browser in time."; }
	else if (result.problem == BrowserProblem::None) {
		if (!fs::is_regular_file(exported, ec) || Linked(exported)) {
			result.problem = BrowserProblem::Failed;
			if (result.detail.empty()) result.detail = "yt-dlp wrote no cookies (exit code " + std::to_string(run.exit_code) + ").";
		}
		else if (fs::file_size(exported, ec) > max_cookie_file) {
			result.problem = BrowserProblem::Failed;
			result.detail = "The browser has more cookies than can be read (over 4 MB).";
		}
		else {
			std::ifstream in(exported.c_str(), std::ios::binary);
			text.assign(std::istreambuf_iterator<char>(in), {});
		}
	}
	// Every cookie of every site goes with the folder, before anything is parsed or kept.
	result.cleanup_failed = !folder.Remove();
	if (result.problem != BrowserProblem::None) return result;
	try {
		auto all = ParseCookieFile(text);
		std::fill(text.begin(), text.end(), '\0');
		if (!result.read) result.read = all.size();
		result.cookies = FilterCookies(all, site, now, &result.scope);
		for (auto& c : all) std::fill(c.value.begin(), c.value.end(), '\0');
	}
	catch (CookieFormatError const& e) {
		std::fill(text.begin(), text.end(), '\0');
		result.problem = BrowserProblem::Failed;
		result.detail = e.what();
		return result;
	}
	result.problem = result.cookies.empty() ? BrowserProblem::NoSiteCookies : BrowserProblem::None;
	return result;
}
}
