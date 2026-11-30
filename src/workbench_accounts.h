// SPDX-License-Identifier: ISC
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace workbench {
// A site downloads can sign in to, fixed in the application: which cookie domains belong to it, and which cookie
// names a signed-in browser has there. Having those cookies is a sign of a login, not proof of one.
struct SitePolicy {
	std::string id, name;
	std::vector<std::string> domains;       // each with all its subdomains
	std::vector<std::string> login_cookies; // any one of them suggests a login
	std::string login_url;
};
std::vector<SitePolicy> const& Sites();
SitePolicy const* FindSite(std::string_view id);
// Whether a cookie for `domain` (with or without its leading dot) belongs to the site: the domain is one of the
// site's or ends in "." and one of them, so look-alikes such as "evilbilibili.com" or "bilibili.com.example" do not.
bool DomainAllowed(std::string_view domain, SitePolicy const& site);

// One line of a Netscape (Mozilla) cookie file.
struct Cookie {
	std::string domain;      // as written, with its leading dot if any
	bool subdomains = false; // the second field
	std::string path;
	bool secure = false;
	int64_t expires = 0;     // 0 for a cookie that lasts the browser session
	std::string name, value;
	bool http_only = false;  // the line began with "#HttpOnly_"
	bool operator==(Cookie const&) const = default;
};
// Thrown for a file that is not a Netscape cookie file; says what is wrong and, for a bad line, which.
struct CookieFormatError : std::runtime_error { using std::runtime_error::runtime_error; };
constexpr size_t max_cookie_file = 4 * 1024 * 1024, max_cookie_line = 16 * 1024, max_cookies = 20000;
std::vector<Cookie> ParseCookieFile(std::string_view text);
// The file yt-dlp reads, with "\n" line ends.
std::string WriteCookieFile(std::vector<Cookie> const& cookies);

// What filtering kept, for showing without any cookie value.
struct CookieScope {
	std::vector<std::string> domains; // kept, without leading dots, sorted
	size_t kept = 0, dropped = 0, expired = 0, session = 0;
	bool login_cookie = false;        // a login cookie of the site was kept and has not expired
	int64_t login_expires = 0;        // the latest expiry of those, 0 when they last the session or there are none
};
// The cookies of the site that have not expired at `now`; expired ones are counted and left out.
std::vector<Cookie> FilterCookies(std::vector<Cookie> const& cookies, SitePolicy const& site, int64_t now, CookieScope* scope = nullptr);

// Where a credential came from, and whether the user asked for it to be kept beyond this run.
enum class AuthSource { Browser, File };
enum class Persistence { Session, Remembered };
// Unknown until a check with the site; a check only holds for when it was made. NeedsReauth also covers a
// session credential after a restart and any credential on another machine or user account.
enum class AccountState { Unknown, Validated, Expired, Revoked, NeedsReauth };
struct Account {
	std::string id, site, name;
	AuthSource source = AuthSource::File;
	Persistence persistence = Persistence::Session;
	std::string browser;           // the browser and profile it was read from, never a secret
	AccountState state = AccountState::NeedsReauth;
	int64_t checked_at = 0;
	int64_t revision = 0;          // of the credential; each new one counts up
	bool has_credential = false;
	bool cleanup_pending = false;  // removing an old or cleared credential failed and will be tried again
	CookieScope scope;             // what the current credential covers, counts and domains only
};
// The keychain a remembered credential goes to; the application passes its own, tests a map.
struct SecretKeeper {
	std::function<bool(std::string const& key, std::string const& value)> save;
	std::function<std::optional<std::string>(std::string const& key)> load;
	std::function<bool(std::string const& key)> forget;
};
// Session credentials live in this process alone.
void HoldSessionSecret(std::string const& key, std::string const& value);
std::optional<std::string> HeldSessionSecret(std::string const& key);
void DropSessionSecret(std::string const& key);
// This machine and user account, as a digest: credentials saved under another one are never used.
std::string LocalBinding();
}
