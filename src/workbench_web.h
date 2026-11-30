// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_download.h"

// Sign-in checks over the application's own connection; empty in a build without libcurl.
workbench::WebFetch WorkbenchWebFetch();
