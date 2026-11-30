// SPDX-License-Identifier: ISC
#include "workbench_release.h"

#include <libaegisub/json.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace workbench::release {
namespace {
bool Digits(std::string_view text) {
	return !text.empty() && text.size() <= 9 && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c); })
	       && (text.size() == 1 || text.front() != '0');
}
int64_t Number(std::string_view text) {
	int64_t value = 0;
	std::from_chars(text.data(), text.data() + text.size(), value);
	return value;
}
// Seconds of a "YYYY-MM-DDTHH:MM:SSZ" time, or 0.
int64_t IsoTime(std::string const& text) {
	std::tm parts{};
	std::istringstream in(text);
	in >> std::get_time(&parts, "%Y-%m-%dT%H:%M:%SZ");
	if (in.fail()) return 0;
#ifdef _WIN32
	return static_cast<int64_t>(_mkgmtime(&parts));
#else
	return static_cast<int64_t>(timegm(&parts));
#endif
}
Result Fail(std::string detail, int64_t retry_after = 0) {
	Result result;
	result.detail = std::move(detail);
	result.retry_after = retry_after;
	return result;
}
std::string Header(Answer const& answer, char const* name) {
	auto it = answer.headers.find(name);
	return it == answer.headers.end() ? std::string() : it->second;
}

Result Read(std::string const& body, std::optional<Version> const& local) {
	json::UnknownElement document;
	try {
		std::istringstream input(body);
		document = agi::json_util::parse(input);
	}
	catch (...) { return Fail("The answer was not the release record expected."); }
	json::Object const* object = nullptr;
	try { object = &static_cast<json::Object const&>(document); }
	catch (...) { return Fail("The answer was not the release record expected."); }
	// A field of another type than expected counts as missing.
	auto text = [&](char const* key) -> std::optional<std::string> {
		auto it = object->find(key);
		if (it == object->end()) return std::nullopt;
		try { return static_cast<json::String const&>(it->second); }
		catch (...) { return std::nullopt; }
	};
	auto flag = [&](char const* key) -> std::optional<bool> {
		auto it = object->find(key);
		if (it == object->end()) return std::nullopt;
		try { return static_cast<json::Boolean const&>(it->second); }
		catch (...) { return std::nullopt; }
	};
	auto tag = text("tag_name"), page = text("html_url");
	auto draft = flag("draft"), prerelease = flag("prerelease");
	if (!tag || !page || !draft || !prerelease) return Fail("The release record lacks its tag, page or state.");
	// Only a published release of this project, at its own page, is one.
	if (*draft || *prerelease) return Fail("The latest release the site named is a draft or a prerelease.");
	auto version = ParseTag(*tag);
	if (!version) return Fail("The latest release is tagged " + *tag + ", which is not an Aegisub Workbench release.");
	if (!version->prerelease.empty()) return Fail("The latest release is tagged as a prerelease.");
	if (*page != std::string(page_prefix) + *tag) return Fail("The release page is not this project's.");
	Result result;
	result.release.tag = *tag;
	result.release.page = *page;
	result.release.version = *version;
	result.release.name = text("name").value_or(*tag);
	result.release.notes = text("body").value_or("");
	result.release.published_at = IsoTime(text("published_at").value_or(""));
	if (!local) result.outcome = Outcome::Development;
	else {
		auto order = Compare(*version, *local);
		result.outcome = order > 0 ? Outcome::Newer : order == 0 ? Outcome::Same : Outcome::LocalNewer;
	}
	return result;
}
}

Result InterpretList(Answer const& answer) {
	if (answer.status != 200) {
		if (answer.status == 0) return Fail(answer.error.empty() ? "No answer came." : answer.error);
		return Fail("Could not confirm whether a release is published (HTTP " + std::to_string(answer.status) + ").");
	}
	json::UnknownElement document;
	try {
		std::istringstream input(answer.body);
		document = agi::json_util::parse(input);
	}
	catch (...) { return Fail("The release list was not what was expected."); }
	json::Array const* list = nullptr;
	try { list = &static_cast<json::Array const&>(document); }
	catch (...) { return Fail("The release list was not what was expected."); }
	// A full page may have more after it; only a shorter one is the whole list
	if (list->size() >= 100) return Fail("Could not confirm whether a release is published.");
	for (auto const& entry : *list) {
		try {
			auto const& object = static_cast<json::Object const&>(entry);
			auto draft = object.find("draft"), prerelease = object.find("prerelease"), tag = object.find("tag_name");
			if (draft == object.end() || prerelease == object.end() || tag == object.end())
				return Fail("The release list was not what was expected.");
			if (static_cast<json::Boolean const&>(draft->second) || static_cast<json::Boolean const&>(prerelease->second)) continue;
			auto version = ParseTag(static_cast<json::String const&>(tag->second));
			if (version && version->prerelease.empty())
				return Fail("A release is published, but the latest one could not be read.");
		}
		catch (...) { return Fail("The release list was not what was expected."); }
	}
	Result result;
	result.outcome = Outcome::NoRelease;
	return result;
}

std::string Version::text() const {
	auto result = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
	if (!prerelease.empty()) result += "-" + prerelease;
	return result;
}

std::optional<Version> ParseVersion(std::string_view text) {
	if (auto plus = text.find('+'); plus != std::string_view::npos) text = text.substr(0, plus);
	Version version;
	if (auto dash = text.find('-'); dash != std::string_view::npos) {
		version.prerelease = std::string(text.substr(dash + 1));
		text = text.substr(0, dash);
		if (version.prerelease.empty()) return std::nullopt;
		for (unsigned char c : version.prerelease)
			if (!std::isalnum(c) && c != '.' && c != '-') return std::nullopt;
	}
	std::string_view parts[3];
	for (int i = 0; i < 3; ++i) {
		auto dot = text.find('.');
		if ((i < 2) == (dot == std::string_view::npos)) return std::nullopt;
		parts[i] = text.substr(0, dot);
		text = dot == std::string_view::npos ? std::string_view() : text.substr(dot + 1);
		if (!Digits(parts[i])) return std::nullopt;
	}
	version.major = Number(parts[0]);
	version.minor = Number(parts[1]);
	version.patch = Number(parts[2]);
	return version;
}

std::optional<Version> ParseTag(std::string_view tag) {
	if (!tag.starts_with(tag_prefix)) return std::nullopt;
	return ParseVersion(tag.substr(std::string_view(tag_prefix).size()));
}

int Compare(Version const& a, Version const& b) {
	for (auto [x, y] : {std::pair{a.major, b.major}, std::pair{a.minor, b.minor}, std::pair{a.patch, b.patch}})
		if (x != y) return x < y ? -1 : 1;
	if (a.prerelease == b.prerelease) return 0;
	if (a.prerelease.empty()) return 1;
	if (b.prerelease.empty()) return -1;
	// Dot-separated identifiers: numbers by value and below words, words by text, fewer before more.
	std::string_view x(a.prerelease), y(b.prerelease);
	while (!x.empty() && !y.empty()) {
		auto cut = [](std::string_view& s) {
			auto dot = s.find('.');
			auto part = s.substr(0, dot);
			s = dot == std::string_view::npos ? std::string_view() : s.substr(dot + 1);
			return part;
		};
		auto p = cut(x), q = cut(y);
		bool pn = Digits(p) || p == "0", qn = Digits(q) || q == "0";
		if (pn && qn) {
			auto m = Number(p), n = Number(q);
			if (m != n) return m < n ? -1 : 1;
		}
		else if (pn != qn) return pn ? -1 : 1;
		else if (p != q) return p < q ? -1 : 1;
	}
	if (x.empty() && y.empty()) return 0;
	return x.empty() ? -1 : 1;
}

Result Interpret(Answer const& answer, std::optional<Version> const& local, std::optional<Cache> const& cache, int64_t now) {
	if (answer.status == 0) return Fail(answer.error.empty() ? "No answer came." : answer.error);
	if (answer.status == 304) {
		if (!cache || cache->body.empty()) return Fail("The site said nothing changed, but no earlier answer is kept.");
		auto result = Read(cache->body, local);
		if (result.outcome != Outcome::Failed) result.cache = cache;
		return result;
	}
	if (answer.status == 404) {
		// Not proof of no release on its own: the repository may be unavailable
		auto result = Fail("The latest release was not found.");
		result.check_list = true;
		return result;
	}
	if (answer.status == 403 || answer.status == 429) {
		// The site's own word on when to ask again: Retry-After, or the end of the rate limit window.
		int64_t wait = 0;
		auto retry = Header(answer, "retry-after");
		if (Digits(retry)) wait = Number(retry);
		else if (Header(answer, "x-ratelimit-remaining") == "0") {
			auto reset = Header(answer, "x-ratelimit-reset");
			bool number = !reset.empty() && reset.size() <= 12
			              && std::all_of(reset.begin(), reset.end(), [](unsigned char c) { return std::isdigit(c); });
			if (number) wait = std::max<int64_t>(0, Number(reset) - now);
		}
		if (answer.status == 403 && !wait && Header(answer, "x-ratelimit-remaining") != "0")
			return Fail("The site refused the request (HTTP 403).");
		return Fail("The site asked to wait before checking again (HTTP " + std::to_string(answer.status) + ").",
		            std::clamp<int64_t>(wait, 60, 24 * 3600));
	}
	if (answer.status != 200) return Fail("The site answered HTTP " + std::to_string(answer.status) + ".");
	auto result = Read(answer.body, local);
	if (result.outcome != Outcome::Failed) {
		auto etag = Header(answer, "etag");
		if (!etag.empty()) result.cache = Cache{etag, answer.body, now};
	}
	return result;
}
}
