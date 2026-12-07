// SPDX-License-Identifier: ISC
#include "workbench_downloads_page.h"
#include "workbench_ui.h"
#include "workbench_internal.h"
#include "workbench_keychain.h"
#include "workbench_tool_settings.h"
#include "workbench_web.h"
#include "compat.h"
#include "frame_main.h"
#include "include/aegisub/context.h"
#include "options.h"
#include "project.h"

#include <libaegisub/exception.h>
#include <libaegisub/option.h>
#include <libaegisub/option_value.h>
#include <wx/app.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/choicdlg.h>
#include <wx/dialog.h>
#include <wx/filename.h>
#include <wx/infobar.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <wx/utils.h>
#include <wx/weakref.h>

#include <chrono>

namespace {
using namespace workbench;
namespace ui = workbench::ui;

int64_t Seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::map<Path, std::unique_ptr<WorkbenchDownloadQueue>>& Queues() {
	static std::map<Path, std::unique_ptr<WorkbenchDownloadQueue>> queues;
	return queues;
}
}

struct WorkbenchDownloadQueue::Worker {
	std::jthread thread;
};

class WorkbenchDownloadQueue::Timer final : public wxTimer {
	WorkbenchDownloadQueue& queue;
public:
	explicit Timer(WorkbenchDownloadQueue& q) : queue(q) {}
	void Notify() override { queue.Pump(); }
};

WorkbenchDownloadQueue::WorkbenchDownloadQueue(Path const& db) : database(db) {
	try {
		Index index(database);
		// Attempts a crash left behind are marked first, and the cookie copies they left are removed.
		index.RecoverDownloads();
		SweepPrivateArea(PrivateArea(database));
		index.CleanDownloadFolders();
	}
	catch (std::exception const&) {}
	auto lock = std::make_unique<detail::WriteLock>(database.parent_path() / "downloads.lock", true);
	if (lock->Acquired()) owner = std::move(lock);
	timer = std::make_unique<Timer>(*this);
	if (owner) timer->Start(2000);
}

WorkbenchDownloadQueue::~WorkbenchDownloadQueue() {
	if (timer) timer->Stop();
	std::map<std::string, std::unique_ptr<Worker>> workers;
	{
		std::lock_guard lock(mutex);
		workers.swap(running);
	}
	for (auto& [id, worker] : workers) worker->thread.request_stop();
	workers.clear(); // joins: each tool has been ended and its attempt recorded
}

WorkbenchDownloadQueue& WorkbenchDownloadQueue::For(Path const& database) {
	auto& queue = Queues()[database];
	if (!queue) queue = std::make_unique<WorkbenchDownloadQueue>(database);
	return *queue;
}

void WorkbenchDownloadQueue::ShutdownAll() { Queues().clear(); }

bool WorkbenchDownloadQueue::Running(std::string const& id) const {
	std::lock_guard lock(mutex);
	return running.contains(id);
}

std::map<std::string, DownloadProgress> WorkbenchDownloadQueue::Progress() const {
	std::lock_guard lock(mutex);
	return progress;
}

std::set<std::string> WorkbenchDownloadQueue::TakeFinished() {
	std::lock_guard lock(mutex);
	return std::exchange(finished, {});
}

void WorkbenchDownloadQueue::Stop(std::string const& id) {
	std::lock_guard lock(mutex);
	if (auto it = running.find(id); it != running.end()) it->second->thread.request_stop();
}

void WorkbenchDownloadQueue::Pump() {
	if (!owner) return;
	std::vector<std::string> ready;
	try { ready = Index(database).ReadyDownloads(Seconds()); }
	catch (std::exception const&) { return; }
	size_t parallel = static_cast<size_t>(std::clamp<int64_t>(OPT_GET("Workbench/Downloads/Parallel")->GetInt(), 1, 8));
	for (auto const& id : ready) {
		{
			std::lock_guard lock(mutex);
			if (running.contains(id)) continue;
			if (running.size() >= parallel) break;
		}
		Start(id);
	}
}

void WorkbenchDownloadQueue::Start(std::string const& id) {
	DownloadEnvironment env;
	env.keeper = WorkbenchKeeper(database);
	env.fetch = WorkbenchWebFetch();
	env.max_retries = static_cast<int>(std::clamp<int64_t>(OPT_GET("Workbench/Downloads/Retries")->GetInt(), 0, 10));
	env.environment = ProxyEnvironment();
	auto chosen = WorkbenchChosenTools();
	auto worker = std::make_unique<Worker>();
	std::lock_guard lock(mutex);
	running[id] = std::move(worker);
	running[id]->thread = std::jthread([this, id, env, chosen](std::stop_token stop) mutable {
		try {
			Index index(database);
			auto task = index.GetDownload(id);
			if (task.state == "queued") {
				env.tools = CheckTools(chosen, stop);
				env.private_area = PrivateArea(database);
				if (auto claim = index.ClaimDownload(id, Seconds())) {
					task = RunDownload(index, *claim, env, [this](std::string const& task_id, DownloadProgress const& p) {
						std::lock_guard lock(mutex);
						progress[task_id] = p;
					}, stop);
				}
			}
			if (!stop.stop_requested() && (task.state == "archiving" || task.state == "registering"))
				index.ArchiveDownload(id, stop);
		}
		catch (std::exception const&) {
			// The task records why it stopped.
		}
		// The queue may be gone by the time this runs, as when the application closes: it is looked up again.
		if (wxTheApp) wxTheApp->CallAfter([database = database, id] {
			auto& queues = Queues();
			if (auto it = queues.find(database); it != queues.end() && it->second) it->second->Ended(id);
		});
	});
}

void WorkbenchDownloadQueue::Ended(std::string const& id) {
	std::unique_ptr<Worker> worker;
	{
		std::lock_guard lock(mutex);
		auto it = running.find(id);
		if (it == running.end()) return;
		worker = std::move(it->second);
		running.erase(it);
		progress.erase(id);
		finished.insert(id);
	}
	worker.reset();
	if (on_change) on_change(id);
	Pump();
}

namespace {
wxString StateText(DownloadTask const& t) {
	auto const& s = t.state;
	if (s == "queued") return t.retry_at > Seconds() ? _("Waiting to retry") : _("Queued");
	if (s == "resolving") return _("Checking");
	if (s == "running") return _("Downloading");
	if (s == "postprocessing") return _("Processing");
	if (s == "verifying") return _("Verifying");
	if (s == "awaiting_assignment") return _("Downloaded, waiting for a project");
	if (s == "archiving") return _("Putting into the project");
	if (s == "registering") return _("Registering");
	if (s == "succeeded") return _("Completed");
	if (s == "needs_attention") return _("Needs attention");
	if (s == "failed") return _("Failed");
	if (s == "cancelled") return _("Cancelled");
	if (s == "interrupted") return _("Interrupted");
	if (s == "paused_project") return _("Paused until the project is registered again");
	return to_wx(s);
}
wxString ProblemText(std::string const& problem) {
	auto p = ParseDownloadProblem(problem);
	if (problem.empty()) return {};
	switch (p) {
	case DownloadProblem::None: return {};
	case DownloadProblem::Network: return _("Network problem");
	case DownloadProblem::SignIn: return _("Sign-in needed");
	case DownloadProblem::Unavailable: return _("Not available");
	case DownloadProblem::Unsupported: return _("Unsupported address");
	case DownloadProblem::Space: return _("Disk full");
	case DownloadProblem::Tool: return _("Tool problem");
	case DownloadProblem::Failed: return problem == "archive" ? _("Could not put into the project") : _("Failed");
	}
	return {};
}
wxString Bytes(int64_t bytes) {
	if (bytes < 0) return "?";
	return wxFileName::GetHumanReadableSize(wxULongLong(static_cast<unsigned long long>(bytes)), "0 B", 1, wxSIZE_CONV_SI);
}

class Downloads final : public wxPanel {
	Path database;
	agi::Context* context;
	std::optional<Manifest> project;
	WorkbenchDownloadQueue& queue;
	ui::List* list;
	wxStaticText *status, *tools_note;
	wxInfoBar* info;
	ui::Button *cancel, *retry, *assign, *open, *editor;
	wxTimer timer;
	std::vector<DownloadTask> rows;
	std::string offer; // the finished download the info bar offers to open
	int ticks = 0;
	bool HasQueue() const {
		auto found = Queues().find(database);
		return found != Queues().end() && found->second.get() == &queue;
	}

	template<class Action> void Run(Action action) {
		try { action(); }
		catch (agi::Exception const& e) { Say(to_wx(e.GetMessage())); }
		catch (std::exception const& e) { Say(to_wx(std::string(e.what()))); }
	}
	void Say(wxString const& text) {
		status->SetLabelText(text);
		status->Wrap(FromDIP(760));
		Layout();
	}
	DownloadTask const* Selected() const {
		auto item = list->GetFirstSelected();
		return item >= 0 && static_cast<size_t>(item) < rows.size() ? &rows[item] : nullptr;
	}
	void Reload() {
		auto keep = Selected() ? Selected()->id : std::string();
		rows = Index(database).Downloads(0, 100, project ? project->id : "");
		list->Freeze();
		list->DeleteAllItems();
		for (size_t i = 0; i < rows.size(); ++i) {
			auto const& t = rows[i];
			auto item = list->InsertItem(static_cast<long>(i), to_wx(t.title.empty() ? t.name : t.title));
			list->SetItem(item, 1, StateText(t));
            list->decorations.push_back({t.project_id.empty()?_("Inbox"):to_wx(t.project_name),t.state});
			if (t.id == keep) list->Select(item);
		}
		list->Thaw();
		Tick();
		UpdateButtons();
	}
	// The columns that change while downloads run.
	void Tick() {
		auto live = queue.Progress();
		for (size_t i = 0; i < rows.size(); ++i) {
			auto const& t = rows[i];
			auto item = static_cast<long>(i);
			list->SetItem(item, 1, StateText(t));
			wxString amount, speed, eta;
			if (auto it = live.find(t.id); it != live.end()) {
				auto const& p = it->second;
				if (p.phase == DownloadProgress::Processing) amount = p.processor.empty() ? _("Processing") : to_wx(p.processor);
				else {
					amount = Bytes(p.downloaded) + " / " + (p.total >= 0 ? (p.estimated ? "~" : "") + Bytes(p.total) : wxString("?"));
					if (p.total > 0 && p.downloaded >= 0) amount += wxString::Format(" (%d%%)", static_cast<int>(p.downloaded * 100 / p.total));
					if (p.speed >= 0) speed = Bytes(static_cast<int64_t>(p.speed)) + "/s";
					if (p.eta >= 0) eta = wxString::Format("%lld:%02lld", static_cast<long long>(p.eta / 60), static_cast<long long>(p.eta % 60));
				}
			}
			else if (t.downloaded >= 0 && !t.Finished() && t.stage != "downloaded") amount = Bytes(t.downloaded) + " / " + Bytes(t.total);
			list->SetItem(item, 2, amount);
			list->SetItem(item, 4, speed);
			list->SetItem(item, 5, eta);
			list->SetItem(item, 6, wxString::Format("%lld", static_cast<long long>(t.attempts)));
			auto problem = ProblemText(t.problem);
			if (!t.reason.empty()) problem += (problem.empty() ? "" : ": ") + to_wx(t.reason);
			list->SetItem(item, 7, problem);
            list->decorations[i].state=t.state;list->decorations[i].detail=(t.project_id.empty()?_("Inbox"):to_wx(t.project_name))+"  ·  "+speed+(eta.empty()?wxString():"  ·  "+eta)+(problem.empty()?wxString():"  ·  "+problem);
		}
	}
	void UpdateButtons() {
		auto t = Selected();
		cancel->Enable(t && !t->Finished() && t->state != "archiving" && t->state != "registering" && t->state != "paused_project");
		retry->Enable(t && (t->state == "failed" || t->state == "needs_attention" || t->state == "cancelled" || t->state == "interrupted"));
		assign->Enable(t && (t->state == "awaiting_assignment" || (t->state == "needs_attention" && t->stage == "downloaded")));
		open->Enable(t && ((t->state == "succeeded" && !t->project_id.empty()) || t->state == "awaiting_assignment"));
		editor->Enable(t && t->state == "succeeded" && !t->archived.empty() && context);
		if (t && !t->reason.empty()) Say(to_wx(t->reason));
	}
	void Finished(std::string const& id) {
		Run([&] {
			Reload();
			auto t = Index(database).GetDownload(id);
			if (t.state == "succeeded" && !t.archived.empty() && context) {
				offer = id;
				info->ShowMessage(wxString::Format(_("%s was downloaded into %s and registered. Open it in the editor?"),
				                                   to_wx(t.title.empty() ? t.name : t.title), to_wx(t.project_name)), wxICON_INFORMATION);
			}
			else if (t.state == "awaiting_assignment")
				info->ShowMessage(wxString::Format(_("%s was downloaded to the Inbox. Choose a project for it."), to_wx(t.title.empty() ? t.name : t.title)),
				                  wxICON_INFORMATION);
		});
	}
	void OpenInEditor(DownloadTask const& t) {
		auto manifest = Open(Index(database).RegisteredLocation(t.project_id).root);
		auto path = ResolveProjectFile(manifest, t.archived);
		context->project->LoadVideo(path);
		context->frame->ShowEditor();
		context->frame->Raise();
	}
	void Add();
	void Assign();
public:
	Downloads(wxWindow* parent, agi::Context* c, Path const& db, std::optional<Manifest> p)
	: wxPanel(parent, wxID_ANY)
	, database(db), context(c), project(std::move(p)), queue(WorkbenchDownloadQueue::For(db)), timer(this) {
		SetName("workbench-downloads");
		auto layout = new wxBoxSizer(wxVERTICAL);
        auto heading = new wxStaticText(this,wxID_ANY,_("Download Center"));ui::Heading(heading);layout->Add(heading,0,wxALL,FromDIP(24));
		info = new wxInfoBar(this);
		info->SetName("workbench-download-info");
		info->AddButton(wxID_OPEN, _("Open in Editor"));
		info->Bind(wxEVT_BUTTON, [this](wxCommandEvent& e) {
			if (e.GetId() != wxID_OPEN) { e.Skip(); return; }
			Run([&] { OpenInEditor(Index(database).GetDownload(offer)); });
			info->Dismiss();
		}, wxID_OPEN);
		layout->Add(info, wxSizerFlags().Expand());
		tools_note = new wxStaticText(this, wxID_ANY, {});
		tools_note->SetName("workbench-download-tools-note");
		tools_note->SetForegroundColour(*wxRED);
		layout->Add(tools_note, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxTOP, FromDIP(10)));
		list = new ui::List(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(900, 300)), wxLC_REPORT | wxLC_SINGLE_SEL);
		list->SetName("workbench-download-list");
        for (auto const& [name,width] : {std::pair{_("Title"),360},{_("State"),160},{_("Progress"),200}}) list->AppendColumn(name,wxLIST_FORMAT_LEFT,FromDIP(width));

		list->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { UpdateButtons(); });
		list->Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent&) { UpdateButtons(); });
		layout->Add(list, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(10)));
		auto row = new wxBoxSizer(wxHORIZONTAL);
		auto button = [&](wxString const& label, char const* name, std::function<void()> action) {
			auto b = new ui::Button(this, wxID_ANY, label);
			b->SetName(name);
			b->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) { Run(action); });
			row->Add(b, wxSizerFlags().Border(wxRIGHT, FromDIP(4)));
			return b;
		};
		button(_("Add Download…"), "workbench-download-add", [this] { Add(); });
		cancel = button(_("Cancel"), "workbench-download-cancel", [this] {
			auto t = Selected();
			if (!t) return;
			auto id = t->id;
			if (t->state == "awaiting_assignment") {
				wxMessageDialog ask(this, _("Cancel this download and delete its file from the Inbox?"), _("Cancel Download"),
				                    wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
				ask.SetYesNoLabels(_("Delete the File"), _("Keep It"));
				if (ask.ShowModal() != wxID_YES) return;
			}
			Index(database).CancelDownload(id);
			queue.Stop(id);
			Reload();
		});
		retry = button(_("Retry"), "workbench-download-retry", [this] {
			if (auto t = Selected()) { Index(database).RetryDownload(t->id); queue.Pump(); Reload(); }
		});
		assign = button(_("Choose Project…"), "workbench-download-assign", [this] { Assign(); });
		open = button(_("Open Folder"), "workbench-download-open-folder", [this] {
			auto t = Selected();
			if (!t) return;
			Path folder = t->state == "awaiting_assignment" ? Path(t->staged.parent_path())
				: Path((Open(Index(database).RegisteredLocation(t->project_id).root).root / t->archived).parent_path());
			wxLaunchDefaultApplication(to_wx(folder));
		});
		editor = button(_("Open in Editor"), "workbench-download-editor", [this] { if (auto t = Selected()) OpenInEditor(*t); });
		row->AddStretchSpacer();
		auto tools = new ui::Button(this, wxID_ANY, _("Download Tools…"));
		tools->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ShowWorkbenchTools(this); });
		row->Add(tools);
		layout->Add(row, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(10)));
		status = new wxStaticText(this, wxID_ANY, {});
		status->SetName("workbench-download-status");
		layout->Add(status, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		auto close = new ui::Button(this, wxID_CANCEL, _("Close"));
		layout->Add(close, wxSizerFlags().Right().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10)));
		auto padded=new wxBoxSizer(wxVERTICAL);padded->Add(layout,1,wxEXPAND|wxALL,FromDIP(14));SetSizer(padded);ui::Style(this);
        close->Hide();
		Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { timer.Stop(); Destroy(); });
		Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Close(); }, wxID_CANCEL);
		queue.on_change = [ref = wxWeakRef<Downloads>(this)](std::string const& id) { if (ref) ref->Finished(id); };
		Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
			if (!HasQueue()) { timer.Stop(); return; }
			Run([&] {
				// Progress every half second, the list from the library every few.
				if (++ticks % 6 == 0) Reload();
				else Tick();
			});
		});
		timer.Start(500);
		if (!queue.Owner())
			tools_note->SetLabelText(_("Another Aegisub window runs the downloads of this library. They are listed here, but start only there."));
		Run([&] { Reload(); });
	}
	~Downloads() override {
		timer.Stop();
		if (HasQueue()) queue.on_change = {};
	}
};

// One or more addresses, each a download of its own, for the project, another registered project or the Inbox,
// anonymous or with an account of the address's site.
void Downloads::Add() {
	wxDialog dialog(this, wxID_ANY, _("Add Download"));
	dialog.SetName("workbench-download-new");
	auto layout = new wxBoxSizer(wxVERTICAL);
	layout->Add(new wxStaticText(&dialog, wxID_ANY, _("Addresses, one on each line")), wxSizerFlags().Border(wxLEFT | wxRIGHT | wxTOP, dialog.FromDIP(10)));
	auto urls = new ui::TextInput(&dialog, wxID_ANY, {}, wxDefaultPosition, dialog.FromDIP(wxSize(520, 100)), wxTE_MULTILINE);
	urls->SetName("workbench-download-urls");
	layout->Add(urls, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	auto grid = new wxFlexGridSizer(2, dialog.FromDIP(6), dialog.FromDIP(8));
	grid->AddGrowableCol(1, 1);
	Index index(database);
	auto target = new ui::Choice(&dialog, wxID_ANY);
	target->SetName("workbench-download-target");
	std::vector<std::string> targets;
	target->Append(_("Inbox (choose a project later)")); targets.push_back("");
	for (auto const& loc : index.List(0, 100)) {
		target->Append(to_wx(loc.name)); targets.push_back(loc.id);
	}
	target->SetSelection(0);
	if (project)
		for (size_t i = 0; i < targets.size(); ++i) if (targets[i] == project->id) target->SetSelection(static_cast<int>(i));
	auto account = new ui::Choice(&dialog, wxID_ANY);
	account->SetName("workbench-download-account");
	std::vector<std::string> accounts{""};
	account->Append(_("Without an account"));
	for (auto const& a : index.Accounts()) {
		auto site = FindSite(a.site);
		account->Append(wxString::Format("%s — %s", site ? to_wx(site->name) : to_wx(a.site), to_wx(a.name)));
		accounts.push_back(a.id);
	}
	account->SetSelection(0);
	auto rule = new ui::Choice(&dialog, wxID_ANY);
	rule->SetName("workbench-download-rule");
	rule->Append(_("By platform: video/<site>/"));
	rule->Append(_("By series: video/<series>/"));
	rule->Append(_("By episode: video/<series>/<episode>/"));
	rule->SetSelection(0);
	auto name = new ui::TextInput(&dialog, wxID_ANY, to_wx(OPT_GET("Workbench/Downloads/Name")->GetString()));
	name->SetName("workbench-download-name");
	for (auto [label, control] : {std::pair<wxString, wxWindow*>{_("Put into"), target}, {_("Account"), account},
	                              {_("Folder"), rule}, {_("File name"), name}}) {
		grid->Add(new wxStaticText(&dialog, wxID_ANY, label), wxSizerFlags().CenterVertical());
		grid->Add(control, wxSizerFlags().Expand());
	}
	layout->Add(grid, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, dialog.FromDIP(10)));
	auto hint = new wxStaticText(&dialog, wxID_ANY, _("The file name may use {episode}, {title}, {site} and {id}. Without an account, "
		"only what the site offers to everyone is downloaded; a download with an account never goes on without it."));
	hint->Wrap(dialog.FromDIP(520));
	layout->Add(hint, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	layout->Add(ui::DialogButtons(&dialog,wxOK | wxCANCEL), wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	dialog.FindWindow(wxID_OK)->SetLabel(_("Download"));
	dialog.SetSizerAndFit(layout);
	if (dialog.ShowModal() != wxID_OK) return;
	char const* rules[] = {"platform", "series", "episode"};
	size_t added = 0;
	wxString problems;
	for (auto const& line : wxSplit(urls->GetValue(), '\n')) {
		auto url = line.Strip(wxString::both);
		if (url.empty()) continue;
		DownloadRequest request;
		request.project_id = targets[target->GetSelection()];
		request.url = from_wx(url);
		request.account_id = accounts[account->GetSelection()];
		request.rule = rules[rule->GetSelection()];
		request.name_template = from_wx(name->GetValue());
		try { index.QueueDownload(request); ++added; }
		catch (std::exception const& e) { problems += "\n" + url + ": " + to_wx(std::string(e.what())); }
	}
	queue.Pump();
	Reload();
	Say(wxString::Format(wxPLURAL("%zu download added.", "%zu downloads added.", added), added) + problems);
}

void Downloads::Assign() {
	auto t = Selected();
	if (!t) return;
	auto id = t->id;
	Index index(database);
	auto locations = index.List(0, 100);
	wxArrayString names;
	for (auto const& l : locations) names.Add(to_wx(l.name));
	if (names.empty()) { Say(_("Create or open a project first.")); return; }
	ui::SingleChoiceDialog choose(this, _("Which project should the file go into?"), _("Choose Project"), names);
	choose.SetName("workbench-download-assign-project");
	if (choose.ShowModal() != wxID_OK) return;
	wxArrayString rules;
	rules.Add(_("By platform: video/<site>/"));
	rules.Add(_("By series: video/<series>/"));
	rules.Add(_("By episode: video/<series>/<episode>/"));
	ui::SingleChoiceDialog rule(this, _("Which folder of its video folder?"), _("Choose Project"), rules);
	rule.SetName("workbench-download-assign-rule");
	if (rule.ShowModal() != wxID_OK) return;
	char const* ids[] = {"platform", "series", "episode"};
	index.AssignDownload(id, locations[choose.GetSelection()].id, ids[rule.GetSelection()]);
	queue.Pump();
	Reload();
}
}

wxWindow* CreateWorkbenchDownloads(wxWindow* parent, agi::Context* context, Path const& database, std::optional<Manifest> const& project) {
	// One window at a time: a second request brings it forward.
	if (auto existing = wxWindow::FindWindowByName("workbench-downloads")) {
		if(existing->GetParent()==parent){existing->Show();return existing;}
	}
	auto dialog = new Downloads(parent, context, database, project);
	dialog->Show();
	// Which tools are missing is said once the window is up; looking for them runs each, so not on this thread.
	std::thread([ref = wxWeakRef<wxWindow>(dialog), chosen = WorkbenchChosenTools()] {
		auto tools = CheckTools(chosen);
		wxTheApp->CallAfter([ref, tools] {
			if (!ref) return;
			auto note = dynamic_cast<wxStaticText*>(ref->FindWindow("workbench-download-tools-note"));
			if (!note || !note->GetLabelText().empty()) return;
			if (!tools.yt_dlp.Usable())
				note->SetLabelText(_("yt-dlp was not found, so downloads cannot start. Get it and choose it under Download Tools.")
				                   + "\n" + to_wx(tools.yt_dlp.problem));
			else if (!tools.ffmpeg.Usable())
				note->SetLabelText(_("FFmpeg was not found: videos whose picture and sound come separately cannot be joined."));
			ref->Layout();
		});
	}).detach();
    return dialog;
}

void ShowWorkbenchDownloads(wxWindow* parent, agi::Context* context, Path const& database, std::optional<Manifest> const& project) {
    auto dialog=new wxDialog(parent,wxID_ANY,_("Download Center"),wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE|wxRESIZE_BORDER);auto panel=CreateWorkbenchDownloads(dialog,context,database,project);auto layout=new wxBoxSizer(wxVERTICAL);layout->Add(panel,1,wxEXPAND);dialog->SetSizer(layout);dialog->SetSize(dialog->FromDIP(wxSize(1080,700)));dialog->Show();
}
