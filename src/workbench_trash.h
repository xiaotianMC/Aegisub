// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

namespace workbench {
// Throws when the system cannot move the folder to trash.
void TrashFolder(Path const& folder);
struct TrashedEntry {
	Path item, info; // info is the trash's record of the original place, empty where the system keeps none
};
// Finds an entry this user moved to the system trash from `original`, by the identity it had there.
std::optional<TrashedEntry> FindTrashed(Path const& original, std::string const& identity);
}
