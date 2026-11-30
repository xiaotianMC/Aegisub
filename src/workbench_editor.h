// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"
namespace agi { struct Context; }

void RecordWorkbenchFile(agi::Context* context, workbench::Path const& source, workbench::FileEvent event,
                         workbench::Path const& output = {});
// Media a subtitle names that is not at its stored place, found from the old place of the project folder the
// subtitle is in when that folder was moved by the workbench. Empty when there is none.
workbench::Path WorkbenchMovedMedia(workbench::Path const& subtitle, std::string const& stored);
