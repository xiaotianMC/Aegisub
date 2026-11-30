// SPDX-License-Identifier: ISC
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// Checking this project's GitHub Releases for a newer Aegisub Workbench (Q01). Only the fixed repository is asked,
// only a published, non-draft, non-prerelease release counts, and nothing is ever downloaded or installed: the
// result names the release page for the user to open.
namespace workbench::release {
constexpr char latest_url[] = "https://api.github.com/repos/xiaotianMC/Aegisub/releases/latest";
constexpr char list_url[] = "https://api.github.com/repos/xiaotianMC/Aegisub/releases?per_page=100";
constexpr char releases_page[] = "https://github.com/xiaotianMC/Aegisub/releases";
constexpr char page_prefix[] = "https://github.com/xiaotianMC/Aegisub/releases/tag/";
constexpr char tag_prefix[] = "aeg-v";

struct Version {
	int64_t major = 0, minor = 0, patch = 0;
	std::string prerelease; // after '-', empty for a release
	std::string text() const;
};
// "aeg-v1.2.3" or "aeg-v1.2.3-rc.1"; build metadata after '+' is ignored. Any other tag, including upstream
// Aegisub's "v3.4.2", is not one of this project's.
std::optional<Version> ParseTag(std::string_view tag);
// "1.2.3" as the build records a tagged release.
std::optional<Version> ParseVersion(std::string_view text);
// Semantic version order: numbers first; a prerelease comes before its release.
int Compare(Version const& a, Version const& b);

struct Answer {
	long status = 0;                            // 0 when no answer came
	std::string body;
	std::map<std::string, std::string> headers; // names in lower case
	std::string error;                          // why no answer came
};
// What an earlier answer said, kept to ask again with If-None-Match.
struct Cache {
	std::string etag, body;
	int64_t fetched_at = 0;
};

enum class Outcome {
	Newer,       // a newer release is published
	Same,        // this is the latest release
	LocalNewer,  // this build is newer than the latest release
	Development, // this is not a release build, so it cannot be compared
	NoRelease,   // the project has published no release yet, as the release list showed
	Failed,      // the check did not give an answer; never read as "up to date"
};
struct Release {
	std::string tag, name, notes, page;
	Version version;
	int64_t published_at = 0;
};
struct Result {
	Outcome outcome = Outcome::Failed;
	Release release;              // for Newer, Same, LocalNewer and Development
	std::string detail;           // why it failed
	int64_t retry_after = 0;      // seconds to wait before asking again, when the site said so
	std::optional<Cache> cache;   // to keep for the next check, after a good answer
	bool check_list = false;      // the latest release was not found: ask `list_url` and read it with InterpretList
};
// Reads an answer to a request for `latest_url`. `local` is this build's release version, empty for a development
// build. `now` is a Unix time, for a rate limit that names when it ends.
Result Interpret(Answer const& answer, std::optional<Version> const& local, std::optional<Cache> const& cache, int64_t now);
// Reads an answer to `list_url` after the latest release was not found: NoRelease only when the whole list came
// back and holds no published release of this project; otherwise the check could not tell.
Result InterpretList(Answer const& answer);
}
