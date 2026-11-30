// SPDX-License-Identifier: ISC
#include "workbench_web.h"
#include "speech_transcribe.h"

#ifdef WITH_CURL
#include <curl/curl.h>

#include <memory>

namespace {
using namespace workbench;
constexpr size_t max_body = 2 * 1024 * 1024;

struct Collect {
	std::string body;
	std::stop_token stop;
};
size_t Write(char* data, size_t size, size_t count, void* user) {
	auto* collect = static_cast<Collect*>(user);
	auto bytes = size * count;
	if (collect->body.size() + bytes > max_body) return 0;
	collect->body.append(data, bytes);
	return bytes;
}
int Progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
	return static_cast<Collect*>(user)->stop.stop_requested() ? 1 : 0;
}

WebResponse Fetch(WebRequest const& request, std::stop_token stop) {
	WebResponse response;
	std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
	if (!curl) { response.error = "Cannot start a connection"; return response; }
	char error[CURL_ERROR_SIZE] = {};
	auto c = curl.get();
	transcribe::PrepareRequest(c, request.url, error);
	Collect collect{{}, stop};
	// Never follow a redirect: the cookies are for this host alone, and a redirect is itself the answer.
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, Write);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &collect);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, Progress);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &collect);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	// A browser's user agent: some sites answer differently to others.
	curl_easy_setopt(c, CURLOPT_USERAGENT, "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0");
	if (!request.cookie_header.empty()) curl_easy_setopt(c, CURLOPT_COOKIE, request.cookie_header.c_str());
	curl_slist* headers = nullptr;
	for (auto const& [name, value] : request.headers) headers = curl_slist_append(headers, (name + ": " + value).c_str());
	std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> header_list(headers, &curl_slist_free_all);
	if (headers) curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
	auto result = curl_easy_perform(c);
	if (result != CURLE_OK) {
		response.error = *error ? error : curl_easy_strerror(result);
		return response;
	}
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &response.status);
	char* location = nullptr;
	if (curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location) response.location = location;
	response.body = std::move(collect.body);
	return response;
}
}

workbench::WebFetch WorkbenchWebFetch() { return Fetch; }
#else
workbench::WebFetch WorkbenchWebFetch() { return {}; }
#endif
