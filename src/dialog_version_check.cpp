// Copyright (c) 2007, Rodrigo Braz Monteiro
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

#ifdef WITH_UPDATE_CHECKER

#include "compat.h"
#include "flat_controls.h"
#include "flat_dialog.h"
#include "format.h"
#include "options.h"
#include "theme.h"
#include "version.h"

#include "workbench_release.h"

#include <libaegisub/dispatch.h>
#include <libaegisub/exception.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <curl/curl.h>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <wx/datetime.h>
#include <wx/dialog.h>
#include <wx/event.h>
#include <wx/hyperlink.h>
#include <wx/intl.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/string.h>
#include <wx/textctrl.h>

namespace {
namespace release = workbench::release;
std::mutex VersionCheckLock;

class VersionCheckerResultDialog final : public wxDialog {
	void OnRemindMeLater(wxCommandEvent &evt);
	void OnClose(wxCloseEvent &evt);

	FlatCheck *automatic_check_checkbox;

public:
	VersionCheckerResultDialog(wxString const& main_text, std::optional<release::Release> const& found, bool newer);

	bool ShouldPreventAppExit() const override { return false; }
};

VersionCheckerResultDialog::VersionCheckerResultDialog(wxString const& main_text, std::optional<release::Release> const& found, bool newer)
: wxDialog(nullptr, -1, _("Version Checker"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE, "version-checker")
{
	theme::UseSurface(this);
	const int controls_width = FromDIP(500);
	int gap = FromDIP(10), row = FromDIP(6);

	wxSizer *main_sizer = new wxBoxSizer(wxVERTICAL);

	wxStaticText *text = new wxStaticText(this, -1, main_text, wxDefaultPosition, wxDefaultSize, 0, "version-checker-text");
	text->Wrap(controls_width);
	main_sizer->Add(text, wxSizerFlags().Expand());

	// The release under its name, its notes, and its page, where the user gets it; nothing is downloaded here
	if (!found) {
		auto link = new wxHyperlinkCtrl(this, -1, _("Open the Aegisub Workbench releases page"), release::releases_page);
		link->SetName("version-checker-page");
		main_sizer->Add(link, wxSizerFlags().Left().Border(wxTOP, row));
	}
	if (found) {
		main_sizer->Add(flat::SectionTitle(this, to_wx(found->name)), wxSizerFlags().Expand().Border(wxTOP, gap));
		if (found->published_at > 0) {
			auto when = wxDateTime(static_cast<time_t>(found->published_at)).FormatDate();
			main_sizer->Add(new wxStaticText(this, -1, fmt_tl("Published %s", when)), wxSizerFlags().Border(wxTOP, row));
		}
		if (!found->notes.empty()) {
			wxTextCtrl *notes = new wxTextCtrl(this, -1, to_wx(found->notes), wxDefaultPosition, wxSize(controls_width, FromDIP(140)),
			                                   wxTE_MULTILINE | wxTE_READONLY | wxBORDER_NONE);
			notes->SetBackgroundColour(flat::Colours(this).surface);
			notes->SetForegroundColour(flat::Colours(this).text);
			main_sizer->Add(notes, wxSizerFlags().Expand().Border(wxTOP, row));
		}
		auto link = new wxHyperlinkCtrl(this, -1, _("Open the release page"), to_wx(found->page));
		link->SetName("version-checker-page");
		main_sizer->Add(link, wxSizerFlags().Left().Border(wxTOP, row));
		if (newer) {
			auto how = new wxStaticText(this, -1, _("Download the installer or the portable package from the release page and "
				"check it against the SHA-256 listed there. Back up your settings first; installing over this version keeps "
				"them. Aegisub never downloads or installs updates by itself."));
			how->Wrap(controls_width);
			main_sizer->Add(how, wxSizerFlags().Expand().Border(wxTOP, row));
		}
	}

	automatic_check_checkbox = new FlatCheck(this, _("&Check for updates at startup, at most once a day"));
	automatic_check_checkbox->SetValue(OPT_GET("App/Auto/Check For Updates")->GetBool());
	main_sizer->Add(automatic_check_checkbox, wxSizerFlags().Border(wxTOP, gap));

	// Close, and with an update to remind of it in a week
	auto buttons = new flat::DialogButtons(this, wxOK);
	buttons->Get(wxID_OK)->SetLabel(_("&Close"));
	if (newer)
		buttons->AddRight(_("Remind me again in a &week"), wxID_NO);
	SetEscapeId(wxID_OK);
	main_sizer->Add(buttons, wxSizerFlags().Expand().Border(wxTOP, gap));

	wxSizer *outer_sizer = new wxBoxSizer(wxVERTICAL);
	outer_sizer->Add(main_sizer, wxSizerFlags().Expand().Border(wxALL, gap));

	SetSizerAndFit(outer_sizer);
	Centre();
	Show();

	Bind(wxEVT_BUTTON, std::bind(&VersionCheckerResultDialog::Close, this, false), wxID_OK);
	Bind(wxEVT_BUTTON, &VersionCheckerResultDialog::OnRemindMeLater, this, wxID_NO);
	Bind(wxEVT_CLOSE_WINDOW, &VersionCheckerResultDialog::OnClose, this);
}

void VersionCheckerResultDialog::OnRemindMeLater(wxCommandEvent &) {
	// In one week
	time_t new_next_check_time = time(nullptr) + 7*24*60*60;
	OPT_SET("Version/Next Check")->SetInt(new_next_check_time);

	Close();
}

void VersionCheckerResultDialog::OnClose(wxCloseEvent &) {
	OPT_SET("App/Auto/Check For Updates")->SetBool(automatic_check_checkbox->GetValue());
	Destroy();
}

size_t WriteBody(char *contents, size_t size, size_t nmemb, std::string *s) {
	// A release record is small; anything far larger is not one
	if (s->size() + size * nmemb > 4 * 1024 * 1024) return 0;
	s->append(contents, size * nmemb);
	return size * nmemb;
}

size_t WriteHeader(char *contents, size_t size, size_t nmemb, std::map<std::string, std::string> *headers) {
	std::string line(contents, size * nmemb);
	auto colon = line.find(':');
	if (colon != std::string::npos) {
		auto name = line.substr(0, colon);
		std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		auto value = line.substr(colon + 1);
		auto first = value.find_first_not_of(" \t"), last = value.find_last_not_of(" \t\r\n");
		(*headers)[name] = first == std::string::npos ? std::string() : value.substr(first, last - first + 1);
	}
	else if (line.starts_with("HTTP/")) headers->clear(); // a new response's headers
	return size * nmemb;
}

// One GET of the fixed address: no redirects, so the answer can only come from the API host
release::Answer Fetch(std::optional<release::Cache> const& cache, char const* url = release::latest_url) {
	release::Answer answer;
	CURL *curl = curl_easy_init();
	if (!curl) {
		answer.error = from_wx(_("Curl could not be initialized."));
		return answer;
	}
	char error[CURL_ERROR_SIZE] = {};
	curl_slist *headers = nullptr;
	headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
	headers = curl_slist_append(headers, "X-GitHub-Api-Version: 2022-11-28");
	if (cache && !cache->etag.empty())
		headers = curl_slist_append(headers, ("If-None-Match: " + cache->etag).c_str());
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, (std::string("Aegisub-Workbench/") + WORKBENCH_VERSION).c_str());
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteBody);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &answer.body);
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, WriteHeader);
	curl_easy_setopt(curl, CURLOPT_HEADERDATA, &answer.headers);
	auto code = curl_easy_perform(curl);
	if (code == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &answer.status);
	else answer.error = *error ? error : curl_easy_strerror(code);
	curl_easy_cleanup(curl);
	curl_slist_free_all(headers);
	return answer;
}

std::optional<release::Cache> LoadCache() {
	release::Cache cache{OPT_GET("Version/Release ETag")->GetString(), OPT_GET("Version/Release Answer")->GetString(),
	                     OPT_GET("Version/Release Checked")->GetInt()};
	if (cache.etag.empty() || cache.body.empty()) return std::nullopt;
	return cache;
}

std::optional<release::Version> LocalVersion() {
	if (!GetIsTaggedRelease()) return std::nullopt;
	return release::ParseVersion(GetVersionNumber());
}

wxString Describe(release::Result const& result) {
	auto local = LocalVersion();
	auto remote = to_wx(result.release.version.text());
	switch (result.outcome) {
		case release::Outcome::Newer:
			return fmt_tl("Aegisub Workbench %s is available. This is %s.", remote, local->text());
		case release::Outcome::Same:
			return fmt_tl("This is the latest release of Aegisub Workbench, %s.", remote);
		case release::Outcome::LocalNewer:
			return fmt_tl("This build, %s, is newer than the latest release, %s.", local->text(), remote);
		case release::Outcome::Development:
			return fmt_tl("This is a development build (%s), so it cannot be compared with a release. The latest release is %s.",
			              GetAegisubShortVersionString(), remote);
		case release::Outcome::NoRelease:
			return _("This project has not published a release of Aegisub Workbench yet, so there is nothing to compare with.");
		case release::Outcome::Failed:
			break;
	}
	return fmt_tl("Could not check for updates: %s\n\nThis does not mean you have the latest version.", result.detail);
}

void DoCheck(bool interactive) {
	auto local = LocalVersion();
	auto cache = LoadCache();
	auto ask = [&] {
		auto result = release::Interpret(Fetch(cache), local, cache, time(nullptr));
		if (result.check_list) result = release::InterpretList(Fetch(std::nullopt, release::list_url));
		return result;
	};
	auto result = ask();
	// Asked to wait a little: once more after the wait, when the user is waiting for the answer
	if (interactive && result.outcome == release::Outcome::Failed && result.retry_after > 0 && result.retry_after <= 60) {
		std::this_thread::sleep_for(std::chrono::seconds(result.retry_after));
		result = ask();
	}

	agi::dispatch::Main().Async([=]{
		if (result.cache) {
			OPT_SET("Version/Release ETag")->SetString(result.cache->etag);
			OPT_SET("Version/Release Answer")->SetString(result.cache->body);
			OPT_SET("Version/Release Checked")->SetInt(result.cache->fetched_at);
		}
		// At most once a day, or later when the site asked to wait longer
		time_t next = time(nullptr) + std::max<int64_t>(24 * 60 * 60, result.retry_after);
		if (OPT_GET("Version/Next Check")->GetInt() < next)
			OPT_SET("Version/Next Check")->SetInt(next);

		bool newer = result.outcome == release::Outcome::Newer;
		if (!interactive && !newer) return;
		std::optional<release::Release> found;
		if (result.outcome != release::Outcome::Failed && result.outcome != release::Outcome::NoRelease) found = result.release;
		new VersionCheckerResultDialog(Describe(result), found, newer);
	});
}
}

void PerformVersionCheck(bool interactive) {
	agi::dispatch::Background().Async([=]{
		if (!interactive) {
			// Automatic checking enabled?
			if (!OPT_GET("App/Auto/Check For Updates")->GetBool())
				return;

			// Is it actually time for a check?
			time_t next_check = OPT_GET("Version/Next Check")->GetInt();
			if (next_check > time(nullptr))
				return;
		}

		if (!VersionCheckLock.try_lock()) return;
		try {
			DoCheck(interactive);
		}
		catch (...) {
			if (interactive) agi::dispatch::Main().Async([]{
				new VersionCheckerResultDialog(_("An unknown error occurred while checking for updates."), std::nullopt, false);
			});
		}
		VersionCheckLock.unlock();
	});
}

#endif
