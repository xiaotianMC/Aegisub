// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"
#include <functional>

class wxWindow;
namespace agi { struct Context; }
enum class WorkbenchActivityPage { Files, Tasks, Dashboard, Downloads };
// What the page shows selected when it opens: a file of the project in its folder, or a task.
struct WorkbenchFocus {
	workbench::Path file;
	std::string task;
};
void ShowWorkbenchActivity(wxWindow* parent, workbench::Path const& database,
                           agi::Context* context, std::optional<workbench::Manifest> const& project, WorkbenchActivityPage page,
                           std::function<void()> notify_home, WorkbenchFocus const& focus = {});
void CloseWorkbenchProjectActivity(workbench::Path const& database, workbench::Location const& project);
wxWindow* CreateWorkbenchActivity(wxWindow* parent, workbench::Path const& database,
                           agi::Context* context, std::optional<workbench::Manifest> const& project, WorkbenchActivityPage page,
                           std::function<void()> notify_home, WorkbenchFocus const& focus = {},
                           std::function<void(wxWindow*)> project_menu = {});
