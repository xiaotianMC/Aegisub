// SPDX-License-Identifier: ISC
#include "workbench_accounts.h"

#include <libaegisub/sha256.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace workbench {
std::vector<SitePolicy> const& Sites() {
	// The login cookies are those the sites set for a signed-in browser; R26.f.3 checks them against real
	// accounts before they count as more than a hint.
	static std::vector<SitePolicy> const sites{
		{"bilibili", "Bilibili", {"bilibili.com"}, {"SESSDATA", "DedeUserID"}, "https://passport.bilibili.com/login"},
		{"youtube", "YouTube", {"youtube.com"}, {"SAPISID", "__Secure-3PAPISID", "LOGIN_INFO"}, "https://www.youtube.com/"},
		{"niconico", "Niconico", {"nicovideo.jp"}, {"user_session"}, "https://account.nicovideo.jp/login"},
	};
	return sites;
}

SitePolicy const* FindSite(std::string_view id) {
	for (auto const& site : Sites()) if (site.id == id) return &site;
	return nullptr;
}

namespace {
std::string Lower(std::string_view text) {
	std::string result(text);
	for (auto& c : result) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return result;
}
bool ValidDomain(std::string_view domain) {
	if (!domain.empty() && domain.front() == '.') domain.remove_prefix(1);
	if (domain.empty() || domain.size() > 253 || domain.back() == '.') return false;
	char previous = '.';
	for (char c : domain) {
		bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
		if (!ok || (c == '.' && previous == '.')) return false;
		previous = c;
	}
	return true;
}
bool Flag(std::string_view field, bool& value) {
	if (field == "TRUE") value = true;
	else if (field == "FALSE") value = false;
	else return false;
	return true;
}
}

bool DomainAllowed(std::string_view domain, SitePolicy const& site) {
	if (!domain.empty() && domain.front() == '.') domain.remove_prefix(1);
	auto host = Lower(domain);
	for (auto const& allowed : site.domains) {
		if (host == allowed) return true;
		if (host.size() > allowed.size() && host.ends_with(allowed) && host[host.size() - allowed.size() - 1] == '.') return true;
	}
	return false;
}

std::vector<Cookie> ParseCookieFile(std::string_view text) {
	if (text.size() > max_cookie_file) throw CookieFormatError("The cookie file is larger than 4 MB.");
	if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
	auto start = text.find_first_not_of(" \t\r\n");
	auto opening = start == text.npos ? std::string_view() : text.substr(start);
	if (opening.starts_with("SQLite format 3"))
		throw CookieFormatError("This is a browser's cookie database, not a cookie file. Export the cookies as a Netscape cookie file.");
	if (opening.starts_with("[") || opening.starts_with("{"))
		throw CookieFormatError("This is a JSON file. Export the cookies as a Netscape cookie file, which begins with \"# Netscape HTTP Cookie File\".");
	if (Lower(opening.substr(0, 7)) == "cookie:")
		throw CookieFormatError("This is a copied request header. Export the cookies as a Netscape cookie file.");

	std::vector<Cookie> cookies;
	size_t number = 0;
	while (!text.empty()) {
		auto end = text.find('\n');
		auto line = text.substr(0, end);
		text = end == text.npos ? std::string_view() : text.substr(end + 1);
		++number;
		if (line.ends_with('\r')) line.remove_suffix(1);
		auto where = "Line " + std::to_string(number) + " of the cookie file ";
		if (line.size() > max_cookie_line) throw CookieFormatError(where + "is longer than 16 KB.");
		if (number == 1) {
			if (line != "# Netscape HTTP Cookie File" && line != "# HTTP Cookie File")
				throw CookieFormatError("A cookie file begins with \"# Netscape HTTP Cookie File\" or \"# HTTP Cookie File\".");
			continue;
		}
		for (unsigned char c : line)
			if ((c < 0x20 && c != '\t') || c == 0x7f) throw CookieFormatError(where + "has a control character.");
		Cookie cookie;
		if (line.starts_with("#HttpOnly_")) { cookie.http_only = true; line.remove_prefix(10); }
		else if (line.empty() || line.front() == '#' || line.find_first_not_of(" \t") == line.npos) continue;
		std::vector<std::string_view> fields;
		for (size_t from = 0;;) {
			auto tab = line.find('\t', from);
			fields.push_back(line.substr(from, tab == line.npos ? line.npos : tab - from));
			if (tab == line.npos) break;
			from = tab + 1;
		}
		if (fields.size() != 7) throw CookieFormatError(where + "does not have the seven tab-separated fields of a cookie.");
		if (!ValidDomain(fields[0])) throw CookieFormatError(where + "has an invalid domain.");
		if (!Flag(fields[1], cookie.subdomains) || !Flag(fields[3], cookie.secure))
			throw CookieFormatError(where + "has a field that should be TRUE or FALSE.");
		if (fields[2].empty() || fields[2].front() != '/') throw CookieFormatError(where + "has a path that does not begin with \"/\".");
		auto expires = fields[4];
		if (expires.size() > 18 || expires.find_first_not_of("0123456789") != expires.npos)
			throw CookieFormatError(where + "has an invalid expiry time.");
		for (char c : expires) cookie.expires = cookie.expires * 10 + (c - '0');
		if (fields[5].empty()) throw CookieFormatError(where + "has a cookie without a name.");
		cookie.domain = Lower(fields[0]);
		cookie.path = fields[2];
		cookie.name = fields[5];
		cookie.value = fields[6];
		cookies.push_back(std::move(cookie));
		if (cookies.size() > max_cookies) throw CookieFormatError("The cookie file has more than 20000 cookies.");
	}
	if (number == 0) throw CookieFormatError("The cookie file is empty.");
	return cookies;
}

std::string WriteCookieFile(std::vector<Cookie> const& cookies) {
	std::string text = "# Netscape HTTP Cookie File\n";
	for (auto const& c : cookies) {
		if (c.http_only) text += "#HttpOnly_";
		text += c.domain + "\t" + (c.subdomains ? "TRUE" : "FALSE") + "\t" + c.path + "\t" + (c.secure ? "TRUE" : "FALSE") + "\t" +
		        std::to_string(c.expires) + "\t" + c.name + "\t" + c.value + "\n";
	}
	return text;
}

std::vector<Cookie> FilterCookies(std::vector<Cookie> const& cookies, SitePolicy const& site, int64_t now, CookieScope* scope) {
	CookieScope found;
	std::set<std::string> domains;
	std::vector<Cookie> kept;
	for (auto const& cookie : cookies) {
		if (!DomainAllowed(cookie.domain, site)) { ++found.dropped; continue; }
		if (cookie.expires && cookie.expires <= now) { ++found.expired; continue; }
		kept.push_back(cookie);
		domains.insert(cookie.domain.front() == '.' ? cookie.domain.substr(1) : cookie.domain);
		if (!cookie.expires) ++found.session;
		if (std::find(site.login_cookies.begin(), site.login_cookies.end(), cookie.name) != site.login_cookies.end() && !cookie.value.empty()) {
			found.login_cookie = true;
			found.login_expires = std::max(found.login_expires, cookie.expires);
		}
	}
	found.kept = kept.size();
	found.domains.assign(domains.begin(), domains.end());
	if (scope) *scope = std::move(found);
	return kept;
}

namespace {
std::mutex held_lock;
std::map<std::string, std::string>& Held() { static std::map<std::string, std::string> held; return held; }
}
void HoldSessionSecret(std::string const& key, std::string const& value) {
	std::lock_guard guard(held_lock);
	Held()[key] = value;
}
std::optional<std::string> HeldSessionSecret(std::string const& key) {
	std::lock_guard guard(held_lock);
	auto it = Held().find(key);
	return it == Held().end() ? std::nullopt : std::optional(it->second);
}
void DropSessionSecret(std::string const& key) {
	std::lock_guard guard(held_lock);
	Held().erase(key);
}

std::string LocalBinding() {
	agi::Sha256 hash;
	hash.Update(std::string_view("aegisub-workbench-binding\n"));
#ifdef _WIN32
	for (auto name : {"COMPUTERNAME", "USERDOMAIN", "USERNAME", "USERPROFILE"}) {
		auto value = std::getenv(name);
		hash.Update(std::string_view(value ? value : ""));
		hash.Update(std::string_view("\n"));
	}
#else
	char host[256] = {};
	gethostname(host, sizeof host - 1);
	hash.Update(std::string_view(host));
	hash.Update("\n" + std::to_string(getuid()) + "\n");
	auto home = std::getenv("HOME");
	hash.Update(std::string_view(home ? home : ""));
#endif
	return hash.HexDigest();
}
}
