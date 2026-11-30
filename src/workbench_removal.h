// SPDX-License-Identifier: ISC
#pragma once
#include <string>
#include <vector>
#include <wx/string.h>

class wxWindow;
struct WorkbenchRemovalChoice {
	std::string value;
	wxString label, help;
	bool enabled = true;
};
struct WorkbenchRemoval {
	std::string value; // empty when cancelled
	bool remember = false;
};
// Asks how to remove something, starting from the default saved in option. The user may tick the box labelled
// remember; the caller saves the choice with RememberWorkbenchRemoval once the removal has been confirmed, so a
// cancelled confirmation leaves the default as it was.
WorkbenchRemoval ChooseWorkbenchRemoval(wxWindow* parent, wxString const& title, wxString const& message,
                                   std::vector<WorkbenchRemovalChoice> const& choices, char const* option,
                                   wxString const& remember);
void RememberWorkbenchRemoval(char const* option, WorkbenchRemoval const& choice);
