// SPDX-License-Identifier: ISC
#include "workbench_download.h"
#include "workbench_internal.h"
#include "workbench_process.h"

#include <chrono>
#include <fstream>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>

namespace workbench {
using Error = std::runtime_error;

namespace {
std::string Lower(std::string_view text) {
	std::string out(text);
	for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return out;
}
bool Contains(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }

struct Url { std::string scheme, host, path; };
Url SplitUrl(std::string_view url) {
	Url out;
	auto colon = url.find("://");
	if (colon == url.npos) return out;
	out.scheme = Lower(url.substr(0, colon));
	auto rest = url.substr(colon + 3);
	auto end = rest.find_first_of("/?#");
	auto authority = rest.substr(0, end);
	out.path = end == rest.npos ? "/" : std::string(rest.substr(end));
	if (auto q = out.path.find_first_of("?#"); q != out.path.npos) out.path.erase(q);
	if (out.path.empty()) out.path = "/";
	if (auto at = authority.rfind('@'); at != authority.npos) authority = authority.substr(at + 1);
	if (!authority.empty() && authority.front() == '[') {
		auto close = authority.find(']');
		out.host = Lower(authority.substr(0, close == authority.npos ? authority.size() : close + 1));
	}
	else out.host = Lower(authority.substr(0, authority.find(':')));
	return out;
}
}

// ---- Sign-in -----------------------------------------------------------------------------------------------------

std::string CookieHeader(std::vector<Cookie> const& cookies, std::string_view url) {
	auto target = SplitUrl(url);
	std::string header;
	for (auto const& c : cookies) {
		std::string domain = Lower(c.domain);
		bool dot = !domain.empty() && domain.front() == '.';
		if (dot) domain.erase(0, 1);
		bool host_matches = target.host == domain ||
			((dot || c.subdomains) && target.host.size() > domain.size() && target.host.ends_with("." + domain));
		if (!host_matches) continue;
		if (!c.path.empty() && !target.path.starts_with(c.path)) continue;
		if (c.secure && target.scheme != "https") continue;
		if (!header.empty()) header += "; ";
		header += c.name + "=" + c.value;
	}
	return header;
}

WebRequest SignInRequest(SitePolicy const& site, std::vector<Cookie> const& cookies) {
	WebRequest request;
	if (site.id == "bilibili") request.url = "https://api.bilibili.com/x/web-interface/nav";
	else if (site.id == "youtube") request.url = "https://www.youtube.com/account";
	else if (site.id == "niconico") {
		request.url = "https://nvapi.nicovideo.jp/v1/users/me";
		request.headers = {{"X-Frontend-Id", "6"}, {"X-Frontend-Version", "0"}};
	}
	else throw Error("No sign-in check for this site");
	request.cookie_header = CookieHeader(cookies, request.url);
	return request;
}

SignInCheck ReadSignIn(SitePolicy const& site, WebResponse const& r) {
	if (r.status == 0) return {SignIn::Unknown, r.error.empty() ? "The site did not answer." : r.error, false};
	auto status = "HTTP " + std::to_string(r.status);
	if (site.id == "bilibili") {
		// The navigation status says whether the cookies belong to a signed-in account.
		if (r.status == 200 && Contains(r.body, "\"isLogin\":true")) return {SignIn::SignedIn, "Bilibili reports the account as signed in."};
		if (r.status == 200 && Contains(r.body, "\"isLogin\":false")) return {SignIn::SignedOut, "Bilibili reports no signed-in account."};
		return {SignIn::Unknown, "Bilibili answered without a sign-in status (" + status + ")."};
	}
	if (site.id == "youtube") {
		// The account page redirects to the Google sign-in when there is no signed-in account.
		if (r.status >= 300 && r.status < 400) {
			if (Contains(r.location, "accounts.google.com") || Contains(r.location, "ServiceLogin"))
				return {SignIn::SignedOut, "YouTube asked to sign in."};
			return {SignIn::Unknown, "YouTube redirected elsewhere (" + status + ")."};
		}
		if (r.status == 200 && Contains(r.body, "\"LOGGED_IN\":true")) return {SignIn::SignedIn, "YouTube shows the account page."};
		if (r.status == 200 && Contains(r.body, "\"LOGGED_IN\":false")) return {SignIn::SignedOut, "YouTube shows no signed-in account."};
		return {SignIn::Unknown, "YouTube answered without a sign-in status (" + status + ")."};
	}
	if (site.id == "niconico") {
		if (r.status == 200 && Contains(r.body, "\"status\":200") && Contains(r.body, "\"user\"")) return {SignIn::SignedIn, "Niconico returned the account."};
		if (r.status == 401) return {SignIn::SignedOut, "Niconico reports no signed-in account."};
		return {SignIn::Unknown, "Niconico answered without a sign-in status (" + status + ")."};
	}
	return {SignIn::Unknown, "No sign-in check for this site."};
}

SignInCheck CheckSignIn(SitePolicy const& site, std::vector<Cookie> const& cookies, WebFetch const& fetch, std::stop_token stop) {
	if (!fetch) return {SignIn::Unknown, "Checking a sign-in needs a build with network support."};
	auto request = SignInRequest(site, cookies);
	if (request.cookie_header.empty()) return {SignIn::SignedOut, "The authorization has no cookies for the address the site is checked at."};
	auto response = fetch(request, stop);
	std::fill(request.cookie_header.begin(), request.cookie_header.end(), '\0');
	return ReadSignIn(site, response);
}

// ---- Addresses -----------------------------------------------------------------------------------------------------

WebAddress CheckAddress(std::string_view text) {
	auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
	while (!text.empty() && space(text.front())) text.remove_prefix(1);
	while (!text.empty() && space(text.back())) text.remove_suffix(1);
	if (text.empty()) throw Error("Enter the address of the video.");
	if (text.size() > 4096) throw Error("The address is too long.");
	for (unsigned char c : text)
		if (c < 0x21 || c == 0x7f) throw Error("The address has spaces or control characters. Enter one address on each line.");
	auto url = SplitUrl(text);
	if (url.scheme != "http" && url.scheme != "https") throw Error("Only http and https addresses can be downloaded.");
	auto authority = text.substr(text.find("://") + 3);
	authority = authority.substr(0, authority.find_first_of("/?#"));
	if (authority.find('@') != authority.npos) throw Error("Addresses with a user name or password are not accepted.");
	if (url.host.empty() || url.host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-[]:") != std::string::npos)
		throw Error("The address has no valid host.");
	WebAddress out{std::string(text), url.host, {}};
	for (auto const& site : Sites())
		if (DomainAllowed(url.host, site)) out.site = site.id;
	// Short links of the supported sites.
	if (out.site.empty() && (url.host == "youtu.be")) out.site = "youtube";
	if (out.site.empty() && (url.host == "b23.tv")) out.site = "bilibili";
	if (out.site.empty() && (url.host == "nico.ms")) out.site = "niconico";
	return out;
}

// ---- yt-dlp ---------------------------------------------------------------------------------------------------------

namespace {
constexpr std::string_view progress_tag = "[wb-progress] ", process_tag = "[wb-process] ", info_tag = "[wb-info] ",
                           file_tag = "[wb-file] ";
int64_t Number(std::string_view text) {
	if (text.empty() || text == "NA" || text == "None") return -1;
	std::string s(text);
	char* end = nullptr;
	auto value = std::strtod(s.c_str(), &end);
	if (end == s.c_str() || value < 0) return -1;
	return static_cast<int64_t>(value);
}
std::vector<std::string_view> Fields(std::string_view text, char separator, size_t count) {
	std::vector<std::string_view> out;
	while (out.size() + 1 < count) {
		auto at = text.find(separator);
		if (at == text.npos) break;
		out.push_back(text.substr(0, at));
		text.remove_prefix(at + 1);
	}
	out.push_back(text);
	return out;
}
}

DownloadLine ParseDownloadLine(std::string_view line) {
	DownloadLine out;
	if (line.starts_with(progress_tag)) {
		auto f = Fields(line.substr(progress_tag.size()), ' ', 5);
		if (f.size() < 5) return out;
		DownloadProgress p;
		p.downloaded = Number(f[0]);
		p.total = Number(f[1]);
		if (p.total < 0) { p.total = Number(f[2]); p.estimated = p.total >= 0; }
		auto speed = std::string(f[3]);
		p.speed = speed.empty() || speed == "NA" || speed == "None" ? -1 : std::strtod(speed.c_str(), nullptr);
		p.eta = Number(f[4]);
		out.progress = p;
	}
	else if (line.starts_with(process_tag)) {
		DownloadProgress p;
		p.phase = DownloadProgress::Processing;
		auto f = Fields(line.substr(process_tag.size()), ' ', 2);
		p.processor = f.size() > 1 && f[1] != "NA" ? std::string(f[1]) : std::string();
		out.progress = p;
	}
	else if (line.starts_with(info_tag)) {
		auto f = Fields(line.substr(info_tag.size()), '\t', 4);
		if (f.size() == 4) out.info = DownloadInfo{std::string(f[0]), std::string(f[1]), std::string(f[2]), std::string(f[3])};
	}
	else if (line.starts_with(file_tag)) {
		out.file = std::string(line.substr(file_tag.size()));
	}
	return out;
}

std::vector<std::string> DownloadArguments(ToolSet const& tools, Path const& staging, Path const& temporary, Path const& cookies) {
	std::vector<std::string> args{
		"--ignore-config", "--no-plugin-dirs", "--no-cache-dir",
		// The address comes on the standard input, so it is never in the process list.
		"--batch-file", "-",
		// One item: a list is not expanded, and an address of a list only gives its first entry.
		"--no-playlist", "--playlist-items", "1",
		"--newline", "--no-colors", "--no-mtime", "--no-simulate", "--progress", "--no-quiet",
		"--no-write-info-json", "--no-write-description", "--no-write-thumbnail", "--no-write-subs", "--no-write-comments",
		"--no-exec", "--continue",
		"--retries", "3", "--fragment-retries", "3",
		"--progress-template", "download:[wb-progress] %(progress.downloaded_bytes)s %(progress.total_bytes)s "
		                      "%(progress.total_bytes_estimate)s %(progress.speed)s %(progress.eta)s",
		"--progress-template", "postprocess:[wb-process] %(progress.status)s %(progress.postprocessor)s",
		"--print", "video:[wb-info] %(extractor_key)s\t%(id)s\t%(ext)s\t%(title)s",
		"--print", "after_move:[wb-file] %(filepath)s",
		"--paths", staging.string(), "--paths", "temp:" + temporary.string(),
		"--output", "media.%(ext)s",
	};
	auto tool_args = tools.Arguments();
	args.insert(args.end(), tool_args.begin(), tool_args.end());
	if (!cookies.empty()) args.insert(args.end(), {"--cookies", cookies.string()});
	return args;
}

DownloadProblem ClassifyDownloadErrors(std::vector<std::string> const& errors) {
	DownloadProblem found = DownloadProblem::None;
	auto set = [&](DownloadProblem p) { if (found == DownloadProblem::None || found == DownloadProblem::Failed || found == DownloadProblem::Network) found = p; };
	for (auto const& line : errors) {
		if (!line.starts_with("ERROR:") && !Contains(line, "Errno 28")) continue;
		auto lower = Lower(line);
		if (Contains(lower, "no space left") || Contains(lower, "errno 28") || Contains(lower, "disk quota"))
			set(DownloadProblem::Space);
		else if (Contains(lower, "sign in") || Contains(lower, "login") || Contains(lower, "log in") || Contains(lower, "cookies") ||
		         Contains(lower, "members-only") || Contains(lower, "member") || Contains(lower, "premium") ||
		         Contains(lower, "confirm your age") || Contains(lower, "authentication") || Contains(lower, "http error 401"))
			set(DownloadProblem::SignIn);
		else if (Contains(lower, "unsupported url"))
			set(DownloadProblem::Unsupported);
		else if (Contains(lower, "private video") || Contains(lower, "video unavailable") || Contains(lower, "has been removed") ||
		         Contains(lower, "not available") || Contains(lower, "geo") || Contains(lower, "copyright") ||
		         Contains(lower, "http error 404") || Contains(lower, "http error 410") || Contains(lower, "http error 403"))
			set(DownloadProblem::Unavailable);
		else if (Contains(lower, "ffmpeg") || Contains(lower, "ffprobe") || Contains(lower, "postprocessing") ||
		         Contains(lower, "js runtime") || Contains(lower, "javascript") || Contains(lower, "n challenge") ||
		         Contains(lower, "requested format is not available"))
			set(DownloadProblem::Tool);
		else if (Contains(lower, "timed out") || Contains(lower, "connection") || Contains(lower, "network") ||
		         Contains(lower, "temporary failure") || Contains(lower, "name resolution") || Contains(lower, "getaddrinfo") ||
		         Contains(lower, "http error 5") || Contains(lower, "http error 429") || Contains(lower, "incomplete") ||
		         Contains(lower, "ssl") || Contains(lower, "unable to download"))
		{
			if (found == DownloadProblem::None || found == DownloadProblem::Failed) found = DownloadProblem::Network;
		}
		else if (found == DownloadProblem::None) found = DownloadProblem::Failed;
	}
	return found;
}

namespace {
std::pair<DownloadProblem, std::string_view> const problem_ids[] = {
	{DownloadProblem::None, ""}, {DownloadProblem::Network, "network"}, {DownloadProblem::SignIn, "sign_in"},
	{DownloadProblem::Unavailable, "unavailable"}, {DownloadProblem::Unsupported, "unsupported"},
	{DownloadProblem::Space, "space"}, {DownloadProblem::Tool, "tool"}, {DownloadProblem::Failed, "failed"},
};
}
std::string_view DownloadProblemId(DownloadProblem problem) {
	for (auto const& [p, id] : problem_ids) if (p == problem) return id;
	return "failed";
}
DownloadProblem ParseDownloadProblem(std::string_view id) {
	for (auto const& [p, name] : problem_ids) if (name == id) return p;
	return DownloadProblem::Failed;
}

// ---- Archive names ---------------------------------------------------------------------------------------------------

std::string_view ArchiveRuleId(ArchiveRule rule) {
	switch (rule) {
	case ArchiveRule::Platform: return "platform";
	case ArchiveRule::Series: return "series";
	case ArchiveRule::Episode: return "episode";
	}
	return "platform";
}
std::optional<ArchiveRule> ParseArchiveRule(std::string_view id) {
	for (auto rule : {ArchiveRule::Platform, ArchiveRule::Series, ArchiveRule::Episode})
		if (ArchiveRuleId(rule) == id) return rule;
	return std::nullopt;
}

namespace {
// A name every supported file system takes: no separators, reserved characters or control characters, no
// trailing dots or spaces, not a Windows device name, at most `limit` bytes without cutting a UTF-8 sequence.
std::string SafeName(std::string name, size_t limit) {
	std::string out;
	for (unsigned char c : name) {
		if (c < 0x20 || c == 0x7f) continue;
		if (std::string_view("/\\:*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos) out += '_';
		else out += static_cast<char>(c);
	}
	if (out.size() > limit) {
		size_t cut = limit;
		while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
		out.resize(cut);
	}
	while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
	while (!out.empty() && out.front() == ' ') out.erase(0, 1);
	auto upper = out.substr(0, out.find('.'));
	for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	for (auto reserved : {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
	                      "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"})
		if (upper == reserved) { out = "_" + out; break; }
	return out;
}
}

std::string ArchiveName(std::string const& name_template, ArchiveFields const& fields, std::string const& ext) {
	std::map<std::string, std::string> values{{"episode", fields.episode}, {"title", fields.title}, {"site", fields.site},
	                                          {"id", fields.id}, {"series", fields.series}};
	std::string out;
	bool skip_separator = false;
	for (size_t i = 0; i < name_template.size();) {
		if (name_template[i] == '{') {
			auto close = name_template.find('}', i);
			if (close != std::string::npos) {
				auto key = name_template.substr(i + 1, close - i - 1);
				if (auto it = values.find(key); it != values.end()) {
					if (it->second.empty()) {
						// Drop the text just before the empty field when it is a prefix of it, such as the "E" of "E{episode}".
						while (!out.empty() && std::isalpha(static_cast<unsigned char>(out.back())) &&
						       (out.size() == 1 || !std::isalpha(static_cast<unsigned char>(out[out.size() - 2]))))
							out.pop_back();
						skip_separator = true;
					}
					else { out += it->second; skip_separator = false; }
					i = close + 1;
					continue;
				}
			}
		}
		if (skip_separator) {
			// The separator after an empty field: spaces and dashes, or the leftover of a bracket such as "-]".
			char c = name_template[i];
			if (c == ' ' || c == '-' || c == '_' || c == '.') { ++i; continue; }
			skip_separator = false;
		}
		out += name_template[i++];
	}
	// Empty brackets left by fields that were all empty.
	for (auto empty : {"[]", "()", "[-]", "(-)"})
		for (size_t at; (at = out.find(empty)) != std::string::npos;) out.erase(at, std::string_view(empty).size());
	auto name = SafeName(out, 180);
	if (name.empty()) name = SafeName(fields.id.empty() ? "download" : fields.id, 180);
	if (name.empty()) name = "download";
	auto extension = SafeName(ext, 16);
	return extension.empty() ? name : name + "." + extension;
}

Path ArchiveFolder(Path const& video, ArchiveRule rule, ArchiveFields const& fields) {
	switch (rule) {
	case ArchiveRule::Platform:
		return video / SafeName(fields.site.empty() ? "Other" : fields.site, 80);
	case ArchiveRule::Series:
		if (fields.series.empty()) throw Error("This project is not an episode of a series. Choose the platform folder instead.");
		return video / SafeName(fields.series, 80);
	case ArchiveRule::Episode:
		if (fields.series.empty() || fields.episode.empty())
			throw Error("This project is not an episode of a series. Choose the platform folder instead.");
		return video / SafeName(fields.series, 80) / SafeName(fields.episode, 80);
	}
	return video;
}
}

// ---- One attempt -------------------------------------------------------------------------------------------------------

namespace workbench {
namespace fs = std::filesystem;

std::string RedactLine(std::string_view line) {
	std::string out;
	out.reserve(line.size());
	for (size_t i = 0; i < line.size();) {
		auto scheme = line.find("://", i);
		if (scheme == line.npos) { out.append(line.substr(i)); break; }
		auto end = line.find_first_of(" \t\"'<>", scheme);
		auto query = line.find_first_of("?#", scheme);
		if (query != line.npos && (end == line.npos || query < end)) {
			out.append(line.substr(i, query - i));
			out += "?…";
			i = end == line.npos ? line.size() : end;
		}
		else {
			auto stop = end == line.npos ? line.size() : end;
			out.append(line.substr(i, stop - i));
			i = stop;
		}
	}
	if (out.size() > 500) out = out.substr(0, 500) + "…";
	return out;
}

std::vector<std::pair<std::string, std::string>> ProxyEnvironment() {
	std::vector<std::pair<std::string, std::string>> out;
	for (auto name : {"http_proxy", "https_proxy", "all_proxy", "no_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "NO_PROXY"}) {
		auto value = std::getenv(name);
		// A proxy with a password in it stays out: the password would be in the tool's environment.
		if (value && *value && std::string_view(value).find('@') == std::string_view::npos) out.emplace_back(name, value);
	}
	return out;
}

namespace {
int64_t Seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string FirstError(std::vector<std::string> const& errors) {
	for (auto const& line : errors)
		if (line.starts_with("ERROR:")) return RedactLine(line);
	return {};
}
}

SignInCheck CheckAccount(Index& index, std::string const& account_id, SecretKeeper const& keeper, WebFetch const& fetch, std::stop_token stop) {
	auto account = index.GetAccount(account_id);
	auto site = FindSite(account.site);
	if (!site) return {SignIn::Unknown, "Unknown site", true};
	auto text = index.LoadCredential(account_id, keeper);
	if (!text) return {SignIn::SignedOut, "The account needs to be authorized again.", true};
	auto cookies = FilterCookies(ParseCookieFile(*text), *site, Seconds());
	std::fill(text->begin(), text->end(), '\0');
	auto check = CheckSignIn(*site, cookies, fetch, stop);
	for (auto& c : cookies) std::fill(c.value.begin(), c.value.end(), '\0');
	if (check.result == SignIn::SignedIn) index.SetAccountState(account_id, account.revision, AccountState::Validated);
	else if (check.result == SignIn::SignedOut) index.SetAccountState(account_id, account.revision, AccountState::Expired);
	return check;
}

DownloadTask RunDownload(Index& index, DownloadClaim const& claim, DownloadEnvironment const& env,
                         DownloadProgressSink const& progress, std::stop_token stop) {
	auto const& task = claim.task;
	DownloadEnd end;
	end.max_retries = env.max_retries;
	auto finish = [&] { return index.FinishDownload(claim, end); };
	try {
		if (!env.tools.yt_dlp.Usable()) {
			end.problem = "tool";
			end.reason = "yt-dlp is not available: " + env.tools.yt_dlp.problem;
			return finish();
		}
		std::vector<Cookie> cookies;
		if (!task.account_id.empty()) {
			auto account = index.GetAccount(task.account_id);
			auto site = FindSite(account.site);
			if (!site || account.revision != claim.revision) {
				end.problem = "sign_in";
				end.reason = "The account's authorization changed. Start the download again.";
				return finish();
			}
			auto text = index.LoadCredential(task.account_id, env.keeper);
			if (!text) {
				end.problem = "sign_in";
				end.reason = "The account needs to be authorized again before this download can use it.";
				return finish();
			}
			cookies = FilterCookies(ParseCookieFile(*text), *site, Seconds());
			std::fill(text->begin(), text->end(), '\0');
			auto check = CheckSignIn(*site, cookies, env.fetch, stop);
			if (stop.stop_requested()) { end.cancelled = true; return finish(); }
			if (check.result == SignIn::SignedIn) index.SetAccountState(task.account_id, claim.revision, AccountState::Validated);
			else {
				if (check.result == SignIn::SignedOut) index.SetAccountState(task.account_id, claim.revision, AccountState::Expired);
				end.problem = check.answered ? "sign_in" : "network";
				end.reason = check.result == SignIn::SignedOut
					? "The site says the account is not signed in: " + check.detail + " Authorize the account again."
					: "The account's sign-in could not be confirmed: " + check.detail;
				for (auto& c : cookies) std::fill(c.value.begin(), c.value.end(), '\0');
				return finish();
			}
		}

		PrivateFolder secret(env.private_area);
		Path cookie_file;
		if (!cookies.empty()) {
			cookie_file = secret.Get() / "cookies.txt";
			auto text = WriteCookieFile(cookies);
			for (auto& c : cookies) std::fill(c.value.begin(), c.value.end(), '\0');
			{
				std::ofstream out(cookie_file.c_str(), std::ios::binary | std::ios::trunc);
				out << text;
				if (!out.flush()) throw std::runtime_error("Cannot write the private cookie copy");
			}
			std::fill(text.begin(), text.end(), '\0');
		}
		auto staging = index.DownloadFolder(task.id);
		auto parts = staging / "parts";
		fs::create_directories(parts);

		ProcessOptions options;
		options.argv = {env.tools.yt_dlp.path.string()};
		auto args = DownloadArguments(env.tools, staging, parts, cookie_file);
		options.argv.insert(options.argv.end(), args.begin(), args.end());
		options.input = task.url + "\n";
		options.folder = secret.Get();
		auto tmp = secret.Get().string();
		options.environment = {{"TMPDIR", tmp}, {"TEMP", tmp}, {"TMP", tmp}};
		options.environment.insert(options.environment.end(), env.environment.begin(), env.environment.end());
		options.keep_lines = 60;

		std::optional<std::string> file;
		auto phase = std::string("resolving");
		auto last_write = std::chrono::steady_clock::time_point{};
		options.on_line = [&](bool, std::string_view line) {
			auto parsed = ParseDownloadLine(line);
			if (parsed.info) index.RecordDownloadInfo(task.id, parsed.info->extractor, parsed.info->id, parsed.info->title, parsed.info->ext);
			if (parsed.file) file = *parsed.file;
			if (parsed.progress) {
				auto wanted = parsed.progress->phase == DownloadProgress::Processing ? "postprocessing" : "running";
				if (phase != wanted) { phase = wanted; index.SetDownloadPhase(claim, phase); }
				auto now = std::chrono::steady_clock::now();
				if (parsed.progress->phase == DownloadProgress::Downloading && now - last_write > std::chrono::seconds(2)) {
					last_write = now;
					index.RecordDownloadProgress(task.id, parsed.progress->downloaded, parsed.progress->total);
				}
				if (progress) progress(task.id, *parsed.progress);
			}
		};
		auto run = RunProcess(options, stop);
		// The cookie copy and everything the tool put in the private folder go before anything else.
		secret.Remove();

		if (run.cancelled || stop.stop_requested()) {
			end.cancelled = true;
			auto ended = finish();
			if (ended.state == "cancelled") { std::error_code ec; fs::remove_all(staging, ec); }
			return ended;
		}
		if (run.Succeeded() && file) {
			index.SetDownloadPhase(claim, "verifying");
			Path found(*file);
			std::error_code ec;
			bool inside = found.is_absolute() && detail::ContainsPath(staging, found) && fs::is_regular_file(found, ec) && !detail::Linked(found);
			if (!inside || fs::file_size(found, ec) == 0) {
				end.problem = "failed";
				end.reason = "yt-dlp finished, but the file it named is missing or empty.";
				return finish();
			}
			fs::remove_all(parts, ec);
			if (task.project_id.empty()) {
				// Without a project the file waits in the Inbox, which a cancelled or failed download does not touch.
				auto inbox = index.InboxFolder(task.id);
				fs::create_directories(inbox);
				auto target = inbox / found.filename();
				fs::rename(found, target);
				fs::remove_all(staging, ec);
				found = target;
			}
			end.file = found;
			return finish();
		}
		end.problem = std::string(DownloadProblemId(ClassifyDownloadErrors(run.errors)));
		if (end.problem.empty()) end.problem = "failed";
		end.reason = FirstError(run.errors);
		if (end.reason.empty())
			end.reason = run.timed_out ? "yt-dlp did not finish in time." :
			             run.Succeeded() ? "yt-dlp did not name a downloaded file." :
			             "yt-dlp ended with exit code " + std::to_string(run.exit_code) + ".";
		return finish();
	}
	catch (std::exception const& e) {
		end = {};
		end.problem = "failed";
		end.reason = RedactLine(e.what());
		return finish();
	}
}
}
