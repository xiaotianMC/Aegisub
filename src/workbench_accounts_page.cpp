// SPDX-License-Identifier: ISC
#include "workbench_accounts_page.h"
#include "workbench_ui.h"
namespace ui = workbench::ui;
#include "workbench_browser.h"
#include "workbench_download.h"
#include "workbench_web.h"
#include "workbench_keychain.h"
#include "workbench_tool_settings.h"
#include "compat.h"

#include <libaegisub/exception.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choicdlg.h>
#include <wx/choice.h>
#include <wx/datetime.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/richmsgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/utils.h>
#include <wx/wrapsizer.h>

#include <chrono>
#include <fstream>
#include <future>
#include <iterator>

namespace {
using namespace workbench;

int64_t Seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

wxString StateLabel(Account const& account) {
	if (!account.has_credential) return _("No authorization");
	switch (account.state) {
	case AccountState::Unknown: return _("Not checked");
	case AccountState::Validated: return _("Signed in");
	case AccountState::Expired: return _("Expired");
	case AccountState::Revoked: return _("Cleared");
	case AccountState::NeedsReauth: return _("Needs authorization again");
	}
	return {};
}

wxString ProblemText(BrowserProblem problem) {
	switch (problem) {
	case BrowserProblem::None: return {};
	case BrowserProblem::MissingTool: return _("yt-dlp is needed to read a browser. Choose it under Download Tools, or import a cookie file instead.");
	case BrowserProblem::NoProfile: return _("No cookies were found in this browser profile or container. Check that you chose the profile you signed in with.");
	case BrowserProblem::InUse: return _("The browser keeps its cookie database locked. Close the browser yourself and read again, or import a cookie file.");
	case BrowserProblem::Decryption: return _("The browser's cookies could not be decrypted. Newer Chrome and Edge on Windows protect them; use Firefox or import a cookie file.");
	case BrowserProblem::Partial: return _("Some cookies could not be decrypted, so the site's sign-in may be incomplete. Nothing was kept. Read again, use another browser or import a cookie file.");
	case BrowserProblem::NoSiteCookies: return _("This profile has no cookies for the site. Sign in to the site in this browser profile first.");
	case BrowserProblem::Failed: return _("Reading the browser failed.");
	case BrowserProblem::Cancelled: return _("Reading the browser was cancelled.");
	}
	return {};
}

class Accounts final : public wxDialog {
	Path database;
	Index index;
	SecretKeeper keeper;
	ui::List* list;
	wxStaticText *cleanup, *status;
	ui::Button* retry;
	std::vector<Account> rows;

	template<class Action> void Run(Action action) {
		status->SetLabelText({});
		try { action(); }
		catch (agi::Exception const& e) { Say(to_wx(e.GetMessage())); }
		catch (std::exception const& e) { Say(to_wx(std::string(e.what()))); }
	}
	void Say(wxString const& text) {
		status->SetLabelText(text);
		status->Wrap(FromDIP(640));
		Layout();
	}
	Account const* Selected() const {
		auto item = list->GetFirstSelected();
		return item >= 0 && static_cast<size_t>(item) < rows.size() ? &rows[item] : nullptr;
	}
	void Reload(std::string const& keep = {}) {
		auto selected = keep.empty() && Selected() ? Selected()->id : keep;
		rows = index.Accounts();
		list->DeleteAllItems();
		bool pending = false;
		for (size_t i = 0; i < rows.size(); ++i) {
			auto const& a = rows[i];
			auto site = FindSite(a.site);
			auto item = list->InsertItem(static_cast<long>(i), site ? to_wx(site->name) : to_wx(a.site));
			list->SetItem(item, 1, to_wx(a.name));
			list->SetItem(item, 2, !a.has_credential ? wxString() : a.source == AuthSource::Browser ? to_wx(a.browser) : _("Cookie file"));
			list->SetItem(item, 3, !a.has_credential ? wxString() : a.persistence == Persistence::Remembered ? _("Remembered") : _("This session"));
			list->SetItem(item, 4, StateLabel(a));
			list->SetItem(item, 5, a.checked_at ? wxDateTime(static_cast<time_t>(a.checked_at)).FormatISOCombined(' ') : wxString());
			wxString covers;
			if (a.has_credential) {
				std::string domains;
				for (auto const& d : a.scope.domains) domains += (domains.empty() ? "" : ", ") + d;
				covers = wxString::Format(_("%zu cookies: %s"), a.scope.kept, to_wx(domains));
				if (!a.scope.login_cookie) covers += " " + _("(no sign-in cookie)");
			}
			list->SetItem(item, 6, covers);
			if (a.id == selected) list->Select(item);
			pending |= a.cleanup_pending;
		}
		cleanup->Show(pending);
		retry->Show(pending);
		Layout();
	}
	std::optional<SitePolicy> ChooseSite() {
		wxArrayString names;
		for (auto const& site : Sites()) names.Add(to_wx(site.name));
		ui::SingleChoiceDialog choose(this, _("Which site is the account for?"), _("New Account"), names);
		choose.SetName("workbench-account-site");
		if (choose.ShowModal() != wxID_OK) return {};
		return Sites()[choose.GetSelection()];
	}
	void Create() {
		auto site = ChooseSite();
		if (!site) return;
		ui::TextEntryDialog name(this, _("A name to tell this account apart, such as the account's user name"), _("New Account"),
		                       wxString::Format(_("My %s account"), to_wx(site->name)));
		if (name.ShowModal() != wxID_OK) return;
		auto account = index.CreateAccount(site->id, from_wx(name.GetValue()));
		Reload(account.id);
		Say(_("Account added. Import a cookie file or read a browser profile to authorize it."));
	}
	void Rename() {
		auto a = Selected();
		if (!a) return;
		ui::TextEntryDialog name(this, _("Account name"), _("Rename Account"), to_wx(a->name));
		if (name.ShowModal() != wxID_OK) return;
		auto id = a->id;
		index.RenameAccount(id, from_wx(name.GetValue()));
		Reload(id);
	}
	// "Remembered" or "this session only"; remembered is preselected.
	std::optional<Persistence> AskPersistence() {
		wxArrayString choices;
		choices.Add(_("Remember in the system keychain"));
		choices.Add(_("Use for this session only"));
		ui::SingleChoiceDialog ask(this, _("How should this authorization be kept? A remembered one stays in the system keychain until you "
		                                 "clear it; a session one is forgotten when Aegisub closes."), _("Keep Authorization"), choices);
		ask.SetName("workbench-account-persistence");
		ask.SetSelection(0);
		if (ask.ShowModal() != wxID_OK) return {};
		return ask.GetSelection() == 0 ? Persistence::Remembered : Persistence::Session;
	}
	// Stores the cookies; when the keychain refuses a remembered credential the user may keep it for the session.
	void Store(std::string const& id, std::vector<Cookie> const& cookies, AuthSource source, std::string const& browser) {
		auto persistence = AskPersistence();
		if (!persistence) return;
		try {
			index.StoreCredential(id, cookies, source, *persistence, browser, keeper);
		}
		catch (std::exception const& e) {
			if (*persistence != Persistence::Remembered) throw;
			wxMessageDialog ask(this, _("The authorization could not be saved in the system keychain, so it was not remembered."),
			                    _("Keep Authorization"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
			ask.SetExtendedMessage(to_wx(std::string(e.what())) + "\n\n" + _("Use it for this session only instead?"));
			ask.SetYesNoLabels(_("Use for This Session"), wxID_CANCEL);
			if (ask.ShowModal() != wxID_YES) { Reload(id); return; }
			index.StoreCredential(id, cookies, source, Persistence::Session, browser, keeper);
		}
		Reload(id);
		auto account = index.GetAccount(id);
		Say(account.scope.login_cookie
		    ? _("Authorization saved. It is checked with the site before the first download that uses it.")
		    : _("Authorization saved, but it has no sign-in cookie of the site. Sign in to the site and authorize again if downloads need the account."));
	}
	void ImportFile() {
		auto a = Selected();
		if (!a) { Say(_("Choose an account first.")); return; }
		auto id = a->id;
		auto site = *FindSite(a->site);
		wxFileDialog picker(this, _("Import Cookie File"), {}, {}, _("Cookie files") + " (*.txt)|*.txt|" + _("All files") + "|*",
		                    wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		picker.SetName("workbench-account-import");
		if (picker.ShowModal() != wxID_OK) return;
		auto path = Path(from_wx(picker.GetPath()));
		// The file is only read; it is never changed, moved or handed to a tool.
		std::string text;
		{
			std::ifstream in(path.c_str(), std::ios::binary);
			if (!in) throw std::runtime_error("Cannot read " + path.string());
			in.seekg(0, std::ios::end);
			if (in.tellg() > static_cast<std::streamoff>(max_cookie_file)) throw CookieFormatError("The cookie file is larger than 4 MB.");
			in.seekg(0);
			text.assign(std::istreambuf_iterator<char>(in), {});
		}
		index.MarkSensitiveFile(path);
		auto all = ParseCookieFile(text);
		std::fill(text.begin(), text.end(), '\0');
		CookieScope scope;
		auto cookies = FilterCookies(all, site, Seconds(), &scope);
		if (cookies.empty()) {
			Say(wxString::Format(_("The file has no current cookies for %s (%zu for other sites, %zu expired)."), to_wx(site.name),
			                     scope.dropped, scope.expired));
			return;
		}
		Store(id, cookies, AuthSource::File, {});
	}
	bool AskConsent(BrowserSource const& source, SitePolicy const& site) {
		std::string id(BrowserId(source.browser));
		if (index.BrowserConsent(id, source.profile, source.container)) return true;
		wxRichMessageDialog ask(this, wxString::Format(_("yt-dlp will read the cookies of every site in the profile %s."),
		                                               to_wx(BrowserLabel(source))),
		                        _("Read Browser Cookies"), wxYES_NO | wxCANCEL | wxICON_QUESTION);
		ask.SetExtendedMessage(wxString::Format(_("Only the cookies of %s are kept. The read happens without network access in a private "
			"temporary folder, and the cookies of other sites are deleted as soon as it ends. If you do not want the whole profile read, "
			"import a cookie file of the site instead."), to_wx(site.name)));
		ask.SetYesNoCancelLabels(_("Read Cookies"), _("Import a File Instead"), wxID_CANCEL);
		ask.ShowCheckBox(_("Do not ask again for this browser profile"));
		auto answer = ask.ShowModal();
		if (answer == wxID_NO) { ImportFile(); return false; }
		if (answer != wxID_YES) return false;
		if (ask.IsCheckBoxChecked()) index.RememberBrowserConsent(id, source.profile, source.container);
		return true;
	}
	std::optional<BrowserSource> ChooseBrowser(SitePolicy const& site);
	void ReadBrowser() {
		auto a = Selected();
		if (!a) { Say(_("Choose an account first.")); return; }
		auto id = a->id;
		auto site = *FindSite(a->site);
		auto source = ChooseBrowser(site);
		if (!source) return;
		BrowserSpec(*source);
		if (!AskConsent(*source, site)) return;
		auto tool = CheckTool(Tool::YtDlp, WorkbenchChosenTools()[Tool::YtDlp]);
		auto area = PrivateArea(database);
		Say(_("Reading the browser profile…"));
		std::stop_source stop;
		auto running = std::async(std::launch::async, [=, st = stop.get_token()] {
			return ReadBrowserCookies(tool, *source, site, area, Seconds(), st);
		});
		{
			wxWindowDisabler disable;
			while (running.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) wxYield();
		}
		auto read = running.get();
		if (read.problem != BrowserProblem::None) {
			auto text = ProblemText(read.problem);
			if (!read.detail.empty()) text += "\n" + to_wx(read.detail);
			if (read.cleanup_failed) text += "\n" + _("The temporary export could not be removed yet; it is removed at the next start.");
			Say(text);
			wxMessageDialog failed(this, ProblemText(read.problem), _("Read Browser Cookies"), wxOK | wxICON_WARNING);
			if (!read.detail.empty()) failed.SetExtendedMessage(to_wx(read.detail));
			failed.ShowModal();
			return;
		}
		Store(id, read.cookies, AuthSource::Browser, BrowserLabel(*source));
		for (auto& c : read.cookies) std::fill(c.value.begin(), c.value.end(), '\0');
	}
	void Clear() {
		auto a = Selected();
		if (!a || !a->has_credential) return;
		auto id = a->id;
		auto tasks = index.AccountTasks(id);
		wxMessageDialog ask(this, wxString::Format(_("Clear the authorization of %s?"), to_wx(a->name)), _("Clear Authorization"),
		                    wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
		wxString details = _("The saved cookies are deleted from this computer at once. This does not sign the account out on the site.");
		if (!tasks.empty()) {
			details += "\n\n" + wxString::Format(_("%zu unfinished tasks use this account and will wait for a new authorization:"), tasks.size());
			for (size_t i = 0; i < tasks.size() && i < 10; ++i) details += "\n• " + to_wx(tasks[i].second);
		}
		ask.SetExtendedMessage(details);
		ask.SetYesNoLabels(_("Clear"), wxID_CANCEL);
		if (ask.ShowModal() != wxID_YES) return;
		bool removed = index.ClearCredential(id, keeper);
		Reload(id);
		Say(removed ? _("Authorization cleared.")
		            : _("Authorization cleared and no longer used, but removing it from the keychain failed. Use Retry Cleanup."));
	}
	void Remove() {
		auto a = Selected();
		if (!a) return;
		auto id = a->id;
		wxMessageDialog ask(this, wxString::Format(_("Delete the account %s?"), to_wx(a->name)), _("Delete Account"),
		                    wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
		ask.SetExtendedMessage(_("Its authorization is cleared too. Tasks that use the account must be finished or cancelled first."));
		ask.SetYesNoLabels(_("Delete"), wxID_CANCEL);
		if (ask.ShowModal() != wxID_YES) return;
		index.RemoveAccount(id, keeper);
		Reload();
		Say(_("Account deleted."));
	}
	// Asks the site whether the authorization is signed in, and records the answer.
	void CheckSite() {
		auto a = Selected();
		if (!a || !a->has_credential) { Say(_("Choose an authorized account first.")); return; }
		auto id = a->id;
		auto fetch = WorkbenchWebFetch();
		Say(_("Checking with the site…"));
		auto running = std::async(std::launch::async, [this, id, fetch] {
			Index own(database);
			return CheckAccount(own, id, keeper, fetch);
		});
		{
			wxWindowDisabler disable;
			while (running.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) wxYield();
		}
		auto check = running.get();
		Reload(id);
		switch (check.result) {
		case SignIn::SignedIn: Say(_("The site confirms the sign-in.") + " " + to_wx(check.detail)); break;
		case SignIn::SignedOut: Say(_("The site says this authorization is not signed in. Authorize the account again.") + " " + to_wx(check.detail)); break;
		case SignIn::Unknown: Say(_("The sign-in could not be confirmed.") + " " + to_wx(check.detail)); break;
		}
	}
	void Permissions() {
		auto consents = index.BrowserConsents();
		if (consents.empty()) {
			wxMessageBox(_("Reading a browser asks first for every profile."), _("Browser Permissions"), wxOK | wxICON_INFORMATION, this);
			return;
		}
		wxArrayString labels;
		for (auto const& c : consents) {
			auto label = c.browser + " · " + c.profile.string();
			if (!c.container.empty()) label += " · " + c.container;
			labels.Add(to_wx(label));
		}
		ui::MultiChoiceDialog choose(this, _("These browser profiles are read without asking. Select those that should ask again."),
		                           _("Browser Permissions"), labels);
		choose.SetName("workbench-browser-permissions");
		if (choose.ShowModal() != wxID_OK) return;
		for (auto i : choose.GetSelections())
			index.RevokeBrowserConsent(consents[i].browser, consents[i].profile, consents[i].container);
		auto count = choose.GetSelections().size();
		Say(wxString::Format(wxPLURAL("%zu browser profile will ask again.", "%zu browser profiles will ask again.", count), count));
	}
public:
	Accounts(wxWindow* parent, Path const& db)
	: wxDialog(parent, wxID_ANY, _("Accounts"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
	, database(db), index(db), keeper(WorkbenchKeeper(db)) {
		SetName("workbench-accounts");
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto intro = new wxStaticText(this, wxID_ANY, _("Accounts let downloads use your sign-in on a site. Only the site's cookies are "
			"kept, never shown and never written in plain text."));
		intro->Wrap(FromDIP(640));
		layout->Add(intro, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		list = new ui::List(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(720, 220)), wxLC_REPORT | wxLC_SINGLE_SEL);
		list->SetName("workbench-account-list");
		for (auto const& [name, width] : {std::pair{_("Site"), 90}, {_("Name"), 140}, {_("Source"), 140}, {_("Kept"), 100},
		                                  {_("State"), 120}, {_("Checked"), 130}, {_("Covers"), 220}})
			list->AppendColumn(name, wxLIST_FORMAT_LEFT, FromDIP(width));
		layout->Add(list, wxSizerFlags(1).Expand().Border(wxLEFT | wxRIGHT, FromDIP(10)));
		cleanup = new wxStaticText(this, wxID_ANY, _("Removing an old or cleared authorization from the keychain failed. It is no longer "
			"used, and removing it is tried again."));
		cleanup->SetName("workbench-account-cleanup");
		cleanup->SetForegroundColour(*wxRED);
		cleanup->Wrap(FromDIP(640));
		layout->Add(cleanup, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxTOP, FromDIP(10)));
		auto row = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		auto button = [&](wxString const& label, char const* name, auto action) {
			auto b = new ui::Button(this, wxID_ANY, label);
			b->SetName(name);
			b->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) { Run([&] { (this->*action)(); }); });
			row->Add(b, wxSizerFlags().Border(wxRIGHT | wxTOP, FromDIP(4)));
			return b;
		};
		button(_("New Account…"), "workbench-account-new", &Accounts::Create);
		button(_("Rename…"), "workbench-account-rename", &Accounts::Rename);
		button(_("Import Cookie File…"), "workbench-account-import-file", &Accounts::ImportFile);
		button(_("Read from Browser…"), "workbench-account-read-browser", &Accounts::ReadBrowser);
		button(_("Check Sign-in"), "workbench-account-check", &Accounts::CheckSite);
		button(_("Clear Authorization…"), "workbench-account-clear", &Accounts::Clear);
		button(_("Delete…"), "workbench-account-delete", &Accounts::Remove);
		retry = new ui::Button(this, wxID_ANY, _("Retry Cleanup"));
		retry->SetName("workbench-account-retry-cleanup");
		retry->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
			Run([&] {
				auto left = index.RetryCredentialCleanup(keeper);
				Reload();
				Say(left ? wxString::Format(_("%lld authorizations still could not be removed."), static_cast<long long>(left))
				         : _("Old authorizations removed."));
			});
		});
		row->Add(retry, wxSizerFlags().Border(wxRIGHT | wxTOP, FromDIP(4)));
		button(_("Browser Permissions…"), "workbench-browser-permissions-button", &Accounts::Permissions);
		auto tools = new ui::Button(this, wxID_ANY, _("Download Tools…"));
		tools->SetName("workbench-account-tools");
		tools->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ShowWorkbenchTools(this); });
		row->Add(tools, wxSizerFlags().Border(wxRIGHT | wxTOP, FromDIP(4)));
		layout->Add(row, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(10)));
		status = new wxStaticText(this, wxID_ANY, {});
		status->SetName("workbench-account-status");
		layout->Add(status, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		auto close = new ui::Button(this, wxID_CANCEL, _("Close"));
		layout->Add(close, wxSizerFlags().Right().Border(wxALL, FromDIP(10)));
		SetSizerAndFit(layout);ui::Style(this);
		SetEscapeId(wxID_CANCEL);
		Run([this] {
			// Retrying old removals on opening keeps a pending cleanup from waiting for a click.
			index.RetryCredentialCleanup(keeper);
			Reload();
		});
		CenterOnParent();
	}
};

// Which browser, profile and, where they apply, container and keyring; opening the site's sign-in page is left to
// the user, who signs in there and then reads.
std::optional<BrowserSource> Accounts::ChooseBrowser(SitePolicy const& site) {
	wxDialog dialog(this, wxID_ANY, _("Read from Browser"));
	dialog.SetName("workbench-browser-source");
	auto layout = new wxBoxSizer(wxVERTICAL);
	auto steps = new wxStaticText(&dialog, wxID_ANY, wxString::Format(_("1. Open the %s sign-in page in the browser and profile below, "
		"and sign in there yourself.\n2. Choose that browser and profile here, then click Read Authorization."), to_wx(site.name)));
	steps->Wrap(dialog.FromDIP(480));
	layout->Add(steps, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	auto grid = new wxFlexGridSizer(2, dialog.FromDIP(6), dialog.FromDIP(8));
	grid->AddGrowableCol(1, 1);
	auto browser = new ui::Choice(&dialog, wxID_ANY);
	browser->SetName("workbench-browser-kind");
	for (auto b : Browsers()) browser->Append(to_wx(BrowserName(b)));
	browser->SetSelection(0);
	auto profile = new ui::Choice(&dialog, wxID_ANY);
	profile->SetName("workbench-browser-profile");
	auto other = new ui::Button(&dialog, wxID_ANY, _("Other Folder…"));
	other->SetName("workbench-browser-profile-folder");
	auto container = new ui::TextInput(&dialog, wxID_ANY);
	container->SetName("workbench-browser-container");
	container->SetHint(_("Firefox container name, if any"));
	auto keyring = new ui::Choice(&dialog, wxID_ANY);
	keyring->SetName("workbench-browser-keyring");
	keyring->Append(_("Default"));
	for (auto const& k : BrowserKeyrings()) keyring->Append(to_wx(k));
	keyring->SetSelection(0);
	std::vector<Path> profiles;
	auto fill = [&] {
		auto kind = Browsers()[browser->GetSelection()];
		profiles.clear();
		profile->Clear();
		for (auto const& p : FindBrowserProfiles(kind)) {
			profiles.push_back(p.path);
			profile->Append(to_wx(p.name) + "  —  " + to_wx(p.path));
		}
		if (!profiles.empty()) profile->SetSelection(0);
		container->Enable(kind == Browser::Firefox);
#ifdef __linux__
		keyring->Enable(kind != Browser::Firefox);
#else
		keyring->Disable();
#endif
	};
	browser->Bind(wxEVT_CHOICE, [&](wxCommandEvent&) { fill(); });
	other->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
		wxDirDialog picker(&dialog, _("Choose the browser profile folder"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		profiles.push_back(from_wx(picker.GetPath()));
		profile->Append(picker.GetPath());
		profile->SetSelection(profile->GetCount() - 1);
	});
	grid->Add(new wxStaticText(&dialog, wxID_ANY, _("Browser")), wxSizerFlags().CenterVertical());
	grid->Add(browser, wxSizerFlags().Expand());
	grid->Add(new wxStaticText(&dialog, wxID_ANY, _("Profile")), wxSizerFlags().CenterVertical());
	auto profile_row = new wxBoxSizer(wxHORIZONTAL);
	profile_row->Add(profile, wxSizerFlags(1).Expand());
	profile_row->Add(other, wxSizerFlags().Border(wxLEFT, dialog.FromDIP(4)));
	grid->Add(profile_row, wxSizerFlags().Expand());
	grid->Add(new wxStaticText(&dialog, wxID_ANY, _("Container")), wxSizerFlags().CenterVertical());
	grid->Add(container, wxSizerFlags().Expand());
	grid->Add(new wxStaticText(&dialog, wxID_ANY, _("Keyring")), wxSizerFlags().CenterVertical());
	grid->Add(keyring, wxSizerFlags().Expand());
	layout->Add(grid, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, dialog.FromDIP(10)));
	auto open = new ui::Button(&dialog, wxID_ANY, wxString::Format(_("Open %s Sign-in Page"), to_wx(site.name)));
	open->SetName("workbench-browser-open-login");
	open->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { wxLaunchDefaultBrowser(to_wx(site.login_url)); });
	layout->Add(open, wxSizerFlags().Border(wxALL, dialog.FromDIP(10)));
	auto note = new wxStaticText(&dialog, wxID_ANY, _("The sign-in page opens in your default browser. If that is not the browser chosen "
		"above, open the page there yourself. Aegisub never closes your browser."));
	note->Wrap(dialog.FromDIP(480));
	layout->Add(note, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, dialog.FromDIP(10)));
	auto buttons = ui::DialogButtons(&dialog,wxOK | wxCANCEL);
	dialog.FindWindow(wxID_OK)->SetLabel(_("Read Authorization"));
	layout->Add(buttons, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	dialog.SetSizerAndFit(layout);ui::Style(&dialog);
	fill();
	if (dialog.ShowModal() != wxID_OK) return {};
	auto chosen = profile->GetSelection();
	if (chosen == wxNOT_FOUND || static_cast<size_t>(chosen) >= profiles.size())
		throw std::runtime_error(from_wx(_("Choose the browser profile to read.")));
	BrowserSource source;
	source.browser = Browsers()[browser->GetSelection()];
	source.profile = profiles[chosen];
	if (container->IsEnabled()) source.container = from_wx(container->GetValue().Strip(wxString::both));
	if (keyring->IsEnabled() && keyring->GetSelection() > 0) source.keyring = BrowserKeyrings()[keyring->GetSelection() - 1];
	return source;
}
}

void ShowWorkbenchAccounts(wxWindow* parent, Path const& database) {
	Accounts dialog(parent, database);
	dialog.ShowModal();
}
