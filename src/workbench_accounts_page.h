// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

class wxWindow;

// The accounts downloads can sign in with: what each covers, where its credential came from and how it is kept,
// with importing a cookie file, reading a browser profile, clearing and removing. Never shows a cookie value.
void ShowWorkbenchAccounts(wxWindow* parent, workbench::Path const& database);
