// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

// The system keychain for remembered account credentials, through secret::Save/Load/Forget. On Windows a
// credential entry holds at most 2560 bytes; a larger credential is protected with DPAPI for the current user
// alone and kept in a file beside the library, with only a pointer to it in the keychain. That needs the library
// in the user's own Local AppData, so a portable library refuses such a credential instead of keeping it
// less protected.
workbench::SecretKeeper WorkbenchKeeper(workbench::Path const& database);
