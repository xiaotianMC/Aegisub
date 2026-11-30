// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_browser.h"
#include "workbench_tools.h"

#include <functional>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace workbench {
// ---- Checking a sign-in with the site --------------------------------------------------------------------------

// One request of a sign-in check: a GET of a fixed address of the site, sent with the site's cookies only and
// never following a redirect, so the cookies cannot reach another host.
struct WebRequest {
	std::string url;
	std::string cookie_header; // "name=value; name=value"
	std::vector<std::pair<std::string, std::string>> headers;
};
struct WebResponse {
	long status = 0;         // 0 when no answer came
	std::string body;        // at most 2 MB
	std::string location;    // of a redirect
	std::string error;       // why no answer came
};
using WebFetch = std::function<WebResponse(WebRequest const&, std::stop_token)>;

enum class SignIn {
	SignedIn,  // the site answered as it does to a signed-in browser
	SignedOut, // the site answered as it does to a browser that is not signed in
	Unknown,   // no answer, or one that says neither
};
struct SignInCheck {
	SignIn result = SignIn::Unknown;
	std::string detail; // why, without any cookie value
	bool answered = true; // false when the site could not be reached
};
// The request each site is checked with. The checks only read the account's own page or status; nothing is changed.
WebRequest SignInRequest(SitePolicy const& site, std::vector<Cookie> const& cookies);
SignInCheck ReadSignIn(SitePolicy const& site, WebResponse const& response);
SignInCheck CheckSignIn(SitePolicy const& site, std::vector<Cookie> const& cookies, WebFetch const& fetch, std::stop_token stop = {});
// The cookies a request to `url` would carry, as a Cookie header: those whose domain covers the host, whose path
// covers the request's and which are not secure-only on plain http.
std::string CookieHeader(std::vector<Cookie> const& cookies, std::string_view url);

// ---- Addresses -------------------------------------------------------------------------------------------------

struct WebAddress {
	std::string url;    // as given, trimmed
	std::string host;   // lower case, without port
	std::string site;   // the supported site the host belongs to, empty for another
};
// Accepts http and https addresses without spaces or control characters and without user names or passwords;
// throws with what is wrong otherwise.
WebAddress CheckAddress(std::string_view text);

// ---- Running yt-dlp ---------------------------------------------------------------------------------------------

// What yt-dlp prints for the lines it is asked for: progress, the item's details and the finished file.
struct DownloadProgress {
	enum Phase { Downloading, Processing } phase = Downloading;
	int64_t downloaded = -1, total = -1; // bytes; -1 when unknown, and the total may be an estimate
	bool estimated = false;
	double speed = -1;                   // bytes a second
	int64_t eta = -1;                    // seconds
	std::string processor;               // which post-processor, while processing
};
struct DownloadInfo {
	std::string extractor, id, ext, title;
};
struct DownloadLine {
	std::optional<DownloadProgress> progress;
	std::optional<DownloadInfo> info;
	std::optional<std::string> file; // the finished file's full path
};
DownloadLine ParseDownloadLine(std::string_view line);
// The arguments of one download, after the program: nothing from the user goes in but the address, which goes
// through the standard input. `cookies` is the attempt's private copy, empty for an anonymous one.
std::vector<std::string> DownloadArguments(ToolSet const& tools, Path const& staging, Path const& temporary, Path const& cookies);

// Why a download attempt ended without a file. Only Network is retried by itself; the others wait for the user.
enum class DownloadProblem {
	None,
	Network,     // the connection failed or the site answered with a temporary error
	SignIn,      // the item needs a sign-in, or a different account
	Unavailable, // removed, private, region locked or otherwise not offered
	Unsupported, // not an address yt-dlp knows how to download
	Space,       // the disk is full
	Tool,        // yt-dlp or FFmpeg failed in a way that needs a newer or different tool
	Failed,      // anything else
};
DownloadProblem ClassifyDownloadErrors(std::vector<std::string> const& errors);
std::string_view DownloadProblemId(DownloadProblem problem);
DownloadProblem ParseDownloadProblem(std::string_view id);

// ---- Archive names ----------------------------------------------------------------------------------------------

// ---- One attempt ------------------------------------------------------------------------------------------------

struct DownloadEnvironment {
	ToolSet tools;
	SecretKeeper keeper;
	Path private_area;
	WebFetch fetch;
	int max_retries = 3;
	std::vector<std::pair<std::string, std::string>> environment; // proxies and the like, passed to yt-dlp
};
// Live progress of an attempt, for showing; only a little of it is written to the library.
using DownloadProgressSink = std::function<void(std::string const& task, DownloadProgress const& progress)>;
// Runs a claimed attempt to its end: checks the account with its site first, gives yt-dlp a private copy of the
// cookies, records what the site said the item is and where the file is, and ends the attempt. Never switches to
// another account or to an anonymous download when the account's check fails.
DownloadTask RunDownload(Index& index, DownloadClaim const& claim, DownloadEnvironment const& environment,
                         DownloadProgressSink const& progress = {}, std::stop_token stop = {});
// Checks an account's current credential with its site and records the result.
SignInCheck CheckAccount(Index& index, std::string const& account_id, SecretKeeper const& keeper, WebFetch const& fetch,
                         std::stop_token stop = {});
// The proxy settings of this process's environment that carry no password, for yt-dlp.
std::vector<std::pair<std::string, std::string>> ProxyEnvironment();
// An error line with the query parts of addresses removed, which can hold tokens.
std::string RedactLine(std::string_view line);

// Where in the project's video folder a download goes.
enum class ArchiveRule {
	Platform, // video/<site>/name
	Series,   // video/<series>/name
	Episode,  // video/<series>/<episode>/name
};
std::string_view ArchiveRuleId(ArchiveRule rule);
std::optional<ArchiveRule> ParseArchiveRule(std::string_view id);
struct ArchiveFields {
	std::string episode, title, site, id, series;
};
// The file name for a finished download from the name template ({episode}, {title}, {site}, {id}) and the
// extension. A part that comes out empty takes the separator after it along, so "E{episode} - " disappears for a
// project that is not an episode. Characters no file system takes are replaced and the name is kept short.
std::string ArchiveName(std::string const& name_template, ArchiveFields const& fields, std::string const& ext);
// The folder inside the project, relative to its root; throws when the rule needs a series or episode the project
// does not have.
Path ArchiveFolder(Path const& video, ArchiveRule rule, ArchiveFields const& fields);
}
