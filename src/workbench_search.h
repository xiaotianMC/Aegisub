// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

class wxWindow;

// Searches projects, series, tasks and file names of the local library as the user types. Returns the result
// the user chose to open.
std::optional<workbench::SearchResult> ShowWorkbenchSearch(wxWindow* parent, workbench::Path const& database);
