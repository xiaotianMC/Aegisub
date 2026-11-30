// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_tools.h"

#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace workbench {
// The folder for short-lived secret material: cookie exports and the copies tools make of them. Only the current
// user can read it; each use takes a folder of its own inside, removed when the use ends or, after a crash, by
// SweepPrivateArea. Throws when no such folder can be made.
Path PrivateArea(Path const& database);
class PrivateFolder {
	struct Lock;
	std::unique_ptr<Lock> lock;
	Path folder;
public:
	explicit PrivateFolder(Path const& area);
	~PrivateFolder();
	PrivateFolder(PrivateFolder const&) = delete;
	Path const& Get() const { return folder; }
	// Removes the folder and everything in it; false when something is left, which the next sweep retries.
	bool Remove();
};
struct SweepResult { int64_t removed = 0, left = 0; };
// Removes the folders of uses that ended without removing them, leaving those of running instances alone.
SweepResult SweepPrivateArea(Path const& area);

// The browsers cookies can be read from. Which profile is always the user's explicit choice.
enum class Browser { Firefox, Chrome, Edge };
std::vector<Browser> const& Browsers();
std::string_view BrowserId(Browser browser);   // as yt-dlp names it
std::string_view BrowserName(Browser browser); // for showing
struct BrowserProfile {
	Browser browser = Browser::Firefox;
	std::string name; // the folder name, which browsers also show
	Path path;        // the profile folder
};
// The profiles in the browser's usual places for the current user that hold a cookie database.
std::vector<BrowserProfile> FindBrowserProfiles(Browser browser);
// The keyrings yt-dlp can take the key of a Chromium browser's cookies from on Linux; empty for the default.
std::vector<std::string> const& BrowserKeyrings();
struct BrowserSource {
	Browser browser = Browser::Firefox;
	Path profile;          // never empty
	std::string keyring;   // Chrome and Edge on Linux only, one of BrowserKeyrings
	std::string container; // Firefox only, empty for none
};
// BROWSER[+KEYRING][:PROFILE][::CONTAINER], built only from checked fields; throws for a field that would change
// how yt-dlp reads it.
std::string BrowserSpec(BrowserSource const& source);
// The same without the profile's folder, for showing and remembering a consent.
std::string BrowserLabel(BrowserSource const& source);

// Why reading the browser gave no usable credential. Nothing is stored for any of them, and none falls back to
// another account or to downloading without one.
enum class BrowserProblem {
	None,
	MissingTool,  // yt-dlp is not usable
	NoProfile,    // no cookie database in the chosen profile, or no such container
	InUse,        // the browser holds its database; closing the browser may help
	Decryption,   // the cookies could not be decrypted
	Partial,      // some cookies could not be decrypted, so the site's may be missing
	NoSiteCookies,// nothing for the site: not signed in with this profile
	Failed,       // anything else; the detail says what yt-dlp reported
	Cancelled,
};
struct BrowserRead {
	BrowserProblem problem = BrowserProblem::Failed;
	std::string detail;          // yt-dlp's error lines, which never hold cookie values
	std::vector<Cookie> cookies; // the site's alone
	CookieScope scope;
	size_t read = 0, undecrypted = 0;
	bool cleanup_failed = false; // the export could not be removed; the private area sweep retries
};
// Runs yt-dlp without any address, so it only reads the profile and writes its cookies to a file in a private
// folder, with its temporary files there too and network access pointed at a closed port. The file is read,
// filtered to the site and removed before this returns; the cookies of other sites go with it.
BrowserRead ReadBrowserCookies(ToolStatus const& yt_dlp, BrowserSource const& source, SitePolicy const& site,
                               Path const& area, int64_t now, std::stop_token stop = {});
// Sorts what yt-dlp reported for a read, for tests and for reads that produced no file.
BrowserProblem ClassifyBrowserOutput(std::vector<std::string> const& errors, size_t* read = nullptr, size_t* undecrypted = nullptr);
}
