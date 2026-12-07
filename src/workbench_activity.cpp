// SPDX-License-Identifier: ISC
#include "workbench_activity.h"
#include "workbench_ui.h"
#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include "compat.h"
#include "workbench_history.h"
#include "workbench_internal.h"
#include "workbench_metadata.h"
#include "workbench_monitor.h"
#include "workbench_removal.h"
#include "workbench_trash.h"
#include "include/aegisub/context.h"
#include "frame_main.h"
#include "main.h"
#include "project.h"
#include "subs_controller.h"

#include <libaegisub/exception.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/collpane.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/fswatcher.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/richmsgdlg.h>
#include <wx/srchctrl.h>
#include <wx/utils.h>
#include <wx/textdlg.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/scrolwin.h>
#include <wx/stattext.h>
#include <wx/timer.h>
#include <wx/wrapsizer.h>
#include <wx/utils.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <set>
#include <thread>

namespace {
using namespace workbench;
namespace ui = workbench::ui;
using namespace workbench::detail;
constexpr int page_size = 50;

wxString StateLabel(std::string const& value) {
	if (value == "queued") return _("Queued");
	if (value == "paused_project") return _("Paused until the project is registered again");
	if (value == "registering") return _("Registering");
	if (value == "resolving") return _("Checking");
	if (value == "running") return _("Downloading");
	if (value == "postprocessing") return _("Processing");
	if (value == "verifying") return _("Verifying");
	if (value == "awaiting_assignment") return _("Downloaded, waiting for a project");
	if (value == "archiving") return _("Putting into the project");
	if (value == "failed") return _("Failed");
	if (value == "interrupted") return _("Interrupted");
	if (value == "needs_attention") return _("Needs attention");
	if (value == "cancelled") return _("Cancelled");
	if (value == "succeeded") return _("Completed");
	if (value == "none") return _("Awaiting verification");
	if (value == "archived") return _("Verified in project");
	if (value == "registered") return _("Registered");
	if (value == "released") return _("Registration removed");
	return to_wx(value);
}

// Rows come from the dialog, so a folder of many thousands of entries lists without copying them into the control.
using FileList = ui::List;

class FileDrop final : public wxFileDropTarget {
	std::function<void(wxArrayString const&)> handle;
public:
	explicit FileDrop(std::function<void(wxArrayString const&)> h) : handle(std::move(h)) {}
	bool OnDropFiles(wxCoord, wxCoord, wxArrayString const& names) override { handle(names); return true; }
};

struct FileRow {
	Path relative;
	bool directory = false;
	int64_t bytes = 0, modified = 0;
};

int64_t ModifiedSeconds(Path const& path) {
	using namespace std::chrono;
	std::error_code error;
	auto time = std::filesystem::last_write_time(path, error);
	if (error) return 0;
	auto system = system_clock::now() + duration_cast<system_clock::duration>(time - std::filesystem::file_time_type::clock::now());
	return duration_cast<seconds>(system.time_since_epoch()).count();
}

class Activity final : public wxPanel {
	Path database;
	agi::Context* context;
	std::optional<Manifest> project;
	std::function<void()> notify_home;
	Index reader;
	ui::Book* pages;
	wxScrolledWindow* overview_page = nullptr;
	wxSizer* project_header = nullptr;
	wxPanel* information_panel = nullptr;
	std::function<void(wxWindow*)> project_menu;
	wxPanel *file_page, *task_page;
	ui::Choice *file_view, *task_view;
	wxStaticText *overview = nullptr, *suggestion = nullptr;
	wxStaticText *overview_details = nullptr, *overview_languages = nullptr;
	wxPanel* suggestion_section = nullptr;
	ui::Choice* production_status = nullptr;
	ui::List* recent_subtitles = nullptr;
	std::vector<FileEntry> recent_entries;
	ui::Button *accept = nullptr, *ignore = nullptr, *open_file, *new_window, *reveal;
	std::optional<StatusHint> hint;
	FileList* files;
	ui::SearchInput* file_filter;
	ui::List *tasks, *outputs;
	wxStaticText *location, *scan_status, *task_status, *message;
	ui::Button *file_prev, *file_next, *rebuild, *queue, *task_prev, *task_next, *run, *cancel, *out_prev, *out_next, *stop;
	ui::Button *up, *new_folder, *rename, *import, *copy, *move, *remove, *history;
	int file_offset = 0, task_offset = 0, output_offset = 0;
	std::vector<FileRow> file_rows;
	Path folder; // the folder shown by the folder view, relative to the project
	int sort_column = 0;
	bool descending = false;
	std::function<void()> on_done;
	std::function<wxString()> live; // what the running operation shows while it runs
	std::vector<RegistrationTask> task_rows;
	std::string selected;
	bool closing = false, destroying = false;
	wxTimer timer;
	std::future<std::string> result;
	std::jthread worker;
	// The folder watch only tells where to look; the indexer reads those places again on its own thread.
	std::unique_ptr<FileIndexer> indexer;
	std::unique_ptr<wxFileSystemWatcher> watcher;
	bool watch_lost = false;
	wxTimer settle; // one refresh for a burst of changes
	int acting = 0; // a list row may be in use while an action runs

	bool Busy() const { return worker.joinable(); }
	template<class Action> void Report(Action action) {
		++acting;
		struct Done { int& n; ~Done() { --n; } } done{acting};
		try { action(); }
		catch (agi::UserCancelException const&) { message->SetLabelText(_("Operation stopped.")); }
		catch (agi::Exception const& e) { message->SetLabelText(to_wx(e.GetMessage())); }
		catch (std::exception const& e) { message->SetLabelText(to_wx(std::string(e.what()))); }
		Layout();
	}
	template<class Action> ui::Button* Button(wxWindow* parent, wxSizer* row, wxString label, char const* name, Action action) {
		auto b = new ui::Button(parent, wxID_ANY, label);
		b->SetName(name);
		b->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) { Report(action); });
		row->Add(b, wxSizerFlags().Border(wxRIGHT, FromDIP(5)));
		return b;
	}
	bool Browsing() const { return file_view->GetSelection() == 0; }
	std::vector<size_t> Selection() const {
		std::vector<size_t> rows;
		for (long i = files->GetFirstSelected(); i != -1; i = files->GetNextSelected(i))
			if (static_cast<size_t>(i) < file_rows.size()) rows.push_back(static_cast<size_t>(i));
		return rows;
	}
	FileRow const* Single() const {
		auto rows = Selection();
		return rows.size() == 1 ? &file_rows[rows[0]] : nullptr;
	}
	void UpdateActions() {
		auto rows = Selection();
		bool idle = project && !Busy();
		bool folders = std::any_of(rows.begin(), rows.end(), [&](size_t i) { return file_rows[i].directory; });
		auto row = Single();
		auto kind = row && !row->directory ? MediaKind(row->relative.string()) : FileView::All;
		queue->Enable(idle && !rows.empty() && !folders);
		open_file->Enable(kind == FileView::Subtitles || kind == FileView::Video);
		new_window->Enable(kind == FileView::Subtitles);
		reveal->Enable(project && (row || (Browsing() && rows.empty())));
		rename->Enable(idle && row);
		for (auto button : {copy, move, remove}) button->Enable(idle && !rows.empty());
		new_folder->Enable(idle && Browsing());
		import->Enable(idle);
		history->Enable(idle);
		up->Enable(project && Browsing() && !folder.empty());
	}
	void Sort() {
		auto less = [&](FileRow const& a, FileRow const& b) {
			if (a.directory != b.directory) return a.directory;
			int order = 0;
			if (sort_column == 1) order = a.bytes < b.bytes ? -1 : a.bytes > b.bytes;
			else if (sort_column == 2) order = a.modified < b.modified ? -1 : a.modified > b.modified;
			if (!order) order = to_wx(a.relative.filename()).CmpNoCase(to_wx(b.relative.filename()));
			if (!order) order = a.relative.filename().compare(b.relative.filename());
			return descending ? order > 0 : order < 0;
		};
		std::stable_sort(file_rows.begin(), file_rows.end(), less);
	}
	void RefreshFiles(std::set<Path> keep = {}) {
		if (keep.empty()) for (auto i : Selection()) keep.insert(file_rows[i].relative);
		for (long i = files->GetFirstSelected(); i != -1; i = files->GetNextSelected(i)) files->Select(i, false);
		file_rows.clear();
		files->SetItemCount(0);
		bool browsing = Browsing();
		rebuild->Enable(project.has_value());
		file_prev->Show(!browsing); file_next->Show(!browsing);
		file_prev->Enable(project.has_value() && file_offset > 0);
		file_next->Disable();
		files->ShowSortIndicator(sort_column, !descending);
		UpdateActions();
		if (!project) {
			location->SetLabelText({});
			scan_status->SetLabelText(_("Choose a project on the home page to view its files."));
			file_page->Layout();
			return;
		}
		auto filter = file_filter->GetValue();
		if (browsing) {
			std::vector<DirectoryEntry> entries;
			while (true) {
				try { entries = ListDirectory(*project, folder); break; }
				catch (...) {
					// A folder removed or renamed outside shows its nearest remaining parent.
					if (folder.empty()) throw;
					folder = folder.parent_path();
				}
			}
			auto lower = filter.Lower();
			size_t directories = 0;
			for (auto const& entry : entries) {
				if (!lower.empty() && !to_wx(entry.name).Lower().Contains(lower)) continue;
				file_rows.push_back({folder / entry.name, entry.directory, entry.bytes, entry.modified});
				directories += entry.directory;
			}
			Sort();
			location->SetLabelText(to_wx(project->name) + (folder.empty() ? wxString() : " / " + to_wx(folder.generic_string())));
			scan_status->SetLabelText(wxString::Format(_("%zu folders, %zu files"), directories, file_rows.size() - directories)
			                          + (entries.size() > file_rows.size() ? wxString::Format(_(" (filtered from %zu)"), entries.size()) : wxString()));
		}
		else {
			location->SetLabelText(to_wx(project->name));
			ShowIndexStatus();
			auto order = sort_column == 0 ? FileOrder::Name : sort_column == 1 ? FileOrder::Size : FileOrder::Default;
			auto page = reader.Files(project->id, file_offset, page_size + 1, static_cast<FileView>(file_view->GetSelection() - 1),
			                         order, descending, from_wx(filter));
			file_next->Enable(page.size() > page_size);
			if (page.size() > page_size) page.resize(page_size);
			for (auto const& entry : page)
				file_rows.push_back({entry.relative, false, entry.bytes, ModifiedSeconds(project->root / entry.relative)});
		}
		files->SetItemCount(static_cast<long>(file_rows.size()));
		files->Refresh();
		for (size_t i = 0; i < file_rows.size(); ++i)
			if (keep.contains(file_rows[i].relative)) { files->Select(static_cast<long>(i)); files->Focus(static_cast<long>(i)); }
		UpdateActions();
		file_page->Layout();
	}
	wxString CellText(long item, long column) const {
		if (item < 0 || static_cast<size_t>(item) >= file_rows.size()) return {};
		auto const& row = file_rows[static_cast<size_t>(item)];
		if (column == 0) {
			auto name = to_wx((Browsing() ? row.relative.filename() : row.relative).generic_string());
			return row.directory ? name + "/" : name;
		}
		if (column == 1) return row.directory ? wxString() : wxFileName::GetHumanReadableSize(wxULongLong(static_cast<unsigned long long>(row.bytes)));
		if (column == 2 && row.modified) return wxDateTime(static_cast<time_t>(row.modified)).Format("%Y-%m-%d %H:%M");
		return {};
	}
	void Enter(Path const& relative) {
		folder = relative; file_offset = 0;
		file_filter->ChangeValue({});
		RefreshFiles();
	}
	void Activate(size_t row) {
		auto const& entry = file_rows.at(row);
		if (entry.directory) Enter(entry.relative);
		else if (auto kind = MediaKind(entry.relative.string()); kind == FileView::Subtitles || kind == FileView::Video) OpenSelected(false);
	}
	static bool InEditor(Path const& path) { return wxGetApp().HasOpenFilesIn(path); }
	void RenameSelected() {
		auto row = Single();
		if (!project || !row || Busy()) return;
		auto relative = row->relative;
		auto current = to_wx(relative.filename());
		auto name = ui::GetTextFromUser(_("New name:"), _("Rename"), current, this);
		if (name.empty() || name == current) return;
		project = reader.RenameEntry(*project, relative, from_wx(name), InEditor);
		auto renamed = relative.parent_path() / from_wx(name);
		if (Browsing() && ContainsPath(relative, folder)) folder = renamed / Path(folder.lexically_relative(relative));
		RefreshFiles({renamed});
		message->SetLabelText(wxString::Format(_("Renamed to %s."), name));
		notify_home();
	}
	void NewFolder() {
		if (!project || !Browsing() || Busy()) return;
		auto name = ui::GetTextFromUser(_("Folder name:"), _("New Folder"), _("New Folder"), this);
		if (name.empty()) return;
		auto created = CreateFolder(*project, folder, from_wx(name));
		file_filter->ChangeValue({});
		RefreshFiles({created});
		message->SetLabelText(wxString::Format(_("Created %s."), name));
	}
	void Import(wxArrayString const& names) {
		if (!project || Busy() || names.empty()) return;
		if (!Browsing()) { file_view->SetSelection(0); file_offset = 0; }
		file_filter->ChangeValue({});
		RefreshFiles();
		auto destination = ProjectDirectory(*project, folder);
		std::vector<Path> sources;
		for (auto const& name : names) sources.emplace_back(from_wx(name));
		auto choices = AskConflicts(_("Import Conflict"), _("Cancel Import"), destination, sources);
		if (!choices) { message->SetLabelText(_("Import cancelled. Nothing was copied.")); return; }
		std::vector<std::pair<Path, NameConflict>> plan;
		for (size_t i = 0; i < sources.size(); ++i) plan.emplace_back(sources[i], (*choices)[i]);
		auto results = std::make_shared<std::vector<EntryResult>>();
		Start(_("Importing files…"), [p=*project, at=folder, plan=std::move(plan), results](Index& index, std::stop_token token) {
			for (auto const& [source, choice] : plan) {
				auto result = ImportEntry(p, source, at, choice, token);
				try { index.RecordImported(p, result.files); }
				catch (std::exception const& e) { result.error += std::string(result.error.empty() ? "" : " ") + "Rebuild the file index to list it: " + e.what(); }
				results->push_back(std::move(result));
			}
			return std::string{};
		}, [this, results] { ShowResults(Operation::Import, *results); });
	}
	enum class Operation { Import, Copy, Move, Remove };
	// Asks about each source whose name is already taken in the destination. Empty when the user cancels.
	std::optional<std::vector<NameConflict>> AskConflicts(wxString const& caption, wxString const& cancel, Path const& destination,
	                                                      std::vector<Path> const& sources) {
		namespace fs = std::filesystem;
		std::vector<NameConflict> plan;
		std::optional<NameConflict> remaining;
		for (auto const& source : sources) {
			auto existing = destination / source.filename();
			auto choice = NameConflict::Skip;
			if (PathOccupied(existing)) {
				std::error_code error;
				bool replaceable = fs::is_regular_file(fs::symlink_status(source)) && !Linked(existing)
				                   && fs::is_regular_file(fs::symlink_status(existing)) && !fs::equivalent(source, existing, error)
				                   && !InEditor(existing);
				if (remaining && (*remaining != NameConflict::Replace || replaceable)) choice = *remaining;
				else {
					wxRichMessageDialog ask(this, wxString::Format(_("\"%s\" already exists in this folder."), to_wx(source.filename())),
					                        caption, wxYES_NO | wxCANCEL | (replaceable ? wxHELP : 0) | wxICON_QUESTION);
					ask.SetExtendedMessage(replaceable
						? _("Keep Both gives the new copy a numbered name. Replace removes the existing file once the new one is in place.")
						: _("Keep Both gives the new copy a numbered name. Nothing in the folder is replaced."));
					ask.SetYesNoCancelLabels(_("Keep Both"), _("Skip"), cancel);
					if (replaceable) ask.SetHelpLabel(_("Replace"));
					ask.ShowCheckBox(_("Do this for the remaining conflicts"));
					auto answer = ask.ShowModal();
					if (answer == wxID_YES) choice = NameConflict::KeepBoth;
					else if (answer == wxID_NO) choice = NameConflict::Skip;
					else if (answer == wxID_HELP && replaceable) choice = NameConflict::Replace;
					else return std::nullopt;
					if (ask.IsCheckBoxChecked()) remaining = choice;
				}
			}
			plan.push_back(choice);
		}
		return plan;
	}
	std::vector<Path> SelectedPaths() const {
		std::vector<Path> paths;
		for (auto i : Selection()) paths.push_back(file_rows[i].relative);
		return paths;
	}
	// The project folder chosen in a folder picker, relative to the project.
	std::optional<Path> ChooseFolder(wxString const& title) {
		auto start = ProjectDirectory(*project, Browsing() ? folder : Path());
		wxDirDialog picker(this, title, to_wx(start), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return std::nullopt;
		Path chosen(from_wx(picker.GetPath()));
		std::error_code error;
		auto canonical = std::filesystem::weakly_canonical(chosen, error);
		auto root = std::filesystem::weakly_canonical(project->root, error);
		auto relative = Path(canonical.lexically_relative(root));
		if (error || relative.empty() || *relative.begin() == "..")
			throw std::runtime_error(from_wx(_("Choose a folder inside this project.")));
		if (relative == ".") relative.clear();
		ProjectDirectory(*project, relative);
		return relative;
	}
	void CopySelected() {
		auto paths = SelectedPaths();
		if (!project || Busy() || paths.empty()) return;
		auto target = ChooseFolder(_("Copy to Folder"));
		if (!target) return;
		std::vector<Path> sources;
		for (auto const& path : paths) sources.push_back(project->root / path);
		auto choices = AskConflicts(_("Copy Conflict"), _("Cancel Copy"), ProjectDirectory(*project, *target), sources);
		if (!choices) { message->SetLabelText(_("Copy cancelled. Nothing was copied.")); return; }
		auto results = std::make_shared<std::vector<EntryResult>>();
		Start(_("Copying files…"), [p=*project, at=*target, paths, choices=*choices, results](Index& index, std::stop_token token) {
			for (size_t i = 0; i < paths.size(); ++i) results->push_back(index.CopyEntry(p, paths[i], at, choices[i], token));
			return std::string{};
		}, [this, results] { ShowResults(Operation::Copy, *results); });
	}
	template<class Action> EntryResult Attempt(Path const& relative, Action action) {
		EntryResult result;
		result.source = relative;
		try { action(result); }
		catch (agi::Exception const& e) { result.outcome = EntryResult::Failed; result.error = e.GetMessage(); }
		catch (std::exception const& e) { result.outcome = EntryResult::Failed; result.error = e.what(); }
		return result;
	}
	void MoveSelected() {
		auto paths = SelectedPaths();
		if (!project || Busy() || paths.empty()) return;
		auto target = ChooseFolder(_("Move to Folder"));
		if (!target) return;
		std::vector<Path> sources, moving;
		std::vector<EntryResult> results;
		for (auto const& path : paths) {
			if (path.parent_path() == *target) {
				results.push_back({path, path, EntryResult::Skipped, from_wx(_("Already in this folder.")), {}});
				continue;
			}
			moving.push_back(path);
			sources.push_back(project->root / path);
		}
		auto choices = AskConflicts(_("Move Conflict"), _("Cancel Move"), ProjectDirectory(*project, *target), sources);
		if (!choices) { message->SetLabelText(_("Move cancelled. Nothing was moved.")); return; }
		// Whether an item is open in an editor is asked here, before the move goes to the background.
		std::vector<size_t> ready;
		for (size_t i = 0; i < moving.size(); ++i) {
			if (InEditor(project->root / moving[i]))
				results.push_back({moving[i], moving[i], EntryResult::Failed, from_wx(_("Close it in the editor before moving it.")), {}});
			else ready.push_back(i);
		}
		auto shared = std::make_shared<std::vector<EntryResult>>(std::move(results));
		auto done = std::make_shared<std::atomic<int64_t>>(0), total = std::make_shared<std::atomic<int64_t>>(0);
		auto item = std::make_shared<std::atomic<size_t>>(0);
		auto count = ready.size();
		Start(_("Moving files…"), [p=*project, at=*target, moving, ready, choices=*choices, shared, done, total, item](Index& index, std::stop_token token) {
			auto current = p;
			for (auto i : ready) {
				*item += 1;
				EntryResult result{moving[i], moving[i], EntryResult::Failed, {}, {}};
				try {
					CheckStop(token);
					auto outcome = index.MoveEntry(current, moving[i], at, choices[i], {}, token, [&](int64_t d, int64_t t) { *done = d; *total = t; });
					current = std::move(outcome.project);
					result.outcome = outcome.moved ? EntryResult::Done : EntryResult::Skipped;
					if (outcome.moved) result.relative = *outcome.moved;
					if (!outcome.left.empty()) {
						result.error = from_wx(_("Changed while it was copied, so it stays at the old place too:"));
						for (auto const& left : outcome.left) result.error += " " + left.generic_string();
					}
				}
				catch (agi::UserCancelException const&) { result.error = from_wx(_("Cancelled. Nothing of it was moved.")); }
				catch (agi::Exception const& e) { result.error = e.GetMessage(); }
				catch (std::exception const& e) { result.error = e.what(); }
				shared->push_back(std::move(result));
				*done = 0; *total = 0;
				if (token.stop_requested()) break;
			}
			return std::string();
		}, [this, shared] {
			project = Open(project->root);
			ShowResults(Operation::Move, *shared);
		}, [done, total, item, count] {
			auto text = wxString::Format(_("Moving item %zu of %zu…"), static_cast<size_t>(*item), count);
			if (*total > 0) text += " " + wxString::Format(_("(%lld of %lld files copied to the other drive)"),
			                                            static_cast<long long>(done->load()), static_cast<long long>(total->load()));
			return text;
		});
	}
	void RemoveSelected() {
		auto paths = SelectedPaths();
		if (!project || Busy() || paths.empty()) return;
		size_t assets = 0;
		for (auto const& path : paths) assets += CountAssets(*project, path);
		auto subject = paths.size() == 1 ? wxString::Format(_("\"%s\""), to_wx(paths[0].filename()))
		                                 : wxString::Format(_("the %zu selected items"), paths.size());
		auto choice = ChooseWorkbenchRemoval(this, _("Remove Files"), wxString::Format(_("How should %s be removed?"), subject), {
			{"unregister", _("Remove the registration only"),
			 _("The files stay in the project folder as ordinary files. Scans do not register them again."), assets > 0},
			{"trash", _("Move to the system Trash"), _("The files can be restored from the system Trash.")},
			{"permanent", _("Permanently delete"), _("Permanent deletion is irreversible.")},
		}, "Workbench/Remove Files", _("Use this choice by default for files"));
		if (choice.value.empty()) return;
		auto mode = choice.value == "unregister" ? EntryRemoval::Unregister : choice.value == "trash" ? EntryRemoval::Trash : EntryRemoval::Permanent;
		auto action = mode == EntryRemoval::Unregister ? _("Remove Registration") : mode == EntryRemoval::Trash ? _("Move to Trash") : _("Permanently Delete");
		wxString list;
		for (size_t i = 0; i < paths.size() && i < 15; ++i) list += to_wx(paths[i].generic_string()) + "\n";
		if (paths.size() > 15) list += wxString::Format(_("and %zu more"), paths.size() - 15) + "\n";
		wxMessageDialog confirm(this,
			mode == EntryRemoval::Unregister ? wxString::Format(_("Remove the registration of %zu assets?"), assets)
			: mode == EntryRemoval::Trash ? wxString::Format(_("Move %s to the system Trash?"), subject)
			                              : wxString::Format(_("Permanently delete %s?"), subject),
			action, wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
		auto details = list + "\n";
		if (mode == EntryRemoval::Unregister) details += _("The files stay where they are. Scans list them as ordinary files.");
		else {
			if (assets) details += wxString::Format(_("%zu registered assets will be removed with them."), assets) + "\n";
			if (mode == EntryRemoval::Permanent) details += _("Permanent deletion is irreversible.");
		}
		confirm.SetExtendedMessage(details);
		confirm.SetYesNoLabels(action, wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES) { message->SetLabelText(_("Nothing was removed.")); return; }
		RememberWorkbenchRemoval("Workbench/Remove Files", choice);
		std::function<void(Path const&)> dispose;
		if (mode == EntryRemoval::Trash) dispose = [](Path const& path) { TrashFolder(path); };
		std::vector<EntryResult> results;
		{
			wxBusyCursor wait;
			for (auto const& path : paths) {
				results.push_back(Attempt(path, [&](EntryResult& result) {
					auto outcome = reader.RemoveEntry(*project, path, mode, dispose, InEditor);
					project = std::move(outcome.project);
					bool done = mode == EntryRemoval::Unregister ? !outcome.assets.empty() : outcome.removed;
					result.outcome = done ? EntryResult::Done : EntryResult::Skipped;
					if (!done) result.error = from_wx(mode == EntryRemoval::Unregister ? _("Nothing here is registered.") : _("Not removed."));
				}));
			}
		}
		RefreshFiles();
		ShowResults(Operation::Remove, results);
		notify_home();
	}
	void ShowResults(Operation operation, std::vector<EntryResult> const& results) {
		size_t done = 0, skipped = 0, failed = 0;
		wxString details;
		std::set<Path> added;
		for (auto const& r : results) {
			auto name = to_wx(operation == Operation::Import ? r.source.filename().string() : r.source.generic_string());
			if (r.outcome == EntryResult::Done) {
				++done;
				if (!r.relative.empty()) added.insert(r.relative);
				if (operation != Operation::Remove && r.relative.filename() != r.source.filename())
					details += wxString::Format(_("%s: saved as %s"), name, to_wx(r.relative.filename())) + "\n";
			}
			else if (r.outcome == EntryResult::Skipped) {
				++skipped;
				details += (r.error.empty() ? wxString::Format(_("%s: skipped, the folder already has one"), name) : name + ": " + _("skipped")) + "\n";
			}
			else { ++failed; details += name + ": " + _("failed") + "\n"; }
			if (!r.error.empty()) details += "    " + to_wx(r.error) + "\n";
		}
		wxString summary, caption;
		switch (operation) {
		case Operation::Import: summary = wxString::Format(_("Imported %zu, skipped %zu, failed %zu."), done, skipped, failed); caption = _("Import Results"); break;
		case Operation::Copy: summary = wxString::Format(_("Copied %zu, skipped %zu, failed %zu."), done, skipped, failed); caption = _("Copy Results"); break;
		case Operation::Move: summary = wxString::Format(_("Moved %zu, skipped %zu, failed %zu."), done, skipped, failed); caption = _("Move Results"); break;
		case Operation::Remove: summary = wxString::Format(_("Removed %zu, skipped %zu, failed %zu."), done, skipped, failed); caption = _("Remove Results"); break;
		}
		message->SetLabelText(summary);
		if (!added.empty() && operation != Operation::Remove) RefreshFiles(added);
		if (skipped || failed || !details.empty()) {
			wxMessageDialog report(this, summary, caption, wxOK | (failed ? wxICON_WARNING : wxICON_INFORMATION));
			report.SetExtendedMessage(details);
			report.ShowModal();
		}
	}
	void Reveal() {
		if (!project) return;
		Path target;
		if (auto row = Single()) target = row->directory ? ProjectDirectory(*project, row->relative)
		                                                 : Path(ResolveProjectFile(*project, row->relative).parent_path());
		else if (Browsing()) target = ProjectDirectory(*project, folder);
		else return;
		if (!wxLaunchDefaultApplication(to_wx(target))) throw std::runtime_error("Could not open folder: " + target.string());
	}
	void RefreshOutputs() {
		outputs->Clear(); task_status->SetLabelText({});
		run->Disable(); cancel->Disable(); out_prev->Disable(); out_next->Disable();
		auto it = std::find_if(task_rows.begin(), task_rows.end(), [&](auto const& task) { return task.id == selected; });
		if (it == task_rows.end()) { selected.clear(); return; }
		bool active = task_view->GetSelection() == 0 && it->state != "paused_project" && it->state != "succeeded" && it->state != "cancelled";
		run->Enable(active && !Busy());
		cancel->Enable(active);
		task_status->SetLabelText(to_wx(it->reason));
		auto page = reader.Outputs(selected, output_offset, page_size + 1);
		out_prev->Enable(output_offset > 0);
		out_next->Enable(page.size() > page_size);
		if (page.size() > page_size) page.resize(page_size);
		for (auto const& out : page) outputs->Append(to_wx(out.relative.generic_string()) + "  —  " + StateLabel(out.stage));
	}
	void RefreshTasks() {
		auto scope = task_view->GetSelection() == 1 ? TaskView::Downloads : TaskView::Registrations;
		pages->SetPageText(pages->FindPage(task_page), task_view->GetStringSelection());
		task_rows = reader.Tasks(scope, task_offset, page_size + 1, project ? project->id : "");
		task_prev->Enable(task_offset > 0);
		task_next->Enable(task_rows.size() > page_size);
		if (task_rows.size() > page_size) task_rows.resize(page_size);
		tasks->Clear();
		for (auto const& task : task_rows) {
			auto row = tasks->Append(to_wx(task.name) + "  —  " + to_wx(task.project_name) + "  —  " + StateLabel(task.state)
			                         + wxString::Format("  %lld/%lld", static_cast<long long>(task.registered), static_cast<long long>(task.outputs)));
			if (task.id == selected) tasks->SetSelection(row);
		}
		RefreshOutputs();
		if (task_rows.empty() && task_view->GetSelection() == 1) task_status->SetLabelText(_("No download tasks."));
	}
	void Start(wxString label, std::function<std::string(Index&, std::stop_token)> action, std::function<void()> done = {},
	           std::function<wxString()> progress = {}) {
		if (Busy()) return;
		on_done = std::move(done);
		live = std::move(progress);
		std::packaged_task<std::string(std::stop_token)> work([path=database, action=std::move(action)](std::stop_token token) {
			Index writer(path);
			return action(writer, token);
		});
		result = work.get_future();
		worker = std::jthread(std::move(work));
		message->SetLabelText(label);
		queue->Disable(); run->Disable(); stop->Enable(); stop->Show(); Layout();
		rename->Disable(); new_folder->Disable(); import->Disable(); copy->Disable(); move->Disable(); remove->Disable(); history->Disable();
		timer.Start(75);
	}
	void Poll() {
		if (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
			if (live) message->SetLabelText(live());
			return;
		}
		timer.Stop();
		live = {};
		worker.join();
		stop->Disable(); stop->Hide(); Layout();
		message->SetLabelText({});
		Report([&] {
			auto new_task = result.get();
			if (!new_task.empty()) {
				selected = new_task; task_offset = output_offset = 0;
				pages->SetSelection(pages->FindPage(task_page));
			}
		});
		if (!closing) Report([&] { RefreshFiles(); RefreshTasks(); RefreshOverview(); });
		if (auto done = std::exchange(on_done, {}); done && !closing) Report(done);
		notify_home();
		if (closing) Destroy();
	}
	void BuildFiles() {
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto bar = new wxBoxSizer(wxHORIZONTAL);
		file_view = new ui::Choice(file_page, wxID_ANY);
		for (auto label : {_("Folders"), _("All files"), _("Recent files"), _("Video files"), _("Subtitle files")}) file_view->Append(label);
		file_view->SetName("workbench-file-view"); file_view->SetSelection(0);
		bar->Add(file_view, wxSizerFlags().Center().Border(wxRIGHT, FromDIP(4)));
		file_view->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { Report([&] {
			file_offset = 0;
			if (!Browsing() && sort_column == 2) sort_column = 0;
			RefreshFiles();
		}); });
		up = Button(file_page, bar, _("Up"), "workbench-file-up", [this] { if (!folder.empty()) Enter(folder.parent_path()); });
		location = new wxStaticText(file_page, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_START);
		location->SetName("workbench-file-location");
		bar->Add(location, wxSizerFlags(1).Center().Border(wxRIGHT, FromDIP(4)));
		file_filter = new ui::SearchInput(file_page, wxID_ANY);
		file_filter->SetDescriptiveText(_("Filter by name"));
		file_filter->SetName("workbench-file-filter");
		file_filter->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Report([&] { file_offset = 0; RefreshFiles(); }); });
		bar->Add(file_filter, wxSizerFlags().Center());
		layout->Add(bar, wxSizerFlags().Expand().Border(wxALL, FromDIP(4)));
		scan_status = new wxStaticText(file_page, wxID_ANY, {});
		scan_status->SetName("workbench-scan-status");
		files = new FileList(file_page,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxLC_REPORT);
		files->text = [this](long item, long column) { return CellText(item, column); };
		files->SetName("workbench-index-files");
		files->AppendColumn(_("Name"), wxLIST_FORMAT_LEFT, FromDIP(380));
		files->AppendColumn(_("Size"), wxLIST_FORMAT_RIGHT, FromDIP(90));
		files->AppendColumn(_("Modified"), wxLIST_FORMAT_LEFT, FromDIP(140));
		files->SetDropTarget(new FileDrop([this](wxArrayString const& names) {
			// Dialogs wait until the drag source has been released.
			CallAfter([this, names] { Report([&] { Import(names); }); });
		}));
		files->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& e) { Report([&] {
			int column = e.GetColumn();
			if (column < 0 || (column == 2 && !Browsing())) return;
			descending = column == sort_column ? !descending : false;
			sort_column = column; file_offset = 0;
			RefreshFiles();
		}); });
		files->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& e) { Report([&] { Activate(static_cast<size_t>(e.GetIndex())); }); });
		for (auto type : {wxEVT_LIST_ITEM_SELECTED, wxEVT_LIST_ITEM_DESELECTED, wxEVT_LIST_ITEM_FOCUSED})
			files->Bind(type, [this](wxListEvent& e) { if (!destroying) UpdateActions(); e.Skip(); });
		files->Bind(wxEVT_LIST_KEY_DOWN, [this](wxListEvent& e) {
			if (e.GetKeyCode() == WXK_F2) Report([&] { RenameSelected(); });
			else if (e.GetKeyCode() == WXK_DELETE) Report([&] { RemoveSelected(); });
			else if (e.GetKeyCode() == WXK_BACK && Browsing() && !folder.empty()) Report([&] { Enter(folder.parent_path()); });
			else e.Skip();
		});
		layout->Add(scan_status, wxSizerFlags().Expand().Border(wxALL, FromDIP(6)));
		layout->Add(files, wxSizerFlags(1).Expand());
		auto actions = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		file_prev = Button(file_page, actions, _("Previous"), "workbench-files-prev", [this] { file_offset -= page_size; RefreshFiles(); });
		file_next = Button(file_page, actions, _("Next"), "workbench-files-next", [this] { file_offset += page_size; RefreshFiles(); });
		new_folder = Button(file_page, actions, _("New Folder"), "workbench-new-folder", [this] { NewFolder(); });
		rename = Button(file_page, actions, _("Rename"), "workbench-rename-file", [this] { RenameSelected(); });
		copy = Button(file_page, actions, _("Copy To…"), "workbench-copy-files", [this] { CopySelected(); });
		move = Button(file_page, actions, _("Move To…"), "workbench-move-files", [this] { MoveSelected(); });
		remove = Button(file_page, actions, _("Remove…"), "workbench-remove-files", [this] { RemoveSelected(); });
		history = Button(file_page, actions, _("History…"), "workbench-file-history", [this] {
			if (!project || Busy()) return;
			project = ShowWorkbenchFileHistory(this, reader, *project, InEditor);
			RefreshFiles();
			notify_home();
		});
		import = Button(file_page, actions, _("Import Files…"), "workbench-import-files", [this] {
			wxFileDialog picker(this, _("Import Files"), {}, {}, "*", wxFD_OPEN | wxFD_MULTIPLE | wxFD_FILE_MUST_EXIST);
			if (picker.ShowModal() != wxID_OK) return;
			wxArrayString names;
			picker.GetPaths(names);
			Import(names);
		});
		rebuild = Button(file_page, actions, _("Rebuild File Index"), "workbench-rebuild-files", [this] {
			if (!project) return;
			file_offset = 0;
			Watch();
			indexer->Rescan();
			ShowIndexStatus();
		});
		queue = Button(file_page, actions, _("Queue Selected Files for Registration"), "workbench-queue-files", [this] {
			auto rows = Selection();
			if (!project || rows.empty()) return;
			std::vector<Path> paths;
			for (auto row : rows) paths.push_back(file_rows.at(row).relative);
			Start(_("Verifying selected files…"), [p=*project, paths=std::move(paths)](Index& index, std::stop_token token) {
				return index.QueueRegistration(p, paths, token);
			});
		});
		auto open_actions = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		open_file = Button(file_page, open_actions, _("Open in Editor"), "workbench-open-file", [this] { OpenSelected(false); });
		new_window = Button(file_page, open_actions, _("Open in Independent Editor"), "workbench-open-separate", [this] { OpenSelected(true); });
		reveal = Button(file_page, open_actions, _("Open Containing Folder"), "workbench-reveal-file", [this] { Reveal(); });
		layout->Add(actions, wxSizerFlags().Expand().Border(wxTOP | wxBOTTOM, FromDIP(6)));
		layout->Add(open_actions, wxSizerFlags().Expand());
		file_page->SetSizer(layout);
	}
	void ShowIndexStatus() {
		if (!project || Browsing()) return;
		auto state = reader.Scan(project->id);
		auto files = static_cast<long long>(state.files);
		auto now = indexer ? indexer->Current() : FileIndexer::Status{};
		wxString text;
		if (now.scanning) text = state.generation ? wxString::Format(_("Scanning project files… The last complete scan found %lld files."), files)
		                                          : _("Scanning project files…");
		else if (!now.error.empty())
			text = (state.generation ? wxString::Format(_("Showing the last complete scan, %lld files."), files) : _("This project has not been scanned yet."))
			       + " " + wxString::Format(_("The index could not be updated: %s"), to_wx(now.error));
		else if (!state.generation) text = _("This project has not been scanned yet.");
		else {
			text = wxString::Format(_("%lld indexed files"), files);
			if (now.working) text += " " + _("(updating)");
			else if (!watcher || watch_lost) text += " — " + _("changes made outside are not being followed; rebuild the index to update it");
		}
		scan_status->SetLabelText(text);
	}
	// Starts following the project folder: one full scan, then the places the folder watch names.
	void Watch() {
		if (!project || indexer) return;
		watch_lost = false;
		indexer = std::make_unique<FileIndexer>(database, *project, [this] { CallAfter([this] { Indexed(); }); });
		// The watch needs a running event loop, which a dialog shown from the application always has.
		if (!wxEventLoopBase::GetActive()) return;
		watcher = std::make_unique<wxFileSystemWatcher>();
		watcher->SetOwner(this);
		// Reading a folder is a change notice of its own, so the scans would keep noticing themselves.
		constexpr int changes = wxFSW_EVENT_CREATE | wxFSW_EVENT_DELETE | wxFSW_EVENT_RENAME | wxFSW_EVENT_MODIFY
		                        | wxFSW_EVENT_WARNING | wxFSW_EVENT_ERROR;
		if (!watcher->AddTree(wxFileName::DirName(to_wx(project->root)), changes)) { watcher.reset(); watch_lost = true; }
	}
	void StopWatching() {
		settle.Stop();
		watcher.reset();
		indexer.reset();
	}
	void Noticed(wxFileSystemWatcherEvent& e) {
		if (!project || !indexer) return;
		auto type = e.GetChangeType();
		if (type == wxFSW_EVENT_WARNING || type == wxFSW_EVENT_ERROR
#if defined(wxHAS_INOTIFY) || defined(wxHAVE_FSEVENTS_FILE_NOTIFICATIONS)
		    || type == wxFSW_EVENT_UNMOUNT
#endif
		) {
			// Lost notices leave only a full scan to tell what changed.
			if (type != wxFSW_EVENT_WARNING || e.GetWarningType() != wxFSW_WARNING_NONE) {
				if (type != wxFSW_EVENT_WARNING) watch_lost = true;
				indexer->Rescan();
			}
			settle.StartOnce(200);
			return;
		}
		if (!(type & (wxFSW_EVENT_CREATE | wxFSW_EVENT_DELETE | wxFSW_EVENT_RENAME | wxFSW_EVENT_MODIFY))) return;
		for (auto const& name : {e.GetPath(), e.GetNewPath()}) {
			if (!name.IsOk()) continue;
			Path path(from_wx(name.GetFullPath()));
			auto relative = Path(path.lexically_relative(project->root));
			if (relative.empty() || relative == Path(".")) {
				// The project folder itself went away or was renamed.
				if (type == wxFSW_EVENT_DELETE || type == wxFSW_EVENT_RENAME) { watch_lost = true; indexer->Rescan(); }
				continue;
			}
			auto first = relative.begin();
			if (*first == ".." || InternalDirectoryName(Path(*first))) continue;
			relative = Path(relative.lexically_normal());
			if (relative.filename().empty()) relative = relative.parent_path();
			indexer->Changed(relative);
			if (Browsing() && (relative.parent_path() == folder || ContainsPath(relative, folder))) settle.StartOnce(200);
		}
	}
	void Indexed() {
		if (!indexer || destroying) return;
		ShowIndexStatus();
		if (!Browsing() && !indexer->Current().working) settle.StartOnce(100);
	}
	void Settle() {
		if (!project || destroying || closing) return;
		// A dialog of an action may still hold a list row; the refresh waits for it.
		if (acting) { settle.StartOnce(200); return; }
		Report([&] { RefreshFiles(); });
	}
	void BuildTasks() {
		auto layout = new wxBoxSizer(wxVERTICAL);
		task_view = new ui::Choice(task_page, wxID_ANY);
		task_view->Append(_("Registration Tasks")); task_view->Append(_("Download Tasks")); task_view->SetSelection(0);
		task_view->SetName("workbench-task-view");
		task_view->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { Report([&] { task_offset = output_offset = 0; selected.clear(); RefreshTasks(); RememberPage(); }); });
		layout->Add(task_view, wxSizerFlags().Border(wxALL, FromDIP(4)));
		tasks = new ui::List(task_page, wxID_ANY);
		tasks->SetName("workbench-registration-list");
		layout->Add(tasks, wxSizerFlags(1).Expand());
		auto actions = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		task_prev = Button(task_page, actions, _("Previous"), "workbench-tasks-prev", [this] { task_offset -= page_size; RefreshTasks(); });
		task_next = Button(task_page, actions, _("Next"), "workbench-tasks-next", [this] { task_offset += page_size; RefreshTasks(); });
		run = Button(task_page, actions, _("Run or Check Registration"), "workbench-run-task", [this] {
			Start(_("Checking registration…"), [id=selected](Index& index, std::stop_token token) {
				index.RunRegistration(id, token); return std::string{};
			});
		});
		cancel = Button(task_page, actions, _("Cancel Task"), "workbench-cancel-task", [this] {
			reader.CancelRegistration(selected); RefreshTasks(); notify_home();
		});
		layout->Add(actions, wxSizerFlags().Expand().Border(wxTOP | wxBOTTOM, FromDIP(6)));
		task_status = new wxStaticText(task_page, wxID_ANY, {});
		layout->Add(task_status, wxSizerFlags().Expand());
		outputs = new ui::List(task_page, wxID_ANY);
		outputs->SetName("workbench-registration-outputs");
		layout->Add(outputs, wxSizerFlags(1).Expand());
		auto nav = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		out_prev = Button(task_page, nav, _("Previous Files"), "workbench-outputs-prev", [this] { output_offset -= page_size; RefreshOutputs(); });
		out_next = Button(task_page, nav, _("Next Files"), "workbench-outputs-next", [this] { output_offset += page_size; RefreshOutputs(); });
		layout->Add(nav, wxSizerFlags().Expand().Border(wxTOP | wxBOTTOM, FromDIP(6)));
		tasks->Bind(wxEVT_LISTBOX, [this](wxCommandEvent& e) {
			Report([&] { selected = task_rows.at(e.GetSelection()).id; output_offset = 0; RefreshOutputs(); });
		});
		task_page->SetSizer(layout);
	}
	void OpenSelected(bool separate) {
		auto row = Single();
		if (!project || !row || row->directory) return;
		OpenProjectFile(row->relative, separate);
	}
	void OpenProjectFile(Path const& relative, bool separate) {
		if (!project || !context) return;
		auto path = ResolveProjectFile(*project, relative);
		auto kind = MediaKind(path.string());
		if (kind == FileView::Subtitles) {
			auto destination = wxGetApp().ActivateOpenSubtitle(path);
			if (!destination) {
				destination = separate ? &wxGetApp().NewProjectContext() : context;
				if (separate) destination->project->LoadSubtitles(path);
				else wxGetApp().OpenSubtitle(destination, path);
			}
			std::error_code error;
			if (destination->subsController->HasFile() && std::filesystem::equivalent(path, destination->subsController->Filename(), error)) {
				destination->frame->ShowEditor(); destination->frame->Raise();
			}
		}
		else if (!separate && kind == FileView::Video) {
			context->project->LoadVideo(path);
			if (context->project->VideoName() == path) { context->frame->ShowEditor(); context->frame->Raise(); }
		}
	}
	// Finishes what an interrupted move left, and says when one needs the user to look.
	void ResumeInterrupted() {
		if (!project) return;
		auto steps = reader.ResumeFileOperations(*project);
		if (steps.empty()) return;
		project = Open(project->root);
		size_t finished = 0, check = 0;
		for (auto const& step : steps) (step.state == InterruptedOperation::NeedsCheck ? check : finished)++;
		if (check) message->SetLabelText(wxString::Format(_("%zu interrupted file operations need checking. Open History to review them."), check));
		else message->SetLabelText(wxString::Format(_("Finished %zu interrupted file operations."), finished));
	}
	void RefreshOverview() {
		if (!overview || !project) return;
		auto latest = Open(project->root);
		if (latest.id != project->id || latest.root != project->root) throw std::runtime_error("The project at this location changed.");
		project = std::move(latest);
		auto const& m = project->metadata;
		overview->SetLabelText(to_wx(project->name));
		overview_languages->SetLabelText(to_wx(m.source_language) + (m.source_language.empty() || m.target_language.empty() ? "" : " → ") + to_wx(m.target_language));
		std::array<std::string, 5> states{"todo", "doing", "review", "done", "paused"};
		auto state = std::find(states.begin(), states.end(), m.status);
		production_status->SetSelection(state == states.end() ? wxNOT_FOUND : static_cast<int>(state - states.begin()));
		wxString info = _("Project Folder") + "\n" + to_wx(project->root);
		if (!m.description.empty()) info += "\n" + to_wx(m.description);
		if (!m.source.empty()) info += "\n" + to_wx(m.source);
		if (!m.owner.empty()) info += "\n" + _("Owner") + "  " + to_wx(m.owner);
		for (auto const& tag : m.tags) info += "  #" + to_wx(tag);
		overview_details->SetLabelText(info);
        overview_details->Wrap(FromDIP(220));
        if(auto stages=FindWindow("workbench-production-stages")) stages->Refresh();
		recent_entries.clear();
		for (auto const& file : reader.Files(project->id, 0, 100, FileView::Recent)) {
			if (MediaKind(file.relative.string()) != FileView::Subtitles) continue;
			recent_entries.push_back(file);
			if (recent_entries.size() == 3) break;
		}
		recent_subtitles->DeleteAllItems();
		for (auto const& file : recent_entries) {
			auto row = recent_subtitles->InsertItem(recent_subtitles->GetItemCount(), to_wx(file.relative.filename()));
			recent_subtitles->SetItem(row, 1, to_wx(file.relative.parent_path().generic_string()));
		}
		recent_subtitles->Show(!recent_entries.empty());
		recent_subtitles->GetParent()->FindWindow("workbench-recent-empty")->Show(recent_entries.empty());
		hint = reader.SuggestedStatus(*project);
		wxString reason = _("No status suggestion.");
		if (hint) {
			if (hint->download) reason = _("Downloaded files were registered. Mark this project in progress?");
			else if (hint->status == "review") reason = _("Subtitles were exported. Mark this project ready for review?");
			else reason = _("Subtitles were saved. Mark this project in progress?");
		}
		suggestion->SetLabelText(reason);
		accept->Enable(hint.has_value()); ignore->Enable(hint.has_value());
		suggestion_section->Show(hint.has_value());
		overview_page->Layout();
		static_cast<wxScrolledWindow*>(overview_page)->FitInside();
	}
	void ResolveHint(bool apply) {
		if (hint && project) project = reader.ResolveSuggestion(*project, *hint, apply);
		RefreshOverview(); notify_home();
	}
	void RememberPage() {
		auto caption = pages->GetPageText(pages->GetSelection());
		SetLabel(project ? caption + " — " + to_wx(project->name) : caption);
		if (!project) return;
		auto page = pages->GetCurrentPage() == file_page ? "files" : pages->GetCurrentPage() != task_page ? "dashboard"
		          : task_view->GetSelection() == 1 ? "downloads" : "tasks";
		reader.Visit(*project, page);
	}
	void BuildOverview() {
		auto panel = new wxScrolledWindow(pages, wxID_ANY,wxDefaultPosition,wxDefaultSize,wxVSCROLL|wxBORDER_NONE);
		overview_page=panel; panel->SetBackgroundColour(ui::Colours().layer); panel->SetScrollRate(0,FromDIP(12));
		project_header = new wxBoxSizer(wxVERTICAL);
		auto header=new wxBoxSizer(wxHORIZONTAL);
		overview=new wxStaticText(this,wxID_ANY,{},wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);overview->SetName("workbench-dashboard-details");ui::Heading(overview);header->Add(overview,1,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(12));
		auto info=Button(this,header,_("Project Information"),"workbench-project-info",[this]{information_panel->Show(!information_panel->IsShown());pages->SetSelection(pages->FindPage(overview_page));overview_page->Layout();overview_page->FitInside();});info->SetTone(ui::Tone::Subtle);
		auto more=Button(this,header,"…","workbench-project-more",[this]{if(project_menu)project_menu(FindWindow("workbench-project-more"));});more->SetTone(ui::Tone::Subtle);
		auto edit=Button(this,header,_("Continue Editing Subtitles"),"dashboard-continue",[this]{if(!recent_entries.empty())OpenProjectFile(recent_entries.front().relative,false);else{file_view->SetSelection(static_cast<int>(FileView::Subtitles)+1);file_offset=0;pages->SetSelection(pages->FindPage(file_page));RefreshFiles();}});edit->SetTone(ui::Tone::Primary);
		project_header->Add(header,0,wxEXPAND|wxBOTTOM,FromDIP(10));
		auto status_row=new wxBoxSizer(wxHORIZONTAL);production_status=new ui::Choice(this,wxID_ANY);production_status->SetName("workbench-dashboard-status");for(auto value:{"todo","doing","review","done","paused"})production_status->Append(WorkbenchStatusLabel(value));
		production_status->Bind(wxEVT_CHOICE,[this](wxCommandEvent&){Report([&]{std::array<std::string,5> states{"todo","doing","review","done","paused"};auto metadata=project->metadata;metadata.status=states.at(production_status->GetSelection());project=UpdateMetadata(*project,metadata);notify_home();RefreshOverview();});});status_row->Add(production_status,0,wxRIGHT,FromDIP(14));overview_languages=new wxStaticText(this,wxID_ANY,{});status_row->Add(overview_languages,1,wxALIGN_CENTER_VERTICAL);project_header->Add(status_row,0,wxEXPAND|wxBOTTOM,FromDIP(20));
		auto layout=new wxBoxSizer(wxHORIZONTAL);auto main=new wxBoxSizer(wxVERTICAL);
		auto stages=new ui::Card(panel);stages->SetName("workbench-production-stages");stages->SetMinSize(FromDIP(wxSize(-1,94)));
		stages->Bind(wxEVT_PAINT,[this,stages](wxPaintEvent&){
			wxAutoBufferedPaintDC raw(stages);wxGCDC dc(raw);auto p=ui::Colours();dc.SetBackground(wxBrush(stages->GetParent()->GetBackgroundColour()));dc.Clear();dc.SetPen(wxPen(p.stroke));dc.SetBrush(wxBrush(p.card));dc.DrawRoundedRectangle(stages->GetClientRect().Deflate(1),FromDIP(ui::Preference("Workbench/Appearance/Radius",8)));dc.SetTextForeground(p.dim);dc.SetFont(stages->GetFont());dc.DrawText(_("Production status"),FromDIP(16),FromDIP(12));
			std::array<std::string,4> states{"todo","doing","review","done"};int selected=static_cast<int>(std::find(states.begin(),states.end(),project->metadata.status)-states.begin());if(selected==4)selected=-1;int width=std::max(1,(stages->GetClientSize().x-FromDIP(32))/4);
			for(int i=0;i<4;++i){int x=FromDIP(16)+i*width,y=FromDIP(52);bool current=i==selected;dc.SetPen(wxPen(current?p.accent:p.stroke));dc.SetBrush(wxBrush(current?p.accent:p.alternate));dc.DrawCircle(x+FromDIP(10),y,FromDIP(10));dc.SetTextForeground(current?p.accent_text:p.dim);dc.DrawLabel(wxString::Format("%d",i+1),{x,y-FromDIP(10),FromDIP(20),FromDIP(20)},wxALIGN_CENTER);dc.SetTextForeground(current?p.accent:p.dim);dc.DrawLabel(WorkbenchStatusLabel(states[i]),{x+FromDIP(27),y-FromDIP(12),width-FromDIP(30),FromDIP(24)},wxALIGN_LEFT|wxALIGN_CENTER_VERTICAL);}
		});main->Add(stages,0,wxEXPAND|wxBOTTOM,FromDIP(16));
		suggestion_section=new ui::Card(panel);suggestion_section->SetName("workbench-next-step");auto suggestion_layout=new wxBoxSizer(wxVERTICAL);auto next=new wxStaticText(suggestion_section,wxID_ANY,_("Next Step"));ui::Heading(next,11);suggestion_layout->Add(next,0,wxBOTTOM,FromDIP(6));suggestion=new wxStaticText(suggestion_section,wxID_ANY,{});suggestion->SetName("workbench-status-suggestion");suggestion_layout->Add(suggestion,0,wxEXPAND|wxBOTTOM,FromDIP(8));auto actions=new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);accept=Button(suggestion_section,actions,_("Apply Suggestion"),"workbench-accept-suggestion",[this]{ResolveHint(true);});ignore=Button(suggestion_section,actions,_("Dismiss Suggestion"),"workbench-dismiss-suggestion",[this]{ResolveHint(false);});suggestion_layout->Add(actions,0,wxEXPAND);auto suggestion_pad=new wxBoxSizer(wxVERTICAL);suggestion_pad->Add(suggestion_layout,1,wxEXPAND|wxALL,FromDIP(16));suggestion_section->SetSizer(suggestion_pad);main->Add(suggestion_section,0,wxEXPAND|wxBOTTOM,FromDIP(18));
		auto recent_label=new wxStaticText(panel,wxID_ANY,_("Recent Subtitles"));ui::Heading(recent_label,11);main->Add(recent_label,0,wxBOTTOM,FromDIP(12));
		auto empty=new wxStaticText(panel,wxID_ANY,_("No recently used subtitles. Choose a subtitle from Project Files."));empty->SetName("workbench-recent-empty");main->Add(empty,0,wxEXPAND|wxBOTTOM,FromDIP(16));
		recent_subtitles=new ui::List(panel,wxID_ANY,wxDefaultPosition,FromDIP(wxSize(-1,210)));recent_subtitles->SetName("workbench-recent-subtitles");recent_subtitles->AppendColumn(_("File name"),wxLIST_FORMAT_LEFT,FromDIP(300));recent_subtitles->AppendColumn(_("Folder"),wxLIST_FORMAT_LEFT,FromDIP(140));recent_subtitles->Bind(wxEVT_LIST_ITEM_ACTIVATED,[this](wxListEvent& e){if(e.GetIndex()>=0&&size_t(e.GetIndex())<recent_entries.size())Report([&]{OpenProjectFile(recent_entries[e.GetIndex()].relative,false);});});main->Add(recent_subtitles,0,wxEXPAND|wxBOTTOM,FromDIP(16));
		layout->Add(main,1,wxEXPAND);
		information_panel=new ui::Card(panel);information_panel->SetName("workbench-dashboard-information");information_panel->SetMinSize(FromDIP(wxSize(260,-1)));auto information=new wxBoxSizer(wxVERTICAL);auto information_title=new wxStaticText(information_panel,wxID_ANY,_("Project Information"));ui::Heading(information_title,11);information->Add(information_title,0,wxBOTTOM,FromDIP(16));overview_details=new wxStaticText(information_panel,wxID_ANY,{});information->Add(overview_details,0,wxEXPAND|wxBOTTOM,FromDIP(16));
		auto manage=new wxBoxSizer(wxVERTICAL);Button(information_panel,manage,_("Edit Project Details"),"dashboard-metadata",[this]{if(auto changed=EditWorkbenchMetadata(this,*project)){project=std::move(changed);RefreshOverview();notify_home();}});Button(information_panel,manage,_("Open Project Folder"),"dashboard-folder",[this]{RefreshOverview();if(!wxLaunchDefaultApplication(to_wx(project->root)))throw std::runtime_error("Could not open project folder.");});
		for(auto [label,view]:{std::pair{_("Recent files"),FileView::Recent},{_("Video files"),FileView::Video},{_("Subtitle files"),FileView::Subtitles}})Button(information_panel,manage,label,"",[this,view]{file_view->SetSelection(static_cast<int>(view)+1);file_offset=0;pages->SetSelection(pages->FindPage(file_page));RefreshFiles();});
		Button(information_panel,manage,_("Download Tasks"),"dashboard-downloads",[this]{Display(WorkbenchActivityPage::Downloads);});Button(information_panel,manage,_("Open Editor"),"dashboard-editor",[this]{context->frame->ShowEditor();context->frame->Raise();});information->Add(manage,0,wxEXPAND);auto info_pad=new wxBoxSizer(wxVERTICAL);info_pad->Add(information,1,wxEXPAND|wxALL,FromDIP(16));information_panel->SetSizer(info_pad);layout->Add(information_panel,0,wxEXPAND|wxLEFT,FromDIP(20));information_panel->Hide();
		panel->SetSizer(layout);pages->InsertPage(0,panel,_("Project Overview"));
	}

public:
	bool Idle() const { return !Busy(); }
	Activity(wxWindow* parent, Path const& path, agi::Context* c, std::optional<Manifest> p, std::function<void()> notify, std::function<void(wxWindow*)> menu = {})
	: wxPanel(parent, wxID_ANY),
	  database(path), context(c), project(std::move(p)), notify_home(std::move(notify)), reader(path), timer(this) {
		SetName("workbench-activity");
        project_menu = std::move(menu);
		auto outer = new wxBoxSizer(wxVERTICAL);
		pages = new ui::Book(this, wxID_ANY);
		pages->SetName("workbench-project-pages");
		file_page = new wxPanel(pages); task_page = new wxPanel(pages);
		BuildFiles(); BuildTasks();
		pages->AddPage(file_page, _("Project Files")); pages->AddPage(task_page, _("Tasks"));
		if (project) BuildOverview();
		pages->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent& e) {
			Report([&] { if (overview && pages->GetCurrentPage() == overview_page) RefreshOverview(); RememberPage(); });
			e.Skip();
		});
		if(project_header) outer->Add(project_header,0,wxEXPAND|wxLEFT|wxRIGHT|wxTOP,FromDIP(24));
        outer->Add(pages, wxSizerFlags(1).Expand().Border(wxLEFT|wxRIGHT, FromDIP(24)));
		message = new wxStaticText(this, wxID_ANY, {});
		message->SetName("workbench-activity-status");
		outer->Add(message, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(8)));
		auto bottom = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
		Button(this, bottom, _("Refresh"), "workbench-activity-refresh", [this] { RefreshFiles(); RefreshTasks(); RefreshOverview(); });
		stop = Button(this, bottom, _("Stop Current Operation"), "workbench-stop-operation", [this] {
			worker.request_stop(); stop->Disable();
		});
		stop->Disable(); stop->Hide();
		outer->Add(bottom, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		SetSizer(outer); ui::Style(this);
		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Poll(); }, timer.GetId());
		settle.SetOwner(this);
		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Settle(); }, settle.GetId());
		Bind(wxEVT_FSWATCHER, [this](wxFileSystemWatcherEvent& e) { Noticed(e); });
		Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
			StopWatching();
            SetName("workbench-activity-closing");
			if (Busy() && e.CanVeto()) { e.Veto(); closing = true; worker.request_stop(); Hide(); }
			else Destroy();
		});
	}
	~Activity() override {
		// The list asks for its rows while it is destroyed, so it goes before the rows do.
		destroying = true;
		StopWatching();
		files->text = {};
		DestroyChildren();
	}
	bool Matches(Path const& path, std::optional<Manifest> const& p) const {
		return !closing && !IsBeingDeleted() && database == path &&
		       ((!project && !p) || (project && p && project->id == p->id && project->root == p->root));
	}
	bool ShowsProject(Path const& path, Location const& location) const {
		return !closing && !IsBeingDeleted() && database == path &&
		       project && project->id == location.id && project->root == location.root;
	}
	void Display(WorkbenchActivityPage page, WorkbenchFocus const& focus = {}) {
		bool downloads = page == WorkbenchActivityPage::Downloads;
		if (task_view->GetSelection() != int(downloads)) { selected.clear(); task_offset = output_offset = 0; }
		task_view->SetSelection(downloads ? 1 : 0);
		pages->ChangeSelection(pages->FindPage(page == WorkbenchActivityPage::Dashboard && project ? overview_page
		                                     : page == WorkbenchActivityPage::Files ? file_page : task_page));
		std::set<Path> keep;
		if (!focus.file.empty() && project) {
			// A file found by search is shown in its folder.
			file_view->SetSelection(0);
			file_filter->ChangeValue({});
			folder = focus.file.parent_path();
			keep.insert(focus.file);
		}
		if (!focus.task.empty()) { selected = focus.task; task_offset = output_offset = 0; }
		Report([this] { ResumeInterrupted(); });
		Report([this] { Watch(); });
		Report([&] { RefreshFiles(keep); RefreshTasks(); RefreshOverview(); RememberPage(); });
		Show(); Raise();
	}
};
}

wxWindow* CreateWorkbenchActivity(wxWindow* parent, workbench::Path const& database, agi::Context* context,
                           std::optional<workbench::Manifest> const& project, WorkbenchActivityPage page,
                           std::function<void()> notify_home, WorkbenchFocus const& focus, std::function<void(wxWindow*)> menu) {
    for (auto window : parent->GetChildren()) {
        if (auto existing = dynamic_cast<Activity*>(window); existing && existing->Matches(database, project)) {
            existing->Display(page, focus); return existing;
        }
    }
    auto children = parent->GetChildren();
    for (auto window : children) {
        if (auto existing = dynamic_cast<Activity*>(window); existing && existing->Idle()) {
            parent->GetSizer()->Detach(existing);
            existing->Close();
        }
    }
    auto activity = new Activity(parent, database, context, project, std::move(notify_home), std::move(menu));
    activity->Display(page, focus); return activity;
}
void ShowWorkbenchActivity(wxWindow* parent, workbench::Path const& database, agi::Context* context,
                           std::optional<workbench::Manifest> const& project, WorkbenchActivityPage page,
                           std::function<void()> notify_home, WorkbenchFocus const& focus) {
    auto dialog = new wxDialog(parent,wxID_ANY,project ? to_wx(project->name) : _("Registration Tasks"),wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE|wxRESIZE_BORDER);
    auto activity=CreateWorkbenchActivity(dialog,database,context,project,page,std::move(notify_home),focus);
    auto layout=new wxBoxSizer(wxVERTICAL);layout->Add(activity,1,wxEXPAND);dialog->SetSizer(layout);dialog->SetSize(dialog->FromDIP(wxSize(1080,720)));dialog->Show();
    dialog->Bind(wxEVT_CLOSE_WINDOW,[activity,dialog](wxCloseEvent& e){if(activity->Close()){dialog->Destroy();}else{dialog->Hide();e.Veto();}});
}
void CloseWorkbenchProjectActivity(workbench::Path const& database, workbench::Location const& project) {
    std::function<void(wxWindow*)> visit = [&](wxWindow* root) {
        auto children=root->GetChildren();
        for(auto child:children) { if(auto activity=dynamic_cast<Activity*>(child)) { if(activity->ShowsProject(database,project)) activity->Close(); } else visit(child); }
    };
    for(auto node=wxTopLevelWindows.GetFirst();node;node=node->GetNext()) visit(node->GetData());
}
