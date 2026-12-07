// SPDX-License-Identifier: ISC
#include "workbench_search.h"
#include "workbench_ui.h"
namespace ui = workbench::ui;
#include "compat.h"

#include <libaegisub/exception.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/sizer.h>
#include <wx/srchctrl.h>
#include <wx/stattext.h>
#include <wx/timer.h>

#include <thread>

namespace {
using namespace workbench;
constexpr int page_size = 50;

wxString KindLabel(SearchResult const& row) {
	switch (row.kind) {
		case SearchKind::Project: return _("Project");
		case SearchKind::Series: return _("Series");
		case SearchKind::Task: return row.download ? _("Download task") : _("Registration task");
		case SearchKind::File: return _("File");
	}
	return {};
}

class Search final : public wxDialog {
	Path database;
	ui::SearchInput* text;
	ui::Choice* kind;
	ui::List* list;
	wxStaticText* scope;
	ui::Button *open, *previous, *next;
	wxTimer typing;
	std::vector<SearchResult> rows;
	int offset = 0;
	uint64_t asked = 0; // the newest query; older answers are dropped
	std::jthread worker;

	std::optional<SearchKind> Only() const {
		auto choice = kind->GetSelection();
		return choice <= 0 ? std::nullopt : std::optional(static_cast<SearchKind>(choice - 1));
	}
	void Ask() {
		auto query = from_wx(text->GetValue());
		auto only = Only();
		auto id = ++asked;
		// Starting the next query stops the one still running.
		worker = std::jthread([this, query, only, id, start = offset, path = database](std::stop_token stop) {
			std::vector<SearchResult> found;
			SearchScope covered;
			std::string error;
			try {
				Index index(path);
				found = index.Search(query, only, start, page_size + 1, stop);
				covered = index.Scope();
			}
			catch (agi::UserCancelException const&) { return; }
			catch (agi::Exception const& e) { error = e.GetMessage(); }
			catch (std::exception const& e) { error = e.what(); }
			if (stop.stop_requested()) return;
			CallAfter([this, id, found = std::move(found), covered, error] { Display(id, found, covered, error); });
		});
		scope->SetLabelText(query.empty() ? wxString() : _("Searching…"));
	}
	void Display(uint64_t id, std::vector<SearchResult> found, SearchScope covered, std::string const& error) {
		if (id != asked) return;
		list->DeleteAllItems();
		rows = std::move(found);
		next->Enable(rows.size() > page_size);
		if (rows.size() > page_size) rows.resize(page_size);
		previous->Enable(offset > 0);
		for (size_t i = 0; i < rows.size(); ++i) {
			auto const& row = rows[i];
			auto item = static_cast<long>(i);
			list->InsertItem(item, KindLabel(row));
			wxString name = row.kind == SearchKind::File ? to_wx(row.relative.filename()) : to_wx(row.name);
			wxString where = row.kind == SearchKind::File ? to_wx(row.name) + " / " + to_wx(row.relative.parent_path().generic_string())
			               : row.kind == SearchKind::Task ? to_wx(row.detail) : to_wx(row.root);
			if (row.offline) where += " " + _("(offline)");
			list->SetItem(item, 1, name);
			list->SetItem(item, 2, where);
		}
		wxString note;
		if (!error.empty()) note = to_wx(error);
		else if (!text->GetValue().empty()) {
			note = rows.empty() && !offset ? _("Nothing matches.") : wxString::Format(_("Showing %zu results from %d."), rows.size(), offset + 1);
			// A file search is only as complete as the scans it reads.
			if (covered.unscanned)
				note += " " + wxString::Format(_("Files of %lld projects are not searched because they have not been scanned yet."),
				                               static_cast<long long>(covered.unscanned));
			if (covered.offline)
				note += " " + wxString::Format(_("%lld project folders are offline; their files are from the last scan."),
				                               static_cast<long long>(covered.offline));
		}
		scope->SetLabelText(note);
		UpdateOpen();
		Layout();
	}
	void UpdateOpen() { open->Enable(list->GetFirstSelected() >= 0); }
	void Restart() {
		offset = 0;
		// Results on screen are for the old text until the new search answers.
		++asked;
		scope->SetLabelText(text->GetValue().empty() ? wxString() : _("Searching…"));
		typing.StartOnce(250);
	}

public:
	std::optional<SearchResult> chosen;
	Search(wxWindow* parent, Path path)
	: wxDialog(parent, wxID_ANY, _("Search Projects, Tasks and Files"), wxDefaultPosition, wxDefaultSize,
	           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER, "workbench-search")
	, database(std::move(path)), typing(this) {
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto bar = new wxBoxSizer(wxHORIZONTAL);
		text = new ui::SearchInput(this, wxID_ANY);
		text->SetName("workbench-search-text");
		text->SetDescriptiveText(_("Names, details, tasks and file names"));
		bar->Add(text, wxSizerFlags(1).Expand().Border(wxRIGHT, FromDIP(6)));
		kind = new ui::Choice(this, wxID_ANY);
		kind->SetName("workbench-search-kind");
		for (auto label : {_("Everything"), _("Projects"), _("Series"), _("Tasks"), _("Files")}) kind->Append(label);
		kind->SetSelection(0);
		bar->Add(kind);
		layout->Add(bar, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		auto note = new wxStaticText(this, wxID_ANY, _("File contents are not searched."));
		layout->Add(note, wxSizerFlags().Border(wxLEFT | wxRIGHT, FromDIP(8)));
		list = new ui::List(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(700, 320)), wxLC_REPORT | wxLC_SINGLE_SEL);
		list->SetName("workbench-search-results");
		list->AppendColumn(_("Type"), wxLIST_FORMAT_LEFT, FromDIP(130));
		list->AppendColumn(_("Name"), wxLIST_FORMAT_LEFT, FromDIP(260));
		list->AppendColumn(_("Where"), wxLIST_FORMAT_LEFT, FromDIP(300));
		layout->Add(list, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(8)));
		scope = new wxStaticText(this, wxID_ANY, {});
		scope->SetName("workbench-search-scope");
		layout->Add(scope, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(8)));
		auto buttons = new wxBoxSizer(wxHORIZONTAL);
		previous = new ui::Button(this, wxID_ANY, _("Previous"));
		previous->SetName("workbench-search-prev");
		next = new ui::Button(this, wxID_ANY, _("Next"));
		next->SetName("workbench-search-next");
		open = new ui::Button(this, wxID_ANY, _("Open"));
		open->SetName("workbench-search-open");
		buttons->Add(previous, wxSizerFlags().Border(wxRIGHT, FromDIP(5)));
		buttons->Add(next);
		buttons->AddStretchSpacer();
		buttons->Add(open, wxSizerFlags().Border(wxRIGHT, FromDIP(5)));
		buttons->Add(new ui::Button(this, wxID_CLOSE, _("Close")));
		layout->Add(buttons, wxSizerFlags().Expand().Border(wxALL, FromDIP(8)));
		SetSizerAndFit(layout);ui::Style(this);
		SetEscapeId(wxID_CLOSE);
		previous->Disable(); next->Disable(); open->Disable();

		auto choose = [this] {
			auto row = list->GetFirstSelected();
			if (row < 0 || static_cast<size_t>(row) >= rows.size()) return;
			chosen = rows[static_cast<size_t>(row)];
			if (IsModal()) EndModal(wxID_OK);
		};
		text->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Restart(); });
		text->Bind(wxEVT_SEARCH, [this](wxCommandEvent&) { offset = 0; typing.Stop(); Ask(); });
		kind->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { offset = 0; typing.Stop(); Ask(); });
		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Ask(); }, typing.GetId());
		previous->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { offset = std::max(0, offset - page_size); Ask(); });
		next->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { offset += page_size; Ask(); });
		open->Bind(wxEVT_BUTTON, [choose](wxCommandEvent&) { choose(); });
		list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [choose](wxListEvent&) { choose(); });
		for (auto type : {wxEVT_LIST_ITEM_SELECTED, wxEVT_LIST_ITEM_DESELECTED})
			list->Bind(type, [this](wxListEvent& e) { UpdateOpen(); e.Skip(); });
		Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CLOSE); }, wxID_CLOSE);
		text->SetFocus();
	}
	~Search() override {
		typing.Stop();
		worker.request_stop();
		if (worker.joinable()) worker.join();
	}
};
}

std::optional<workbench::SearchResult> ShowWorkbenchSearch(wxWindow* parent, workbench::Path const& database) {
	Search dialog(parent, database);
	dialog.ShowModal();
	return dialog.chosen;
}
