// SPDX-License-Identifier: ISC
#include "workbench_home.h"
#include "workbench_ui.h"
#include "workbench_activity.h"
#include "workbench_backup.h"
#include "workbench_internal.h"
#include "workbench_accounts_page.h"
#include "workbench_browser.h"
#include "workbench_downloads_page.h"
#include "workbench_tool_settings.h"
#include "workbench_search.h"
#include "workbench_metadata.h"
#include "workbench_series.h"
#include "workbench_store.h"
#include "workbench_trash.h"
#include "command/command.h"
#include "compat.h"
#include "frame_main.h"
#include "include/aegisub/context.h"
#include "main.h"
#include "options.h"
#include "workbench_removal.h"

#include <libaegisub/exception.h>
#include <libaegisub/path.h>
#include <wx/app.h>
#include <wx/artprov.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/collpane.h>
#include <wx/filename.h>
#include <wx/listctrl.h>
#include <wx/radiobut.h>
#include <wx/button.h>
#include <wx/choicdlg.h>
#include <wx/dirdlg.h>
#include <wx/datetime.h>
#include <wx/dcclient.h>
#include <wx/filedlg.h>
#include <wx/image.h>
#include <wx/listbox.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/scrolwin.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textdlg.h>
#include <wx/utils.h>
#include <wx/textctrl.h>
#include <wx/wrapsizer.h>
#include <wx/weakref.h>
#include <algorithm>
#include <chrono>
#include <thread>
#include <array>
#include <optional>
#include <limits>
#include <set>
#include <stdexcept>

namespace {
using namespace workbench;
namespace ui = workbench::ui;
constexpr int page_size = 50;

class WorkbenchHome final : public wxPanel {
	agi::Context *c;
	wxPanel *landing;
	std::unique_ptr<Index> index;
	std::optional<Manifest> current;
	std::optional<Location> parent_series;
	std::string child_id;
	std::vector<Location> locations;
    std::set<std::string> expanded_series;
    std::map<std::string,Location> library_parents;
    bool expanded_initialized = false;
    bool sidebar_compact = false;
	ui::List *list;
	ui::TextInput *search;
	int state_selection = 0;
	bool writable_selection = false;
	wxPanel* content;
    wxWindow* appearance_page = nullptr;
	std::vector<ui::Button*> nav_buttons, filter_buttons;
	ui::Button* nav_library;
	wxStaticText *title, *unfinished, *last_project;
	ui::Button *resume, *dashboard, *confirm_removal, *locate;
	std::optional<Location> selected_location;
	std::vector<Location> recent;
	LibraryView view = LibraryView::All;
	bool home_view = true;
	wxStaticText *details, *status;
	wxStaticBitmap *cover;
	ui::Button *previous, *next, *registration_tasks;
	ui::Button *episodes, *back;
	ui::Button *cancel_background = nullptr;
	std::jthread background; // a folder move, backup or restore running
	int offset = 0;

	Path TemplateDirectory() const {
		auto setting = OPT_GET("Path/Workbench Templates")->GetString();
		auto directory = setting.empty() ? Roots::Resolve(*c->path).templates : c->path->Decode(setting);
		if (!directory.is_absolute()) throw std::runtime_error("Invalid template library path");
		return directory;
	}
	Index& Database() {
		if (!index) {
			auto opened = std::make_unique<Index>(Roots::Resolve(*c->path).database);
			opened->RecoverInterrupted();
			// The first start of a day backs the library up (Q04); a failure must not keep the workbench from opening.
			try { opened->DailyBackup(); }
			catch (...) {}
			// Cookie exports a crashed read or download left behind go before anything else runs.
			try { SweepPrivateArea(PrivateArea(Roots::Resolve(*c->path).database)); }
			catch (...) {}
			index = std::move(opened);
		}
		return *index;
	}
	void TaskCount() {
		auto count = Database().UnfinishedRegistrations();

		registration_tasks->SetLabel(count?wxString::Format(_("Registration Tasks (%lld unfinished)"),static_cast<long long>(count)):_("Registration Tasks"));
        registration_tasks->Show(count>0);
        wxString pending;
		if (home_view && count) pending = wxString::Format(_("%lld unfinished registration tasks"), static_cast<long long>(count));
		unfinished->SetLabelText(pending);
		unfinished->Show(!pending.empty());
		landing->Layout();
		Layout();
	}
	void ShowActivity(WorkbenchActivityPage page, bool project_tasks = false, WorkbenchFocus const& focus = {}) {
		Database();
		bool scoped = project_tasks || page == WorkbenchActivityPage::Dashboard || page == WorkbenchActivityPage::Files;
		auto project = scoped && current && current->kind == Kind::Project && (writable_selection && current && current->kind == Kind::Project) ? current : std::nullopt;
		if (scoped && !project) return;
		auto activity = CreateWorkbenchActivity(content, Roots::Resolve(*c->path).database, c, project, page, [home=wxWeakRef<WorkbenchHome>(this)] {
			if (home && !home->IsBeingDeleted()) home->Run([&] {
				home->TaskCount();
				if (!home->current || !(home->writable_selection && home->current && home->current->kind == Kind::Project)) return;
				auto latest = workbench::Open(home->current->root);
				if (latest.id != home->current->id) throw std::runtime_error("The folder now contains a different project.");
				if (latest.bytes != home->current->bytes) home->Select(std::move(latest), "");
			});
		}, focus, [this](wxWindow* anchor) { ProjectMenu(anchor); });
        DisplayContent(activity);
        for(auto button:nav_buttons)button->SetActive(button==dashboard);
	}
	// Opens what a search found: a project or series on this page, a file in its project's folder, or a task.
	void SearchEverything() {
		auto found = ShowWorkbenchSearch(this, Roots::Resolve(*c->path).database);
		if (!found) return;
		bool project = found->kind == SearchKind::Project || found->kind == SearchKind::Series;
		auto tasks = found->download ? WorkbenchActivityPage::Downloads : WorkbenchActivityPage::Tasks;
		if (found->kind == SearchKind::Task && found->project_id.empty()) {
			ShowActivity(tasks, false, {{}, found->id});
			return;
		}
		OpenLocation(Database().RegisteredLocation(project ? found->id : found->project_id), false);
		if (found->kind == SearchKind::File) ShowActivity(WorkbenchActivityPage::Files, false, {found->relative, {}});
		else if (found->kind == SearchKind::Task) ShowActivity(tasks, true, {{}, found->id});
        else if(current){if(current->kind==Kind::Series)ShowEpisodes();else ShowActivity(WorkbenchActivityPage::Dashboard);}
	}
	void SetStatus(wxString const& message) {
		status->SetLabelText(message);
		status->Show(!message.empty());
		status->Wrap(std::max(240, GetClientSize().x - FromDIP(64)));
		landing->Layout();
		Layout();
	}
	template<class Action> void Run(Action action) {
		SetStatus({});
		try { action(); }
		catch (agi::Exception const& e) { SetStatus(to_wx(e.GetMessage())); }
		catch (std::exception const& e) { SetStatus(to_wx(std::string(e.what()))); }
	}
	void RefreshFolderRemovals() {
		if (confirm_removal->Show(!Database().UncertainFolderRemovals().empty())) landing->Layout();
	}
    std::vector<Location> ListAll(LibraryView kind,std::string const& query={},std::string const& state={}) {
        std::vector<Location> rows;
        for(int page_offset=0;;page_offset+=100){auto page=Database().List(page_offset,100,kind,query,state);bool last=page.size()<100;rows.insert(rows.end(),std::make_move_iterator(page.begin()),std::make_move_iterator(page.end()));if(last)break;if(page_offset>std::numeric_limits<int>::max()-100)throw std::runtime_error("Too many library entries.");}
        return rows;
    }
	void RefreshList() {
		RefreshFolderRemovals();
		static char const* states[] = {"", "todo", "doing", "review", "done", "paused"};
        // Group the filtered records before paging so an episode never appears a second time as an independent project.
        auto source = ListAll(view, from_wx(search->GetValue()), states[state_selection]);
        auto series_rows = ListAll(LibraryView::Series);
        std::map<std::string,Location> series_locations;
        std::map<std::string,Manifest> series_manifests;
        std::map<std::string,std::string> memberships;
        library_parents.clear();
        if(view != LibraryView::Recent) for(auto const& row:series_rows) {
            series_locations.emplace(row.id,row);
            try {
                auto manifest=Open(row.root);
                if(manifest.id!=row.id || manifest.kind!=Kind::Series) continue;
                for(auto const& episode:manifest.episodes) {
                    memberships.emplace(episode.project_id,row.id);
                    library_parents.emplace(episode.project_id,row);
                }
                series_manifests.emplace(row.id,std::move(manifest));
            } catch(agi::Exception const&) {} catch(std::exception const&) { /* Offline registrations still have a selectable row and Locate Folder. */ }
        }
        if(!expanded_initialized&&!series_manifests.empty()){expanded_series.insert(series_manifests.begin()->first);expanded_initialized=true;}
        std::map<std::string,std::vector<Location>> children;
        std::map<std::string,Location> roots_by_id;
        std::vector<std::string> root_order;
        for(auto const& row:source) {
            auto parent=memberships.find(row.id);
            auto root=parent==memberships.end()?row:series_locations.at(parent->second);
            if(roots_by_id.emplace(root.id,root).second) root_order.push_back(root.id);
            if(parent!=memberships.end()) children[parent->second].push_back(row);
        }
        bool more=root_order.size()>static_cast<size_t>(offset+page_size);
        locations.clear();
        std::vector<ui::List::Decoration> decorations;
        for(size_t i=std::min<size_t>(offset,root_order.size());i<root_order.size()&&i<static_cast<size_t>(offset+page_size);++i) {
            auto const& root=roots_by_id.at(root_order[i]);
            bool series=series_locations.contains(root.id);
            bool expanded=series&&(expanded_series.contains(root.id)||state_selection!=0||!search->GetValue().empty());
            locations.push_back(root);
            auto detail=(series?_("Series"):_("Project"))+" · "+to_wx(root.root);
            if(auto manifest=series_manifests.find(root.id);manifest!=series_manifests.end())detail=_("Series Episodes")+wxString::Format(" · %zu · ",manifest->second.episodes.size())+to_wx(root.root);
            decorations.push_back({detail,root.status,0,series,0,0,expanded});
            if(expanded) for(auto const& child:children[root.id]) {
                locations.push_back(child);decorations.push_back({to_wx(child.root),child.status,1,false});
            }
        }
        wxEventBlocker block(list, wxEVT_LIST_ITEM_SELECTED);
        list->Freeze();list->DeleteAllItems();
        for(size_t i=0;i<locations.size();++i) {
            auto const& row=locations[i];auto item=list->InsertItem(list->GetItemCount(),to_wx(row.name));
            list->SetItem(item,1,WorkbenchStatusLabel(row.status));
            list->SetItem(item,2,row.updated_at?wxDateTime(static_cast<time_t>(row.updated_at)).Format("%Y-%m-%d %H:%M"):wxString());
            if(current&&current->id==row.id&&current->root==row.root)list->Select(item);
        }
        list->decorations=std::move(decorations);

		list->Thaw();
		previous->Enable(offset > 0);
		next->Enable(more);
		recent = Database().List(0, 1, LibraryView::Recent);
		resume->Enable(!recent.empty());
		last_project->SetLabelText(recent.empty() ? _("Recently Opened")
		                           : to_wx(recent.front().name) + " — " + WorkbenchStatusLabel(recent.front().status));
		last_project->SetToolTip(recent.empty() ? wxString() : to_wx(recent.front().root));
		for(size_t i=0;i<filter_buttons.size();++i)filter_buttons[i]->SetActive(static_cast<int>(i)==state_selection);
        TaskCount();
	}
	void OpenLocation(Location location, bool restore) {
		if(auto parent=library_parents.find(location.id);parent!=library_parents.end()){parent_series=parent->second;child_id=location.id;expanded_series.insert(parent->second.id);}
        current.reset(); details->SetLabelText(to_wx(location.root)); EnableSelectionActions(false); ShowCover();
		selected_location = location;
		std::error_code missing;
		bool offline = !std::filesystem::is_directory(location.root, missing);
		if (locate->IsShown() != offline) { locate->Show(offline); landing->Layout(); }
		if (offline) {
			details->SetLabelText(to_wx(location.name) + "\n" + to_wx(location.root) + "\n"
			    + _("This folder is not available. If it was moved, use Locate Folder to choose where it is now."));
			return;
		}
		auto m = workbench::Open(location.root);
		if (m.id != location.id || m.root != location.root) throw std::runtime_error("The folder now contains a different project.");
		Select(std::move(m));
		if (restore && location.page == "home") { if (current->kind == Kind::Series) ShowEpisodes(); else ShowActivity(WorkbenchActivityPage::Dashboard); }
		if (restore && location.page == "series") ShowEpisodes();
		if (restore && location.page == "dashboard") ShowActivity(WorkbenchActivityPage::Dashboard);
		if (restore && location.page == "files") ShowActivity(WorkbenchActivityPage::Files);
		if (restore && location.page == "tasks") ShowActivity(WorkbenchActivityPage::Tasks, true);
		if (restore && location.page == "downloads") ShowActivity(WorkbenchActivityPage::Downloads, true);
	}
	void Browse(LibraryView filter, bool home, wxString const& heading) {
		view = filter; home_view = home; offset = 0; search->ChangeValue({});
		state_selection = 0;
		title->SetLabelText(heading); RefreshList();
	}
	wxBitmap CoverBitmap(Manifest const& manifest, wxSize size) {
		wxImage image;
		try {
			auto file = CoverFile(manifest);
			if (!file.empty()) {
				wxLogNull quiet;
				image.SetOption(wxIMAGE_OPTION_MAX_WIDTH, size.x);
				image.SetOption(wxIMAGE_OPTION_MAX_HEIGHT, size.y);
				image.LoadFile(to_wx(file));
			}
		}
		catch (std::filesystem::filesystem_error const&) { /* An offline cover uses the folder icon. */ }
		return image.IsOk() ? wxBitmap(image) : wxArtProvider::GetBitmap(wxART_FOLDER, wxART_OTHER, size);
	}
	void ShowCover() {
		cover->Show(current.has_value());
		if (!current) return;
		cover->SetBitmap(CoverBitmap(*current, FromDIP(wxSize(80, 56))));
	}
	void ChooseCover() {
		if (!current) return;
		auto expected = *current;
		auto filter = wxImage::FindHandler(wxBITMAP_TYPE_JPEG)
		            ? _("PNG and JPEG images") + "|*.png;*.jpg;*.jpeg;*.PNG;*.JPG;*.JPEG" : _("PNG images") + "|*.png;*.PNG";
		wxFileDialog picker(this, _("Choose a cover image"), {}, {}, filter, wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		auto updated = SetCover(expected, from_wx(picker.GetPath()), [](std::string const& bytes) {
			wxLogNull quiet;
			wxMemoryInputStream stream(bytes.data(), bytes.size());
			wxImage image;
			image.SetOption(wxIMAGE_OPTION_MAX_WIDTH, 128);
			image.SetOption(wxIMAGE_OPTION_MAX_HEIGHT, 128);
			return image.LoadFile(stream) && image.IsOk();
		});
		Select(std::move(updated));
	}
	void EnableSelectionActions(bool enabled) {
        writable_selection = enabled;
        dashboard->Enable(enabled && current && current->kind == Kind::Project);
        if(current) dashboard->SetLabel(to_wx(current->name));
        back->Show(parent_series && current && child_id == current->id);
    }

	void ShowEpisodes() {
		if (!current || current->kind != Kind::Series) return;
		if (writable_selection) Database().Visit(*current, "series");
		auto page = CreateWorkbenchSeries(content, *current, Roots::Resolve(*c->path).database, writable_selection,
			[this] { return LoadTemplate(TemplateDirectory(), Kind::Project).folders; },
			[this](Manifest const& s, Manifest child) {
				parent_series = Location{s.id, s.name, s.root};
				child_id = child.id;
				Run([&] { Select(std::move(child)); });
                CallAfter([this] { Run([&] { ShowActivity(WorkbenchActivityPage::Dashboard); }); });
			},
			[this](Manifest const& series) {
				if (parent_series && parent_series->id == series.id && parent_series->root == series.root &&
				    std::none_of(series.episodes.begin(), series.episodes.end(), [this](Episode const& ep) { return ep.project_id == child_id; }))
					parent_series.reset();
				if (current && current->id == series.id && current->root == series.root && current->bytes != series.bytes)
					Select(series, "series");
			}, [this](wxWindow* page) {
				content->GetSizer()->Detach(page);
				page->Hide(); ShowLanding();
				(back->IsShown() ? back : episodes)->SetFocus();
			});
		DisplayContent(page); page->SetFocus();
	}
	enum class Placed { Cancelled, Kept, Changed };
	// Settles where an opened folder is registered: a folder that moved takes over its registration once the user
	// agrees, and of two folders with the same ID the user picks one or makes the copy a separate project.
	Placed Place(Manifest& m, bool located = false) {
		PlacementCheck check;
		// An unreadable library still shows the folder; Select reports the registration error after that.
		try { check = Database().CheckPlacement(m); }
		catch (...) { return Placed::Kept; }
		auto places = _("Registered at") + "\n" + to_wx(check.registered.root) + "\n\n" + _("This folder") + "\n" + to_wx(m.root);
		if (check.state == Placement::Moved) {
			if (!located) {
				wxMessageDialog ask(this, wxString::Format(_("%s was registered at a folder that no longer holds it. Use this folder from now on?"),
				                                           to_wx(m.name)), _("Folder Moved"), wxYES_NO | wxICON_QUESTION);
				ask.SetExtendedMessage(places);
				ask.SetYesNoLabels(_("Use This Folder"), wxID_CANCEL);
				if (ask.ShowModal() != wxID_YES) return Placed::Cancelled;
			}
			Database().Relocate(m, check.registered);
			return Placed::Changed;
		}
		if (check.state == Placement::Duplicate) {
			bool project = m.kind == Kind::Project;
			wxMessageDialog ask(this, wxString::Format(_("%s is also registered at another folder that still holds it. One of the two is a copy."),
			                                           to_wx(m.name)), _("Same ID in Two Folders"),
			                    (project ? wxYES_NO | wxCANCEL : wxYES_NO) | wxICON_QUESTION);
			ask.SetExtendedMessage(places + "\n\n" + _("Using this folder moves the registration, its tasks and its history here; the other folder "
			                       "stays on disk but is no longer managed.")
			                       + (project ? "\n" + _("A separate project gets a new ID and starts without tasks.") : wxString()));
			if (project) ask.SetYesNoCancelLabels(_("Use This Folder"), _("Make It a Separate Project"), wxID_CANCEL);
			else ask.SetYesNoLabels(_("Use This Folder"), wxID_CANCEL);
			auto answer = ask.ShowModal();
			if (answer == wxID_YES) Database().Relocate(m, check.registered);
			else if (answer == wxID_NO && project) m = NewIdentity(m);
			else return Placed::Cancelled;
			return Placed::Changed;
		}
		return check.state == Placement::New ? Placed::Changed : Placed::Kept;
	}
	void Locate() {
		if (!selected_location) return;
		auto expected = *selected_location;
		wxDirDialog picker(this, wxString::Format(_("Where is %s now?"), to_wx(expected.name)), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		auto m = workbench::Open(from_wx(picker.GetPath()));
		if (m.id != expected.id) throw std::runtime_error("This folder holds a different project or series: " + m.name);
		Select(std::move(m), "home", true);
	}
	void Select(Manifest manifest, std::string const& page = "home", bool located = false) {
		auto placed = Place(manifest, located);
		if (placed == Placed::Cancelled) return;
		if (locate->IsShown()) { locate->Hide(); landing->Layout(); }
		selected_location.reset();
		current = std::move(manifest);
		details->SetLabelText(to_wx(current->name) + "  —  " + WorkbenchStatusLabel(current->metadata.status) + "\n" + to_wx(current->root)
		    + "\n" + _("Last updated") + "  " + wxDateTime(static_cast<time_t>(current->updated_at)).FormatISOCombined(' '));
		EnableSelectionActions(false);
		ShowCover();
		landing->Layout();
		Layout();
		// A registration error must leave the real manifest visible.
		Database().Visit(*current, page);
		selected_location = Database().RegisteredLocation(current->id);
		EnableSelectionActions(true);
		RefreshList();
		if (placed == Placed::Changed && current->kind == Kind::Series) {
			// A series opened for the first time here or after it moved brings its episodes along.
			auto found = Database().PlaceEpisodes(*current);
			if (found.registered || found.relocated || found.missing || found.duplicates) {
				auto text = wxString::Format(_("Episodes: %lld registered, %lld moved with the series, %lld not found, %lld also in another folder."),
				    static_cast<long long>(found.registered), static_cast<long long>(found.relocated),
				    static_cast<long long>(found.missing), static_cast<long long>(found.duplicates));
				for (auto const& note : found.notes) text += "\n" + to_wx(note);
				SetStatus(text);
			}
		}
	}
	bool CreateNew(Kind kind) {
		auto folders = LoadTemplate(TemplateDirectory(), kind).folders;
		wxDirDialog parent(this, _("Choose the parent directory"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (parent.ShowModal() != wxID_OK) return false;
		ui::TextEntryDialog name(this, _("Name of the new folder"), kind == Kind::Project ? _("New Project") : _("New Series"));
		if (name.ShowModal() != wxID_OK) return false;
		Database();
		Select(workbench::Create(from_wx(parent.GetPath()), from_wx(name.GetValue()), kind, folders));
        return true;
	}
	void RegisterExisting() {
		wxDirDialog picker(this, _("Register Existing Folder"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		Path root(from_wx(picker.GetPath()));
		if (std::filesystem::exists(root / ".aeg")) {
			auto m = Open(root);
			// A project removed from management comes back with its paused tasks; any other goes through Select.
			if (Database().CheckPlacement(m).state == Placement::Detached) Database().RegisterExisting(m);
			Select(std::move(m)); return;
		}
		ui::TextEntryDialog confirm(this, _("Add project metadata to this folder. Existing files stay in place."),
		                          _("Project display name"), to_wx(root.filename()));
		if (confirm.ShowModal() != wxID_OK) return;
		Database();
		Select(RegisterFolder(root, from_wx(confirm.GetValue()), Kind::Project, LoadTemplate(TemplateDirectory(), Kind::Project).folders));
	}
	void Remove() {
		if (!selected_location) return;
		bool project = current && current->kind == Kind::Project && current->id == selected_location->id;
		bool folder = project && (writable_selection && current && current->kind == Kind::Project);
		auto choice = ChooseWorkbenchRemoval(this, current && current->kind == Kind::Series ? _("Remove Series") : _("Remove Project"),
			wxString::Format(_("How should %s be removed?"), to_wx(selected_location->name)), {
				{"unmanage", _("Remove from this workbench only"),
				 _("The folder, its files and series membership stay. Unfinished tasks pause until it is registered again.")},
				{"trash", _("Move the project folder to the system Trash"),
				 _("The folder can be restored from the system Trash. Unfinished tasks pause."), folder},
				{"permanent", _("Permanently delete the project folder"), _("Permanent deletion is irreversible."), folder},
			}, "Workbench/Remove Project", _("Use this choice by default for projects"));
		bool confirmed = choice.value == "unmanage" ? RemoveRegistration()
		               : choice.value == "trash" ? RemoveFolder(FolderDisposition::Trash)
		               : choice.value == "permanent" && RemoveFolder(FolderDisposition::Permanent);
		if (confirmed) RememberWorkbenchRemoval("Workbench/Remove Project", choice);
	}
	// Each returns whether the user confirmed the removal.
	bool RemoveRegistration() {
		if (!selected_location) return false;
		auto target = *selected_location;
		auto pending = Database().PendingTasks(target.id);
		wxMessageDialog confirm(this, wxString::Format(_("Remove %s from this workbench?"), to_wx(target.name)),
		                        _("Remove from Workbench"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
		confirm.SetExtendedMessage(to_wx(target.root) + "\n" + _("Files and series membership are kept.")
		    + "\n" + wxString::Format(_("%lld unfinished tasks will pause until this project is registered again."), static_cast<long long>(pending)));
		confirm.SetYesNoLabels(wxID_REMOVE, wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES) return false;
		Database().Unmanage(target);
		RefreshAfterFolderChange(target);
		return true;
	}
	void RefreshAfterFolderChange(Location const& target) {
		CloseWorkbenchProjectActivity(Roots::Resolve(*c->path).database, target);
		if ((selected_location && selected_location->id == target.id && selected_location->root == target.root) ||
		    (current && current->id == target.id && current->root == target.root)) {
			current.reset(); selected_location.reset(); parent_series.reset(); child_id.clear();
			 EnableSelectionActions(false); details->SetLabelText({}); ShowCover();
		}
		offset = 0; RefreshList();
	}
	bool CheckEditor(Path const& folder, bool moving = false) {
		if (!wxGetApp().HasOpenFilesIn(folder)) return true;
		SetStatus(moving ? _("Close the open subtitles, audio or video from this folder before moving it.")
		                 : _("Close the open subtitles, audio or video from this folder before removing it."));
		return false;
	}
	void MoveFolder() {
		if (BackgroundBusy()) return;
		if (!current || !writable_selection || !CheckEditor(current->root, true)) return;
		auto expected = *current;
		wxDirDialog picker(this, wxString::Format(_("Move %s into"), to_wx(expected.name)), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		auto preview = PreviewFolderMove(expected, from_wx(picker.GetPath()));
		wxMessageDialog confirm(this, wxString::Format(_("Move %s to %s?"), to_wx(expected.name), to_wx(preview.target)),
		                        _("Move Folder"), wxYES_NO | wxICON_QUESTION);
		auto details = wxString::Format(_("%lld files"), static_cast<long long>(preview.files));
		if (!preview.episodes.empty()) details += "\n" + wxString::Format(_("%zu episodes inside the series folder move with it."), preview.episodes.size());
		if (preview.across_volumes)
			details += "\n\n" + _("The destination is on another drive. Every file is copied and checked first; the old folder is removed "
			                       "afterwards, except files that change while the move runs.");
		if (!preview.external.empty()) {
			details += "\n\n" + _("Subtitles name media outside the folder, which stays where it is:");
			for (size_t i = 0; i < preview.external.size() && i < 10; ++i) details += "\n" + to_wx(preview.external[i]);
			if (preview.external.size() > 10) details += "\n…";
		}
		confirm.SetExtendedMessage(details);
		confirm.SetYesNoLabels(_("Move"), wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES || !CheckEditor(expected.root, true)) return;
		// Their file pages watch the folders, which on Windows keeps them from moving.
		auto database = Roots::Resolve(*c->path).database;
		CloseWorkbenchProjectActivity(database, {expected.id, expected.name, expected.root});
		for (auto const& episode : preview.episodes) CloseWorkbenchProjectActivity(database, {episode.id, episode.name, episode.root});
		// The move runs in the background: copying between drives can take long, and it can be cancelled.
		Background(wxString::Format(_("Moving %s…"), to_wx(expected.name)), _("Move cancelled. The folder stays where it was."),
		           [database, preview](std::stop_token stop, Say const& say) -> Finish {
			auto outcome = Index(database).MoveFolder(preview, stop, [&](int64_t done, int64_t total) {
				say(wxString::Format(_("Moving: %lld of %lld files copied to the other drive…"),
				                     static_cast<long long>(done), static_cast<long long>(total)));
			});
			return [outcome](WorkbenchHome& home) {
				home.index.reset(); // the move went through another connection
				home.Select(outcome.moved);
				auto text = wxString::Format(_("Moved to %s."), to_wx(outcome.moved.root));
				if (!outcome.left.empty()) {
					text += "\n" + _("These changed during the move and stayed at the old place:");
					for (auto const& path : outcome.left) text += "\n" + to_wx(path);
				}
				home.SetStatus(text);
			};
		});
	}
	// ---- Work that runs in the background: moving a folder, backing up and restoring ----
	using Say = std::function<void(wxString const&)>;
	using Finish = std::function<void(WorkbenchHome&)>;
	bool BackgroundBusy() {
		if (!background.joinable()) return false;
		SetStatus(_("Wait for the running move, backup or restore to finish, or cancel it."));
		return true;
	}
	void Background(wxString const& starting, wxString const& cancelled, std::function<Finish(std::stop_token, Say const&)> work) {
		if (BackgroundBusy()) return;

		cancel_background->Show();
		Layout();
		SetStatus(starting);
		background = std::jthread([work = std::move(work), cancelled, ref = wxWeakRef<WorkbenchHome>(this)](std::stop_token stop) {
			auto last = std::chrono::steady_clock::time_point{};
			Say say = [&](wxString const& text) {
				auto now = std::chrono::steady_clock::now();
				if (now - last < std::chrono::milliseconds(200)) return;
				last = now;
				wxTheApp->CallAfter([ref, text] { if (ref) ref->SetStatus(text); });
			};
			Finish finish;
			auto report = [](wxString text) { return Finish([text](WorkbenchHome& home) { home.SetStatus(text); }); };
			try { finish = work(stop, say); }
			catch (agi::UserCancelException const&) { finish = report(cancelled); }
			catch (agi::Exception const& e) { finish = report(to_wx(e.GetMessage())); }
			catch (std::exception const& e) { finish = report(to_wx(std::string(e.what()))); }
			wxTheApp->CallAfter([ref, finish] { if (ref) ref->BackgroundEnded(finish); });
		});
	}
	void BackgroundEnded(Finish const& finish) {
		if (background.joinable()) background.join();
		cancel_background->Hide();

		Layout();
		Run([&] { finish(*this); });
	}

	// ---- Backups ----
	static wxString Size(int64_t bytes) { return wxFileName::GetHumanReadableSize(wxULongLong(static_cast<wxULongLong_t>(bytes))); }
	void BackUp() {
		if (!current || BackgroundBusy()) return;
		auto expected = *current;
		wxDialog dialog(this, wxID_ANY, wxString::Format(_("Back Up %s"), to_wx(expected.name)), wxDefaultPosition, wxDefaultSize,
		                wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER, "workbench-backup");
		auto sizer = new wxBoxSizer(wxVERTICAL);
		auto full = new ui::RadioButton(&dialog, wxID_ANY, _("Full backup: the project's files, its settings, history and covers"),
		                              wxDefaultPosition, wxDefaultSize, wxRB_GROUP, wxDefaultValidator, "workbench-backup-full");
		auto video = new ui::CheckBox(&dialog, wxID_ANY, _("Include video files"), wxDefaultPosition, wxDefaultSize, 0,
		                            wxDefaultValidator, "workbench-backup-video");
		auto light = new ui::RadioButton(&dialog, wxID_ANY, _("Light backup: settings, covers, subtitles and text only"),
		                               wxDefaultPosition, wxDefaultSize, 0, wxDefaultValidator, "workbench-backup-light");
		auto summary = new wxStaticText(&dialog, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, 0, "workbench-backup-summary");
		full->SetValue(true);
		sizer->Add(full, wxSizerFlags().Border());
		sizer->Add(video, wxSizerFlags().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(24)));
		sizer->Add(light, wxSizerFlags().Border());
		sizer->Add(summary, wxSizerFlags(1).Expand().Border());
		auto buttons = ui::DialogButtons(&dialog,wxOK | wxCANCEL);
		buttons->GetAffirmativeButton()->SetLabel(_("Back Up…"));
		sizer->Add(buttons, wxSizerFlags().Expand().Border());
		bool open = wxGetApp().HasOpenFilesIn(expected.root);
		auto update = [&] {
			video->Enable(full->GetValue());
			BackupOptions options{light->GetValue(), full->GetValue() && video->GetValue()};
			wxString text;
			try {
				auto plan = PlanBackup(expected, options);
				text = wxString::Format(_("%zu files, %s, go into the backup."), plan.files.size(), Size(plan.bytes));
				std::map<std::string, std::pair<int, int64_t>> left;
				for (auto const& item : plan.excluded) { ++left[item.reason].first; left[item.reason].second += item.size; }
				auto reason = [](std::string const& id) {
					if (id == "video") return _("video files");
					if (id == "light") return _("files a light backup leaves out");
					if (id == "snapshots") return _("automatic settings snapshots");
					if (id == "unfinished") return _("unfinished downloads and copies");
					if (id == "link") return _("links, which are not followed");
					if (id == "other_project") return _("other projects inside the folder");
					return _("other workbench files");
				};
				if (!left.empty()) text += "\n\n" + _("Left out:");
				for (auto const& [id, count] : left)
					text += "\n" + wxString::Format(_("%s: %d, %s"), reason(id), count.first, Size(count.second));
				text += "\n\n" + _("Media outside the project folder is not copied; the backup keeps only the reference to it. "
				                     "Account credentials are never in a backup.");
				if (open) text += "\n\n" + _("Subtitles open in the editor go in as last saved. Save them first to include your changes.");
				buttons->GetAffirmativeButton()->Enable();
			}
			catch (std::exception const& e) {
				text = to_wx(std::string(e.what()));
				buttons->GetAffirmativeButton()->Disable();
			}
			summary->SetLabelText(text);
			summary->Wrap(FromDIP(420));
			dialog.Fit();
		};
		for (auto radio : {full, light}) radio->Bind(wxEVT_RADIOBUTTON, [&](wxCommandEvent&) { update(); });
		video->Bind(wxEVT_CHECKBOX, [&](wxCommandEvent&) { update(); });
		update();
		dialog.SetSizerAndFit(sizer);
		if (dialog.ShowModal() != wxID_OK) return;
		BackupOptions options{light->GetValue(), full->GetValue() && video->GetValue()};
		wxDirDialog picker(this, _("Save the backup in"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		Path destination(from_wx(picker.GetPath()));
		Background(wxString::Format(_("Backing up %s…"), to_wx(expected.name)), _("Backup cancelled. Nothing was saved."),
		           [expected, options, destination](std::stop_token stop, Say const& say) -> Finish {
			auto result = WriteBackup(expected, options, destination, stop, [&](int64_t done, int64_t total) {
				say(wxString::Format(_("Backing up: %s of %s…"), Size(done), Size(total)));
			});
			return [result](WorkbenchHome& home) {
				home.SetStatus(wxString::Format(_("Backed up %lld files, %s, to %s. Every file was read back and checked."),
					static_cast<long long>(result.files), Size(result.bytes), to_wx(result.package)));
			};
		});
	}
	void RestoreFromBackup() {
		if (BackgroundBusy()) return;
		wxFileDialog picker(this, _("Restore Backup"), {}, {}, _("Workbench backups (*.zip)|*.zip"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		Path package(from_wx(picker.GetPath()));
		auto info = InspectBackup(package);
		auto blocker = Database().OriginalIdentityBlocker(info);
		auto when = wxDateTime(static_cast<time_t>(info.created_at)).Format("%Y-%m-%d %H:%M");
		wxMessageDialog ask(this, wxString::Format(_("Restore %s from its backup of %s?"), to_wx(info.name), when), _("Restore Backup"),
		                    (blocker.empty() ? wxYES_NO | wxCANCEL : wxOK | wxCANCEL) | wxICON_QUESTION);
		auto details = wxString::Format(_("%lld files, %s"), static_cast<long long>(info.files), Size(info.bytes));
		if (info.light) details += "\n" + _("A light backup: media and other files are not in it.");
		else if (!info.video) details += "\n" + _("Video files are not in it.");
		details += "\n\n" + _("It is restored into a new folder you choose; nothing existing is replaced.") + "\n";
		if (blocker.empty()) {
			details += _("Restoring with its own ID brings the project back as it was registered, for a folder that is gone. "
			             "A separate copy gets a new ID and starts without tasks.");
			ask.SetYesNoCancelLabels(_("Restore with Its Own ID"), _("Restore as a Separate Copy"), wxID_CANCEL);
		}
		else {
			details += to_wx(blocker);
			ask.SetOKCancelLabels(_("Restore as a Separate Copy"), wxID_CANCEL);
		}
		ask.SetExtendedMessage(details);
		auto answer = ask.ShowModal();
		if (answer == wxID_CANCEL) return;
		auto identity = blocker.empty() && answer == wxID_YES ? RestoreIdentity::Original : RestoreIdentity::NewCopy;
		wxDirDialog where(this, _("Restore into"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (where.ShowModal() != wxID_OK) return;
		Path parent(from_wx(where.GetPath()));
		std::string folder;
		for (int n = 1; n < 1000 && folder.empty(); ++n) {
			auto name = detail::Numbered(info.folder_name, true, n);
			if (!detail::PathOccupied(parent / name)) folder = name;
		}
		auto database = Roots::Resolve(*c->path).database;
		Background(wxString::Format(_("Restoring %s…"), to_wx(info.name)), _("Restore cancelled. Nothing was restored."),
		           [database, package, parent, folder, identity](std::stop_token stop, Say const& say) -> Finish {
			auto restored = Index(database).RestoreBackup(package, parent, folder, identity, stop, [&](int64_t done, int64_t total) {
				say(wxString::Format(_("Restoring: %s of %s…"), Size(done), Size(total)));
			});
			return [restored](WorkbenchHome& home) {
				home.index.reset();
				home.Select(restored);
				home.SetStatus(wxString::Format(_("Restored to %s. Every file was checked against the backup."), to_wx(restored.root)));
			};
		});
	}
	void LibraryBackups() {
		wxDialog dialog(this, wxID_ANY, _("Library Backups"), wxDefaultPosition, wxDefaultSize,
		                wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER, "workbench-library-backups");
		auto sizer = new wxBoxSizer(wxVERTICAL);
		auto about = new wxStaticText(&dialog, wxID_ANY, _("The library records where projects are, their tasks, downloads and accounts. "
			"It is backed up at the first start of each day, and the newest 7 of those are kept. Credentials are never in a backup: "
			"after a restore, accounts are checked or authorized again."));
		about->Wrap(FromDIP(480));
		sizer->Add(about, wxSizerFlags().Expand().Border());
		auto list = new ui::List(&dialog, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(480, 220)), wxLC_REPORT | wxLC_SINGLE_SEL);
		list->SetName("workbench-library-backup-list");
		list->AppendColumn(_("Made"), wxLIST_FORMAT_LEFT, FromDIP(170));
		list->AppendColumn(_("Kind"), wxLIST_FORMAT_LEFT, FromDIP(170));
		list->AppendColumn(_("Size"), wxLIST_FORMAT_RIGHT, FromDIP(100));
		sizer->Add(list, wxSizerFlags(1).Expand().Border());
		auto message = new wxStaticText(&dialog, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, 0, "workbench-library-backup-status");
		sizer->Add(message, wxSizerFlags().Expand().Border());
		auto row = new wxBoxSizer(wxHORIZONTAL);
		auto now = new ui::Button(&dialog, wxID_ANY, _("Back Up Now"), wxDefaultPosition, wxDefaultSize, 0, wxDefaultValidator, "workbench-library-backup-now");
		auto restore = new ui::Button(&dialog, wxID_ANY, _("Restore Selected…"), wxDefaultPosition, wxDefaultSize, 0, wxDefaultValidator, "workbench-library-restore");
		row->Add(now, wxSizerFlags().Border(wxRIGHT));
		row->Add(restore);
		row->AddStretchSpacer();
		row->Add(new ui::Button(&dialog, wxID_CLOSE, _("Close")));
		sizer->Add(row, wxSizerFlags().Expand().Border());
		std::vector<workbench::LibraryBackup> backups;
		auto fill = [&] {
			list->DeleteAllItems();
			backups = Database().LibraryBackups();
			for (size_t i = 0; i < backups.size(); ++i) {
				auto const& b = backups[i];
				auto kind = b.kind == "daily" ? _("Daily") : b.kind == "manual" ? _("Made by hand")
				          : b.kind == "before-restore" ? _("Before a restore") : _("Before an upgrade");
				long item = list->InsertItem(static_cast<long>(i), wxDateTime(static_cast<time_t>(b.created_at)).Format("%Y-%m-%d %H:%M:%S"));
				list->SetItem(item, 1, kind);
				list->SetItem(item, 2, Size(b.bytes));
			}
			restore->Enable(list->GetFirstSelected() != -1);
		};
		auto attempt = [&](auto action) {
			try { action(); }
			catch (agi::Exception const& e) { message->SetLabelText(to_wx(e.GetMessage())); }
			catch (std::exception const& e) { message->SetLabelText(to_wx(std::string(e.what()))); }
		};
		list->Bind(wxEVT_LIST_ITEM_SELECTED, [&](wxListEvent&) { restore->Enable(); });
		list->Bind(wxEVT_LIST_ITEM_DESELECTED, [&](wxListEvent&) { restore->Disable(); });
		now->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
			attempt([&] {
				auto made = Database().BackupLibrary("manual");
				fill();
				message->SetLabelText(wxString::Format(_("Backed up to %s."), to_wx(made.file.parent_path())));
			});
		});
		restore->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
			auto selected = list->GetFirstSelected();
			if (selected < 0 || static_cast<size_t>(selected) >= backups.size()) return;
			auto chosen = backups[static_cast<size_t>(selected)];
			wxMessageDialog ask(&dialog, wxString::Format(_("Replace the library with its backup of %s?"), list->GetItemText(selected)),
			                    _("Restore Library"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
			ask.SetExtendedMessage(_("The library as it is now is backed up first. Downloads stop; projects registered since the "
			                         "backup are no longer listed until they are registered again; accounts must be checked again."));
			ask.SetYesNoLabels(_("Restore"), wxID_CANCEL);
			if (ask.ShowModal() != wxID_YES) return;
			attempt([&] {
				if (auto center = wxWindow::FindWindowByName("workbench-downloads")) center->Close(true);
				WorkbenchDownloadQueue::ShutdownAll();
				Database().RestoreLibrary(chosen.file);
				index.reset();
				offset = 0;
				RefreshList();
				fill();
				message->SetLabelText(_("The library was restored. Check the accounts before downloading with them."));
			});
		});
		dialog.Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { dialog.EndModal(wxID_CLOSE); }, wxID_CLOSE);
		attempt(fill);
		dialog.SetSizerAndFit(sizer);
		dialog.ShowModal();
	}
	bool RemoveFolder(FolderDisposition mode) {
		if (BackgroundBusy()) return false;
		if (!selected_location || !current || current->kind != Kind::Project || !(writable_selection && current && current->kind == Kind::Project)) return false;
		if (!CheckEditor(selected_location->root)) return false;
		auto preview = Database().PreviewFolderRemoval(*selected_location);
		bool trash = mode == FolderDisposition::Trash;
		auto action = trash ? _("Move to Trash") : _("Permanently Delete");
		wxMessageDialog confirm(this,
			trash ? wxString::Format(_("Move the folder for %s to the system Trash?"), to_wx(preview.project.name))
			      : wxString::Format(_("Permanently delete the folder for %s?"), to_wx(preview.project.name)),
			action, wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
		auto details = to_wx(preview.project.root) + "\n\n"
			+ _("File count") + wxString::Format("  %lld\n", static_cast<long long>(preview.files))
			+ wxString::Format(_("%lld unfinished tasks will pause until this project is registered again."),
				static_cast<long long>(preview.tasks)) + "\n";
		if (preview.series) {
			auto const& episodes = preview.series->episodes;
			auto episode = std::find_if(episodes.begin(), episodes.end(), [&](Episode const& item) {
				return item.project_id == preview.project.id;
			});
			if (episode == episodes.end()) throw std::runtime_error("The series episode changed.");
			details += wxString::Format(_("Episode %s will be removed from the series %s."),
				to_wx(episode->label), to_wx(preview.series->name));
		}
		else details += _("This is an independent project.");
		if (!trash) details += "\n\n" + _("Permanent deletion is irreversible.");
		confirm.SetExtendedMessage(details);
		confirm.SetYesNoLabels(action, wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES || !CheckEditor(preview.project.root)) return false;
		// Its file page watches and scans the folder, and on Windows the watch keeps the folder from being moved.
		CloseWorkbenchProjectActivity(Roots::Resolve(*c->path).database, preview.location);
		try {
			Database().RemoveFolder(preview, mode, [trash](Path const& path) {
				if (trash) TrashFolder(path);
				else std::filesystem::remove_all(path);
			});
		}
		catch (...) {
			RefreshFolderRemovals();
			throw;
		}
		RefreshAfterFolderChange(preview.location);
		return true;
	}
	void ConfirmRemovedFolder() {
		auto pending = Database().UncertainFolderRemovals();
		if (pending.empty()) { RefreshFolderRemovals(); return; }
		size_t choice = 0;
		if (pending.size() > 1) {
			wxArrayString labels;
			for (auto const& location : pending) labels.Add(to_wx(location.name) + "  —  " + to_wx(location.root));
			ui::SingleChoiceDialog select(this, _("Choose a folder to verify."), _("Confirm Folder Removal"), labels);
			if (select.ShowModal() != wxID_OK) return;
			choice = select.GetSelection();
		}
		auto const& target = pending.at(choice);
		auto recovery = Database().FolderRecovery(target);
		if (!recovery) { RefreshFolderRemovals(); return; }
		auto paths = _("Original project folder") + "\n" + to_wx(target.root);
		if (!recovery->staged.empty())
			paths += "\n\n" + _("Staging folder") + "\n" + to_wx(recovery->staged);
		if (recovery->can_restore) {
			auto action = _("Restore Remaining Files");
			wxMessageDialog restore(this, _("Return the remaining files to the original project folder?"),
				action, wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
			restore.SetExtendedMessage(paths + "\n\n" + _("Restoring recovers only the files still in the staging folder."));
			restore.SetYesNoLabels(action, wxID_CANCEL);
			if (restore.ShowModal() != wxID_YES) return;
			Database().RestoreFolderRemainder(target);
			RefreshAfterFolderChange(target);
			SetStatus(_("Remaining files restored to the original project folder."));
			return;
		}
		if (!recovery->can_confirm) {
			wxMessageDialog repair(this, _("Check these paths to resolve the interrupted folder removal."),
				_("Interrupted Folder Removal"), wxOK | wxICON_WARNING);
			repair.SetExtendedMessage(paths);
			repair.ShowModal();
			return;
		}
		bool trash = recovery->staged.empty();
		wxMessageDialog confirm(this,
			trash ? _("Confirm that this folder was moved to the system Trash.")
			      : _("Confirm that the permanent deletion is complete."),
			_("Confirm Folder Removal"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
		if (trash) paths += "\n\n" + _("Check the system Trash for this folder before confirming.");
		confirm.SetExtendedMessage(paths + "\n\n"
			+ _("Confirmation updates the workbench, pauses unfinished tasks, and updates the series episode list if applicable."));
		confirm.SetYesNoLabels(_("Confirm Removal"), wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES) return;
		Database().ConfirmFolderRemoval(target);
		RefreshAfterFolderChange(target);
	}
	bool OpenFolder() {
		wxDirDialog picker(this, _("Open Project or Series"), {}, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return false;
        Select(workbench::Open(from_wx(picker.GetPath())));return true;
	}
	void ImportEditorPreferences() {
		wxFileDialog file(this, _("Choose an older Aegisub configuration"), {}, "config.json",
		                  "JSON (*.json)|*.json", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		if (file.ShowModal() != wxID_OK) return;
		auto preview = PreviewPreferences(from_wx(file.GetPath()), c->path->Decode("?user/config.json"), *config::opt);
		if (preview.choices.empty()) {
			SetStatus(_("This file has no different supported editor preferences."));
			return;
		}
		wxArrayString choices;
		for (auto const& change : preview.choices)
			choices.Add(to_wx(change.key) + "  —  " + (change.incoming ? _("Enabled") : _("Disabled")));
		auto message = _("Select the editor preferences to import.") + "\n" + to_wx(preview.source) + "\n→ " + to_wx(preview.destination);
		ui::MultiChoiceDialog select(this, message, _("Import Editor Preferences"), choices);
		if (select.ShowModal() != wxID_OK || select.GetSelections().empty()) return;
		auto selection = select.GetSelections();
		auto backup = ImportPreferences(preview, {selection.begin(), selection.end()}, *config::opt);
		SetStatus(backup.empty() ? _("Selected preferences imported.") : _("Previous configuration saved to") + "\n" + to_wx(backup));
	}
	void EditTemplate() {
		wxArrayString kinds;
		kinds.Add(_("Project"));
		kinds.Add(_("Series"));
		ui::SingleChoiceDialog select(this, _("Choose a directory template"), _("Directory Templates"), kinds);
		if (select.ShowModal() != wxID_OK) return;
		auto kind = select.GetSelection() == 0 ? Kind::Project : Kind::Series;
		auto directory = TemplateDirectory();
		auto original = LoadTemplate(directory, kind);
		wxDialog dialog(this, wxID_ANY, _("Directory Templates"));
		auto box = new wxBoxSizer(wxVERTICAL);
		auto grid = new wxFlexGridSizer(2, FromDIP(6), FromDIP(12));
		grid->AddGrowableCol(1);
		std::map<std::string, ui::TextInput*> fields;
		std::map<std::string, wxString> const labels{{"audio", _("Audio")}, {"video", _("Video")}, {"subtitles", _("Subtitles")},
			{"translations", _("Translations")}, {"exports", _("Exports")}, {"episodes", _("Episodes")}};
		for (auto const& [role, path] : original.folders) {
			grid->Add(new wxStaticText(&dialog, wxID_ANY, labels.at(role)), wxSizerFlags().CenterVertical());
			auto field = new ui::TextInput(&dialog, wxID_ANY, to_wx(path));
			fields.emplace(role, field);
			grid->Add(field, wxSizerFlags().Expand());
		}
		box->Add(grid, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(12)));
		auto files = new wxBoxSizer(wxHORIZONTAL);
		auto import = new ui::Button(&dialog, wxID_ANY, _("Import Template…"));
		auto share = new ui::Button(&dialog, wxID_ANY, _("Export Template…"));
		files->Add(import);
		files->Add(share, wxSizerFlags().Border(wxLEFT, FromDIP(6)));
		box->Add(files, wxSizerFlags().Border(wxLEFT | wxRIGHT, FromDIP(12)));
		auto values = [&] {
			Folders edited;
			for (auto const& [role, field] : fields) edited.emplace(role, from_wx(field->GetValue()));
			return edited;
		};
		auto attempt = [&](auto action) {
			try { action(); return true; }
			catch (agi::Exception const& e) { wxMessageBox(to_wx(e.GetMessage()), _("Directory Templates"), wxOK | wxICON_ERROR, &dialog); }
			catch (std::exception const& e) { wxMessageBox(to_wx(std::string(e.what())), _("Directory Templates"), wxOK | wxICON_ERROR, &dialog); }
			return false;
		};
		import->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
			wxFileDialog file(&dialog, _("Import Template…"), {}, {}, "JSON (*.json)|*.json", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
			if (file.ShowModal() == wxID_OK) attempt([&] {
				auto incoming = ImportTemplate(from_wx(file.GetPath()), kind);
				for (auto const& [role, path] : incoming) fields.at(role)->ChangeValue(to_wx(path));
			});
		});
		share->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
			wxFileDialog file(&dialog, _("Export Template…"), {}, kind == Kind::Project ? "project-template.json" : "series-template.json",
			                  "JSON (*.json)|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
			if (file.ShowModal() == wxID_OK) attempt([&] { ExportTemplate(from_wx(file.GetPath()), kind, values()); });
		});
		box->Add(ui::DialogButtons(&dialog,wxOK | wxCANCEL), wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		dialog.SetSizerAndFit(box);
		while (dialog.ShowModal() == wxID_OK)
			if (attempt([&] { SaveTemplate(directory, kind, values(), original); })) return;
	}
	void ShowLanding() {
		for (auto child : content->GetChildren()) child->Hide();
		landing->Show();
		for (auto button : nav_buttons) button->SetActive(button == nav_library);
		content->Layout(); Layout();
	}
	void DisplayContent(wxWindow* page) {
		for (auto child : content->GetChildren()) child->Hide();
		if (!content->GetSizer()->GetItem(page)) content->GetSizer()->Add(page, 1, wxEXPAND);
		page->Show(); content->Layout(); Layout();
	}
	void ShowAppearance() {
		if (appearance_page) { DisplayContent(appearance_page); return; }
		auto panel = new wxScrolledWindow(content,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxVSCROLL|wxBORDER_NONE);
		appearance_page=panel;panel->SetName("workbench-appearance");panel->SetScrollRate(0,FromDIP(12));
		auto layout=new wxBoxSizer(wxVERTICAL);auto heading=new wxStaticText(panel,wxID_ANY,_("Appearance"));ui::Heading(heading);layout->Add(heading,0,wxBOTTOM,FromDIP(22));
		auto row=[&](wxString const& label,wxString const& help,char const* option,char const* name,std::vector<std::pair<int,wxString>> values) {
			auto card=new ui::Card(panel);auto line=new wxBoxSizer(wxHORIZONTAL);auto description=new wxBoxSizer(wxVERTICAL);auto title=new wxStaticText(card,wxID_ANY,label);ui::Heading(title,11);description->Add(title,0,wxBOTTOM,FromDIP(4));auto hint=new wxStaticText(card,wxID_ANY,help);hint->SetForegroundColour(ui::Colours().dim);description->Add(hint,0,wxEXPAND);line->Add(description,1,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(18));
			auto choice=new ui::Choice(card,wxID_ANY);choice->SetName(name);int current=ui::Preference(option,0),selection=0;for(size_t i=0;i<values.size();++i){choice->Append(values[i].second);if(values[i].first==current)selection=static_cast<int>(i);}choice->SetSelection(selection);line->Add(choice,0,wxALIGN_CENTER_VERTICAL);
			choice->Bind(wxEVT_CHOICE,[this,choice,option,values](wxCommandEvent&) { Run([&] {auto setting=OPT_SET(option);auto previous=setting->GetInt();setting->SetInt(values.at(choice->GetSelection()).first);try{config::opt->Flush();}catch(...){setting->SetInt(previous);throw;}ui::RefreshStyle(this);}); });
			auto padding=new wxBoxSizer(wxVERTICAL);padding->Add(line,1,wxEXPAND|wxALL,FromDIP(18));card->SetSizer(padding);layout->Add(card,0,wxEXPAND|wxBOTTOM,FromDIP(10));
		};
		row(_("Application mode"),_("Choose light, dark, or follow the system appearance."),"App/Theme","workbench-appearance-theme",{{0,_("Follow system")},{1,_("Light")},{2,_("Dark")}});
		row(_("Accent colour"),_("Used for selected navigation, buttons and active states."),"Workbench/Appearance/Accent","workbench-appearance-accent",{{0,_("Blue")},{1,_("Purple")},{2,_("Green")},{3,_("Amber")}});
		row(_("List density"),_("Choose comfortable or compact project and file rows."),"Workbench/Appearance/Density","workbench-appearance-density",{{0,_("Comfortable")},{1,_("Compact")}});
		row(_("Corner radius"),_("Adjust the corners of workbench cards and controls."),"Workbench/Appearance/Radius","workbench-appearance-radius",{{8,_("Standard")},{12,_("Soft")},{4,_("Square")}});
		auto actions=new wxBoxSizer(wxHORIZONTAL);auto editor=new ui::Button(panel,wxID_ANY,_("Settings"));editor->SetName("workbench-editor-settings");editor->SetTone(ui::Tone::Subtle);editor->Bind(wxEVT_BUTTON,[this](wxCommandEvent&){cmd::call("app/options",c);});actions->Add(editor);layout->Add(actions,0,wxTOP,FromDIP(10));
		auto padding=new wxBoxSizer(wxVERTICAL);padding->Add(layout,1,wxEXPAND|wxALL,FromDIP(28));panel->SetSizer(padding);ui::Style(panel);DisplayContent(panel);
	}

	void ToolsMenu(wxWindow* anchor) {
		ui::Menu(anchor, {
			{_("Open Subtitles..."), [this] { cmd::call("subtitle/open",c); }},
            {_("Accounts"), [this] { Run([&] { ShowWorkbenchAccounts(this, Roots::Resolve(*c->path).database); }); }},
			{_("Download Tools"), [this] { Run([&] { ShowWorkbenchTools(this); }); }},
			{_("Directory Templates"), [this] { Run([&] { EditTemplate(); }); }},
			{_("Choose Template Library Folder"), [this] { Run([&] {
				wxDirDialog picker(this, _("Choose Template Library Folder"), to_wx(TemplateDirectory()), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
				if (picker.ShowModal() != wxID_OK) return;
				auto path = from_wx(picker.GetPath()); LoadTemplate(path, Kind::Project); LoadTemplate(path, Kind::Series);
				auto option = OPT_SET("Path/Workbench Templates"); auto previous = option->GetString(); auto relative=Path(path).lexically_relative(c->path->Decode("?user"));option->SetString(!relative.empty()&&*relative.begin()!=".."?(Path("?user")/relative).generic_string():path);
				try { config::opt->Flush(); } catch (...) { option->SetString(previous); throw; }
			}); }},
			{_("Registration Tasks"), [this] { Run([&] { ShowActivity(WorkbenchActivityPage::Tasks); }); }},
			{_("Restore Backup…"), [this] { Run([&] { RestoreFromBackup(); }); }},
			{_("Library Backups"), [this] { Run([&] { LibraryBackups(); }); }},
			{_("Import Editor Preferences"), [this] { Run([&] { ImportEditorPreferences(); }); }},
			{_("New Window"), [this] { cmd::call("app/new_window", c); }}
		});
	}
	void ProjectMenu(wxWindow* anchor) {
		ui::Menu(anchor, {
			{_("Rename Project or Series"), [this] { Run([&] { auto expected=*current;ui::TextEntryDialog dialog(this,_("Display name"),_("Rename Project or Series"),to_wx(expected.name));if(dialog.ShowModal()==wxID_OK)Select(workbench::Rename(expected,from_wx(dialog.GetValue()))); }); }, writable_selection},
            {_("Project Details"), [this] { Run([&] { if (auto changed = EditWorkbenchMetadata(this, *current)) Select(std::move(*changed)); }); }, writable_selection},
			{_("Choose Cover…"), [this] { Run([&] { ChooseCover(); }); }, writable_selection},
			{_("Move Folder…"), [this] { Run([&] { MoveFolder(); }); }, writable_selection && !background.joinable()},
			{_("Back Up…"), [this] { Run([&] { BackUp(); }); }, writable_selection},
			{_("Open Project Folder"), [this] { Run([&] { if (!wxLaunchDefaultApplication(to_wx(current->root))) throw std::runtime_error("Could not open project folder."); }); }, writable_selection},
			{_("Remove…"), [this] { Run([&] { Remove(); }); }, selected_location.has_value()}
		});
	}
public:
	WorkbenchHome(wxWindow *parent, agi::Context *context, wxWindow *&editor_button)
	: wxPanel(parent), c(context) {
		SetName("workbench-home"); SetBackgroundColour(ui::Colours().mica);
		auto outer = new wxBoxSizer(wxHORIZONTAL);
		auto sidebar = new wxPanel(this, wxID_ANY); sidebar->SetName("workbench-sidebar"); sidebar->SetBackgroundColour(ui::Colours().mica); sidebar->SetMinSize(FromDIP(wxSize(220,-1)));
		auto navigation = new wxBoxSizer(wxVERTICAL);
		auto section = new wxStaticText(sidebar, wxID_ANY, _("Workbench")); section->SetForegroundColour(ui::Colours().dim);
		navigation->Add(section, 0, wxALL, FromDIP(12));
		auto nav = [&](wxString const& label, wxString const& glyph, char const* name, auto action) {
			auto button = new ui::Button(sidebar, wxID_ANY, label); button->SetName(name); button->SetToolTip(label); button->SetGlyph(glyph); button->SetTone(ui::Tone::Navigation);
			button->Bind(wxEVT_BUTTON, [this, action, button](wxCommandEvent&) { Run(action); if(button->GetName()!="workbench-nav-search")for(auto item:nav_buttons)item->SetActive(item==button); });
			navigation->Add(button, 0, wxEXPAND | wxBOTTOM, FromDIP(3)); nav_buttons.push_back(button); return button;
		};
		nav_library = nav(_("All Projects"), "projects", "workbench-nav-home", [this] { ShowLanding(); Browse(LibraryView::All, true, _("All Projects")); }); nav_library->SetActive(true);
		nav(_("Download Center"), "arrow_down_stop", "workbench-nav-downloads", [this] { DisplayContent(CreateWorkbenchDownloads(content, c, Roots::Resolve(*c->path).database)); });
		nav(_("Search…"), "find_button", "workbench-nav-search", [this] { SearchEverything(); });
		navigation->AddSpacer(FromDIP(20));
		auto current_label = new wxStaticText(sidebar, wxID_ANY, _("Recently Opened")); current_label->SetForegroundColour(ui::Colours().dim); navigation->Add(current_label,0,wxALL,FromDIP(12));
		episodes = nav(_("Series Projects"), "open_toolbutton", "workbench-nav-series", [this] { if(current && current->kind==Kind::Series) ShowEpisodes(); else { ShowLanding(); Browse(LibraryView::Series,false,_("Series Projects")); } });
		dashboard = nav(_("Project Overview"), "new_window_menu", "workbench-dashboard", [this] { ShowActivity(WorkbenchActivityPage::Dashboard); }); dashboard->Disable();
		back = nav(_("Back to Series"), "back", "workbench-back-series", [this] { if(!parent_series)return; auto s=Open(parent_series->root);if(s.id!=parent_series->id)throw std::runtime_error("The series at this location changed.");Select(std::move(s));ShowEpisodes(); }); back->Hide();
		nav(_("Recently Opened"), "open_timecodes_menu", "workbench-nav-recent", [this] { ShowLanding(); Browse(LibraryView::Recent,false,_("Recently Opened")); });
		navigation->AddStretchSpacer();
		auto tools = new ui::Button(sidebar,wxID_ANY,_("Tools and Settings"));tools->SetTone(ui::Tone::Navigation);tools->SetGlyph("options_button");tools->SetName("workbench-tools-section");tools->Bind(wxEVT_BUTTON,[this,tools](wxCommandEvent&){ToolsMenu(tools);});navigation->Add(tools,0,wxEXPAND|wxBOTTOM,FromDIP(4));
		auto settings = new ui::Button(sidebar,wxID_ANY,_("Settings"));settings->SetTone(ui::Tone::Navigation);settings->SetGlyph("properties_toolbutton");settings->SetName("workbench-nav-appearance");settings->Bind(wxEVT_BUTTON,[this](wxCommandEvent&){Run([&]{ShowAppearance();});});navigation->Add(settings,0,wxEXPAND);
		sidebar->SetSizer(navigation); outer->Add(sidebar,0,wxEXPAND|wxALL,FromDIP(8));
		content = new ui::Card(this,true);content->SetName("workbench-content");content->SetSizer(new wxBoxSizer(wxVERTICAL));outer->Add(content,1,wxEXPAND|wxTOP,FromDIP(8));
		auto scroller = new wxScrolledWindow(content,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxVSCROLL|wxTAB_TRAVERSAL|wxBORDER_NONE);scroller->SetScrollRate(0,FromDIP(12));landing=scroller;landing->SetBackgroundColour(ui::Colours().layer);
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto add = [&](wxWindow* host, wxSizer* row, wxString const& label, char const* name, auto action, ui::Tone tone=ui::Tone::Normal) {
			auto button=new ui::Button(host,wxID_ANY,label);button->SetName(name);button->SetTone(tone);button->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&){Run(action);});row->Add(button,0,wxRIGHT,FromDIP(8));return button;
		};
		auto heading = new wxBoxSizer(wxHORIZONTAL);title=new wxStaticText(landing,wxID_ANY,_("All Projects"));ui::Heading(title);heading->Add(title,1,wxALIGN_CENTER_VERTICAL);
		editor_button=add(landing,heading,_("Open Editor"),"workbench-open-editor",[this]{c->frame->ShowEditor();},ui::Tone::Subtle);
		add(landing,heading,_("Open Project or Series"),"workbench-open-project",[this]{if(OpenFolder() && current){if(current->kind==Kind::Series)ShowEpisodes();else ShowActivity(WorkbenchActivityPage::Dashboard);}});
		auto create=add(landing,heading,_("New Project"),"workbench-create-project",[]{},ui::Tone::Primary);
		create->Bind(wxEVT_BUTTON,[this,create](wxCommandEvent&){ui::Menu(create,{{_("New Project"),[this]{Run([&]{if(CreateNew(Kind::Project))ShowActivity(WorkbenchActivityPage::Dashboard);});}},{_("New Series"),[this]{Run([&]{if(CreateNew(Kind::Series))ShowEpisodes();});}},{_("Register Existing Folder"),[this]{Run([&]{RegisterExisting();});}}});});
		layout->Add(heading,0,wxEXPAND|wxBOTTOM,FromDIP(20));
		auto resume_card=new ui::Card(landing);auto visits=new wxBoxSizer(wxHORIZONTAL);last_project=new wxStaticText(resume_card,wxID_ANY,_("Recently Opened"),wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);last_project->SetMinSize(FromDIP(wxSize(120,-1)));visits->Add(last_project,1,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(12));
		resume=add(resume_card,visits,_("Continue Last Project"),"workbench-resume-project",[this]{auto last=Database().List(0,1,LibraryView::Recent);if(!last.empty())OpenLocation(last.front(),true);});visits->AddSpacer(FromDIP(4));auto padded=new wxBoxSizer(wxVERTICAL);padded->Add(visits,1,wxEXPAND|wxALL,FromDIP(18));resume_card->SetSizer(padded,false);layout->Add(resume_card,0,wxEXPAND|wxBOTTOM,FromDIP(22));
		auto find=new wxBoxSizer(wxHORIZONTAL);auto all=new wxStaticText(landing,wxID_ANY,_("All Projects"));ui::Heading(all,11);find->Add(all,1,wxALIGN_CENTER_VERTICAL);search=new ui::TextInput(landing,wxID_ANY,{},wxDefaultPosition,FromDIP(wxSize(280,32)),wxBORDER_SIMPLE);search->SetName("workbench-project-search");search->SetDescriptiveText(_("Search by project name or folder"));search->Bind(wxEVT_TEXT,[this](wxCommandEvent&){Run([&]{offset=0;RefreshList();});});find->Add(search,0,wxALIGN_CENTER_VERTICAL);layout->Add(find,0,wxEXPAND|wxBOTTOM,FromDIP(10));
		auto filters=new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);std::vector<wxString> state_names{_("All statuses")};for(auto state:{"todo","doing","review","done","paused"})state_names.push_back(WorkbenchStatusLabel(state));
		for(size_t i=0;i<state_names.size();++i){auto chip=add(landing,filters,state_names[i],("workbench-filter-"+std::to_string(i)).c_str(),[this,i]{state_selection=static_cast<int>(i);offset=0;RefreshList();},ui::Tone::Chip);filter_buttons.push_back(chip);}
		layout->Add(filters,0,wxEXPAND|wxBOTTOM,FromDIP(14));
		list=new ui::List(landing);list->SetName("workbench-projects");list->open_on_name=true;list->toggle=[this](long row){if(row<0||size_t(row)>=locations.size())return;auto id=locations[row].id;if(expanded_series.contains(id))expanded_series.erase(id);else expanded_series.insert(id);Run([&]{RefreshList();});};list->SetMinSize(FromDIP(wxSize(-1,240)));list->AppendColumn(_("Project"),wxLIST_FORMAT_LEFT,FromDIP(350));list->AppendColumn(_("Production status"),wxLIST_FORMAT_LEFT,FromDIP(140));list->AppendColumn(_("Last updated"),wxLIST_FORMAT_LEFT,FromDIP(145));
		list->Bind(wxEVT_LIST_ITEM_SELECTED,[this](wxListEvent& e){auto i=e.GetIndex();if(i>=0&&size_t(i)<locations.size())Run([&]{OpenLocation(locations[i],false);});});
		list->Bind(wxEVT_LIST_ITEM_ACTIVATED,[this](wxListEvent& e){auto i=e.GetIndex();if(i>=0&&size_t(i)<locations.size())Run([&]{OpenLocation(locations[i],false);if(current&&current->kind==Kind::Series)ShowEpisodes();else ShowActivity(WorkbenchActivityPage::Dashboard);});});
		list->Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent&){ProjectMenu(list);});layout->Add(list,1,wxEXPAND);
		auto footer=new wxBoxSizer(wxHORIZONTAL);previous=add(landing,footer,_("Previous"),"workbench-previous",[this]{offset=std::max(0,offset-page_size);RefreshList();},ui::Tone::Subtle);next=add(landing,footer,_("Next"),"workbench-next",[this]{offset+=page_size;RefreshList();},ui::Tone::Subtle);add(landing,footer,_("Refresh"),"workbench-refresh",[this]{index.reset();offset=0;RefreshList();},ui::Tone::Subtle);registration_tasks=add(landing,footer,_("Registration Tasks"),"workbench-tasks",[this]{ShowActivity(WorkbenchActivityPage::Tasks);},ui::Tone::Subtle);footer->AddStretchSpacer();
		add(landing,footer,_("Project Details and Management"),"workbench-project-management",[this]{auto focus=FindFocus();ProjectMenu(focus?focus:list);},ui::Tone::Subtle);layout->Add(footer,0,wxEXPAND|wxTOP,FromDIP(8));
		unfinished=new wxStaticText(landing,wxID_ANY,{});unfinished->SetName("workbench-unfinished");layout->Add(unfinished,0,wxEXPAND|wxTOP,FromDIP(4));
		auto repair=new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);locate=add(landing,repair,_("Locate Folder…"),"workbench-locate-folder",[this]{Locate();});locate->Hide();confirm_removal=add(landing,repair,_("Review Interrupted Folder Removal…"),"workbench-confirm-folder-removal",[this]{ConfirmRemovedFolder();});confirm_removal->Hide();layout->Add(repair,0,wxEXPAND);
		// Selection diagnostics remain available without filling the project table with metadata.
		details=new wxStaticText(landing,wxID_ANY,{},wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);details->SetName("workbench-project-details");details->SetForegroundColour(ui::Colours().dim);auto selection_row=new wxBoxSizer(wxHORIZONTAL);cover=new wxStaticBitmap(landing,wxID_ANY,wxNullBitmap);cover->SetName("workbench-cover");cover->Hide();selection_row->Add(cover,0,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(10));selection_row->Add(details,1,wxALIGN_CENTER_VERTICAL);layout->Add(selection_row,0,wxEXPAND|wxTOP,FromDIP(8));
		auto padded_layout=new wxBoxSizer(wxVERTICAL);padded_layout->Add(layout,1,wxEXPAND|wxALL,FromDIP(28));landing->SetSizer(padded_layout);content->GetSizer()->Add(landing,1,wxEXPAND);
		auto root_layout = new wxBoxSizer(wxVERTICAL);root_layout->Add(outer,1,wxEXPAND);
		auto progress_row = new wxBoxSizer(wxHORIZONTAL);
		status=new wxStaticText(this,wxID_ANY,{});status->SetName("workbench-status");status->SetForegroundColour(ui::Colours().red);status->Hide();progress_row->Add(status,1,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(8));
		cancel_background=add(this,progress_row,_("Cancel"),"workbench-cancel-background",[this]{background.request_stop();SetStatus(_("Cancelling…"));});cancel_background->Hide();root_layout->Add(progress_row,0,wxEXPAND|wxLEFT|wxRIGHT,FromDIP(16));SetSizer(root_layout);
		Bind(wxEVT_SIZE,[this,sidebar](wxSizeEvent& event){bool compact=GetClientSize().x<FromDIP(1000);if(compact!=sidebar_compact){sidebar_compact=compact;sidebar->SetMinSize(FromDIP(wxSize(compact?54:220,-1)));for(auto child:sidebar->GetChildren()){if(auto button=dynamic_cast<ui::Button*>(child))button->SetMinSize(FromDIP(wxSize(compact?38:-1,36)));else child->Show(!compact);}Layout();}event.Skip();});
        EnableSelectionActions(false);ui::Style(this);Run([this]{RefreshList();});
	}

};
}

wxWindow *CreateWorkbenchHome(wxWindow *parent, agi::Context *context, wxWindow *&editor_button) {
	return new WorkbenchHome(parent, context, editor_button);
}
