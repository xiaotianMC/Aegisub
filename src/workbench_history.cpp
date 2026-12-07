// SPDX-License-Identifier: ISC
#include "workbench_history.h"
#include "workbench_ui.h"
namespace ui = workbench::ui;
#include "compat.h"

#include <libaegisub/exception.h>
#include <wx/button.h>
#include <wx/datetime.h>
#include <wx/dialog.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace {
using namespace workbench;

wxString OperationLabel(std::string const& operation) {
	if (operation == "rename_entry") return _("Rename");
	if (operation == "move_entry") return _("Move");
	if (operation == "trash_entry") return _("Move to Trash");
	if (operation == "delete_entry") return _("Permanently delete");
	if (operation == "unregister_assets") return _("Remove registration");
	if (operation == "undo_rename") return _("Undo rename");
	if (operation == "undo_move") return _("Undo move");
	if (operation == "restore_entry") return _("Restore from Trash");
	return to_wx(operation);
}

wxString Item(Path const& from, Path const& to) {
	if (to.empty()) return to_wx(from.generic_string());
	return to_wx(from.generic_string()) + "  →  " + to_wx(to.generic_string());
}

class History final : public wxDialog {
	Index& index;
	std::function<bool(Path const&)> in_use;
	ui::List* list;
	wxStaticText* status;
	ui::Button *undo, *dismiss;
	std::vector<InterruptedOperation> interrupted;
	std::vector<FileHistoryEntry> entries;

	template<class Action> void Report(Action action) {
		try { action(); }
		catch (agi::Exception const& e) { status->SetLabelText(to_wx(e.GetMessage())); }
		catch (std::exception const& e) { status->SetLabelText(to_wx(std::string(e.what()))); }
		Layout();
	}
	long Selected() const { return list->GetFirstSelected(); }
	FileHistoryEntry const* SelectedEntry() const {
		auto row = Selected();
		if (row < static_cast<long>(interrupted.size())) return nullptr;
		auto i = static_cast<size_t>(row) - interrupted.size();
		return i < entries.size() ? &entries[i] : nullptr;
	}
	InterruptedOperation const* SelectedInterrupted() const {
		auto row = Selected();
		return row >= 0 && row < static_cast<long>(interrupted.size()) ? &interrupted[static_cast<size_t>(row)] : nullptr;
	}
	void UpdateButtons() {
		auto entry = SelectedEntry();
		undo->Enable(entry && entry->blocked.empty());
		dismiss->Enable(SelectedInterrupted() != nullptr);
	}
	void Fill() {
		list->DeleteAllItems();
		interrupted.clear();
		for (auto& step : index.ResumeFileOperations(project))
			if (step.state == InterruptedOperation::NeedsCheck) interrupted.push_back(std::move(step));
		project = Open(project.root);
		entries = FileHistory(project);
		long row = 0;
		for (auto const& step : interrupted) {
			list->InsertItem(row, _("Interrupted"));
			list->SetItem(row, 1, OperationLabel(step.operation));
			list->SetItem(row, 2, Item(step.from, step.to));
			wxString note = _("Needs checking: compare both places, then mark it as checked.");
			for (auto const& path : step.left) note += " " + to_wx(path.generic_string());
			list->SetItem(row, 3, note);
			++row;
		}
		for (auto const& entry : entries) {
			list->InsertItem(row, entry.at ? wxDateTime(static_cast<time_t>(entry.at)).Format("%Y-%m-%d %H:%M") : wxString());
			list->SetItem(row, 1, OperationLabel(entry.operation));
			auto item = Item(entry.from, entry.to);
			if (entry.assets) item += wxString::Format(_(" (%zu assets)"), entry.assets);
			list->SetItem(row, 2, item);
			list->SetItem(row, 3, entry.undone ? _("Undone") : entry.blocked.empty() ? _("Can be undone") : to_wx(entry.blocked));
			++row;
		}
		if (!row) status->SetLabelText(_("No file operations recorded yet."));
		UpdateButtons();
	}
	void Undo() {
		auto entry = SelectedEntry();
		if (!entry || !entry->blocked.empty()) return;
		wxString question;
		if (entry->operation == "rename_entry")
			question = wxString::Format(_("Rename \"%s\" back to \"%s\"?"), to_wx(entry->to.filename()), to_wx(entry->from.filename()));
		else if (entry->operation == "move_entry")
			question = wxString::Format(_("Move \"%s\" back to \"%s\"?"), to_wx(entry->to.filename()),
			                            entry->from.parent_path().empty() ? _("the project folder") : to_wx(entry->from.parent_path().generic_string()));
		else question = wxString::Format(_("Restore \"%s\" from the system Trash?"), to_wx(entry->from.generic_string()));
		wxMessageDialog confirm(this, question, _("Undo"), wxYES_NO | wxICON_QUESTION);
		confirm.SetExtendedMessage(_("Nothing that now has the old name is replaced."));
		confirm.SetYesNoLabels(_("Undo"), wxID_CANCEL);
		if (confirm.ShowModal() != wxID_YES) return;
		auto id = entry->event_id;
		auto outcome = index.UndoFileOperation(project, id, in_use);
		project = std::move(outcome.project);
		Fill();
		status->SetLabelText(outcome.restored
			? wxString::Format(_("Restored %s from the system Trash."), to_wx(outcome.to.generic_string()))
			: wxString::Format(_("Moved back to %s."), to_wx(outcome.to.generic_string())));
	}
public:
	Manifest project;
	History(wxWindow* parent, Index& owner, Manifest p, std::function<bool(Path const&)> const& open)
	: wxDialog(parent, wxID_ANY, _("File History") + " — " + to_wx(p.name), wxDefaultPosition, wxDefaultSize,
	           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER, "workbench-file-history")
	, index(owner), in_use(open), project(std::move(p)) {
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto intro = new wxStaticText(this, wxID_ANY, _("Renames, moves on one volume and moves to the system Trash can be undone while the "
		                                                "item is still where they left it. Permanent deletion cannot be undone."));
		intro->Wrap(FromDIP(620));
		layout->Add(intro, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		list = new ui::List(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(720, 300)), wxLC_REPORT | wxLC_SINGLE_SEL);
		list->SetName("workbench-history-list");
		list->AppendColumn(_("Time"), wxLIST_FORMAT_LEFT, FromDIP(120));
		list->AppendColumn(_("Operation"), wxLIST_FORMAT_LEFT, FromDIP(130));
		list->AppendColumn(_("Item"), wxLIST_FORMAT_LEFT, FromDIP(280));
		list->AppendColumn(_("Undo"), wxLIST_FORMAT_LEFT, FromDIP(260));
		for (auto type : {wxEVT_LIST_ITEM_SELECTED, wxEVT_LIST_ITEM_DESELECTED})
			list->Bind(type, [this](wxListEvent& e) { UpdateButtons(); e.Skip(); });
		layout->Add(list, wxSizerFlags(1).Expand().Border(wxLEFT | wxRIGHT, FromDIP(8)));
		status = new wxStaticText(this, wxID_ANY, {});
		status->SetName("workbench-history-status");
		layout->Add(status, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		auto buttons = new wxBoxSizer(wxHORIZONTAL);
		undo = new ui::Button(this, wxID_ANY, _("Undo…"));
		undo->SetName("workbench-history-undo");
		undo->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Report([&] { Undo(); }); });
		dismiss = new ui::Button(this, wxID_ANY, _("Mark as Checked"));
		dismiss->SetName("workbench-history-dismiss");
		dismiss->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Report([&] {
			if (auto step = SelectedInterrupted()) {
				index.DismissFileOperation(project, step->id);
				Fill();
				status->SetLabelText(_("Marked as checked."));
			}
		}); });
		buttons->Add(undo, wxSizerFlags().Border(wxRIGHT, FromDIP(5)));
		buttons->Add(dismiss);
		buttons->AddStretchSpacer();
		buttons->Add(new ui::Button(this, wxID_CLOSE, _("Close")));
		SetEscapeId(wxID_CLOSE);
		layout->Add(buttons, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		SetSizerAndFit(layout);ui::Style(this);
		Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CLOSE); }, wxID_CLOSE);
		Report([&] { Fill(); });
	}
};
}

workbench::Manifest ShowWorkbenchFileHistory(wxWindow* parent, workbench::Index& index, workbench::Manifest project,
                                             std::function<bool(workbench::Path const&)> const& in_use) {
	History dialog(parent, index, std::move(project), in_use);
	dialog.ShowModal();
	return dialog.project;
}
