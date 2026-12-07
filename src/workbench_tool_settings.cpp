// SPDX-License-Identifier: ISC
#include "workbench_tool_settings.h"
#include "workbench_ui.h"
namespace ui = workbench::ui;
#include "compat.h"
#include "options.h"

#include <libaegisub/exception.h>
#include <libaegisub/option.h>
#include <libaegisub/option_value.h>
#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/hyperlink.h>
#include <wx/intl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/utils.h>

namespace {
using namespace workbench;

struct Slot {
	char const* option;
	Tool tool;
};
Slot const slots[] = {
	{"Workbench/Tools/yt-dlp", Tool::YtDlp},
	{"Workbench/Tools/ffmpeg", Tool::Ffmpeg},
	{"Workbench/Tools/ffprobe", Tool::Ffprobe},
	{"Workbench/Tools/Runtime", Tool::Deno},
};

// A chosen runtime is known by its file name.
Tool RuntimeOf(Path const& path) {
	auto name = path.stem().string();
	for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	if (name.starts_with("node")) return Tool::Node;
	if (name.starts_with("qjs") || name.starts_with("quickjs")) return Tool::QuickJs;
	return Tool::Deno;
}

wxString Describe(ToolStatus const& status, wxString const& name) {
	if (status.Usable())
		return wxString::Format(_("%s %s — %s%s"), name, to_wx(status.version), to_wx(status.path),
		                        status.chosen ? _(" (chosen)") : wxString());
	return wxString::Format(_("%s: not usable. %s"), name, to_wx(status.problem));
}

class Tools final : public wxDialog {
	std::vector<wxStaticText*> labels;
	void Reload() {
		wxBusyCursor busy;
		auto set = CheckTools(WorkbenchChosenTools());
		labels[0]->SetLabelText(Describe(set.yt_dlp, "yt-dlp"));
		labels[1]->SetLabelText(Describe(set.ffmpeg, "FFmpeg"));
		labels[2]->SetLabelText(Describe(set.ffprobe, "ffprobe"));
		labels[3]->SetLabelText(Describe(set.runtime, set.runtime.Usable() ? to_wx(ToolName(set.runtime.tool)) : _("JavaScript runtime")));
		for (auto label : labels) label->Wrap(FromDIP(560));
		Layout();
		Fit();
	}
	void Choose(Slot const& slot) {
		wxFileDialog picker(this, _("Choose the program"), {}, {}, wxFileSelectorDefaultWildcardStr, wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		if (picker.ShowModal() != wxID_OK) return;
		auto path = Path(from_wx(picker.GetPath()));
		auto tool = slot.tool == Tool::Deno ? RuntimeOf(path) : slot.tool;
		auto status = CheckTool(tool, path);
		if (!status.Usable()) {
			wxMessageBox(to_wx(status.problem), _("Download Tools"), wxOK | wxICON_WARNING, this);
			return;
		}
		OPT_SET(slot.option)->SetString(path.string());
		Reload();
	}
public:
	explicit Tools(wxWindow* parent) : wxDialog(parent, wxID_ANY, _("Download Tools"), wxDefaultPosition, wxDefaultSize,
	                                            wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
		SetName("workbench-tools");
		auto layout = new wxBoxSizer(wxVERTICAL);
		auto intro = new wxStaticText(this, wxID_ANY, _("Downloads use yt-dlp, FFmpeg and, for YouTube, a JavaScript runtime installed on this "
			"computer. The workbench looks for them on the search path or uses the programs you choose here. It does not install or "
			"update them: get them from their official pages below."));
		intro->Wrap(FromDIP(560));
		layout->Add(intro, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		auto grid = new wxFlexGridSizer(3, FromDIP(4), FromDIP(8));
		grid->AddGrowableCol(0, 1);
		char const* names[] = {"yt-dlp", "ffmpeg", "ffprobe", "runtime"};
		for (size_t i = 0; i < std::size(slots); ++i) {
			auto label = new wxStaticText(this, wxID_ANY, {});
			label->SetName(wxString("workbench-tool-") + names[i]);
			labels.push_back(label);
			grid->Add(label, wxSizerFlags().CenterVertical().Expand());
			auto choose = new ui::Button(this, wxID_ANY, _("Choose…"));
			choose->SetName(wxString("workbench-tool-choose-") + names[i]);
			choose->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent&) { Choose(slots[i]); });
			grid->Add(choose);
			auto reset = new ui::Button(this, wxID_ANY, _("Use Search Path"));
			reset->SetName(wxString("workbench-tool-reset-") + names[i]);
			reset->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent&) { OPT_SET(slots[i].option)->SetString(""); Reload(); });
			grid->Add(reset);
		}
		layout->Add(grid, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(10)));
		auto links = new wxBoxSizer(wxVERTICAL);
		auto link = [&](wxString const& label, char const* url) {
			links->Add(new wxHyperlinkCtrl(this, wxID_ANY, label, url), wxSizerFlags().Border(wxTOP, FromDIP(2)));
		};
		link(_("Get yt-dlp (version 2025.11.12 or newer)"), "https://github.com/yt-dlp/yt-dlp#installation");
		link(_("Get FFmpeg with ffprobe (both in one folder)"), "https://ffmpeg.org/download.html");
		link(_("Get a JavaScript runtime for YouTube (Deno is recommended)"), "https://github.com/yt-dlp/yt-dlp/wiki/EJS");
		layout->Add(links, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		auto buttons = new wxBoxSizer(wxHORIZONTAL);
		auto again = new ui::Button(this, wxID_ANY, _("Check Again"));
		again->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Reload(); });
		buttons->Add(again);
		buttons->AddStretchSpacer();
		buttons->Add(new ui::Button(this, wxID_CANCEL, _("Close")));
		layout->Add(buttons, wxSizerFlags().Expand().Border(wxALL, FromDIP(10)));
		SetSizer(layout);
		SetEscapeId(wxID_CANCEL);
		Reload();
		CenterOnParent();
	}
};
}

std::map<Tool, Path> WorkbenchChosenTools() {
	std::map<Tool, Path> chosen;
	for (auto const& slot : slots) {
		auto value = OPT_GET(slot.option)->GetString();
		if (value.empty()) continue;
		Path path(value);
		chosen[slot.tool == Tool::Deno ? RuntimeOf(path) : slot.tool] = path;
	}
	return chosen;
}

void ShowWorkbenchTools(wxWindow* parent) {
	Tools dialog(parent);
	dialog.ShowModal();
}
