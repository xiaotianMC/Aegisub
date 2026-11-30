// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_tools.h"

class wxWindow;

// The tool paths the user chose in the settings; a tool left out is looked for on the search path.
std::map<workbench::Tool, workbench::Path> WorkbenchChosenTools();
// Shows which download tools were found, where to get the missing ones and lets the user choose their paths (Q06).
// The application never installs or updates them.
void ShowWorkbenchTools(wxWindow* parent);
