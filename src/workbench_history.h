// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

class wxWindow;

// Lists a project's file operations with Undo where it is still safe, and the interrupted operations that need
// checking by hand. Returns the project as it is afterwards.
workbench::Manifest ShowWorkbenchFileHistory(wxWindow* parent, workbench::Index& index, workbench::Manifest project,
                                             std::function<bool(workbench::Path const&)> const& in_use);
