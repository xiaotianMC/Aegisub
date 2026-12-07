// SPDX-License-Identifier: ISC
#include "workbench_removal.h"
#include "workbench_ui.h"
namespace ui = workbench::ui;
#include "compat.h"
#include "options.h"

#include <libaegisub/option.h>
#include <libaegisub/option_value.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dialog.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

WorkbenchRemoval ChooseWorkbenchRemoval(wxWindow* parent, wxString const& title, wxString const& message,
                                   std::vector<WorkbenchRemovalChoice> const& choices, char const* option,
                                   wxString const& remember) {
	wxDialog dialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE, "workbench-removal-choice");
	auto layout = new wxBoxSizer(wxVERTICAL);
	auto text = new wxStaticText(&dialog, wxID_ANY, message);
	text->Wrap(dialog.FromDIP(440));
	layout->Add(text, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	auto saved = OPT_GET(option)->GetString();
	std::vector<ui::RadioButton*> buttons;
	size_t initial = choices.size();
	for (size_t i = 0; i < choices.size(); ++i) {
		auto const& choice = choices[i];
		auto button = new ui::RadioButton(&dialog, wxID_ANY, choice.label, wxDefaultPosition, wxDefaultSize, i ? 0 : wxRB_GROUP);
		button->SetName(to_wx("workbench-removal-" + choice.value));
		button->Enable(choice.enabled);
		if (choice.enabled && (initial == choices.size() || choice.value == saved)) initial = i;
		layout->Add(button, wxSizerFlags().Border(wxLEFT | wxRIGHT | wxTOP, dialog.FromDIP(10)));
		if (!choice.help.empty()) {
			auto help = new wxStaticText(&dialog, wxID_ANY, choice.help);
			help->Wrap(dialog.FromDIP(410));
			help->Enable(choice.enabled);
			layout->Add(help, wxSizerFlags().Border(wxLEFT, dialog.FromDIP(34)).Border(wxRIGHT, dialog.FromDIP(10)));
		}
		buttons.push_back(button);
	}
	if (initial == choices.size()) return {};
	buttons[initial]->SetValue(true);
	auto keep = new ui::CheckBox(&dialog, wxID_ANY, remember);
	keep->SetName("workbench-removal-default");
	layout->Add(keep, wxSizerFlags().Border(wxALL, dialog.FromDIP(10)));
	auto actions = ui::DialogButtons(&dialog,wxOK | wxCANCEL);
	actions->GetAffirmativeButton()->SetLabel(_("Continue…"));
	layout->Add(actions, wxSizerFlags().Expand().Border(wxALL, dialog.FromDIP(10)));
	dialog.SetSizerAndFit(layout);
	dialog.CentreOnParent();
	if (dialog.ShowModal() != wxID_OK) return {};
	for (size_t i = 0; i < buttons.size(); ++i)
		if (buttons[i]->GetValue() && choices[i].enabled) return {choices[i].value, keep->GetValue()};
	return {};
}

void RememberWorkbenchRemoval(char const* option, WorkbenchRemoval const& choice) {
	if (!choice.remember || choice.value.empty()) return;
	auto setting = OPT_SET(option);
	auto saved = setting->GetString();
	if (saved == choice.value) return;
	setting->SetString(choice.value);
	try { config::opt->Flush(); }
	catch (...) { setting->SetString(saved); throw; }
}
