// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once
#include "subtitle_lua_transaction.h"
#include <string>

class AssFile;
class AssDialogue;
namespace agi { struct Context; }

namespace animation_group {
enum class Operation { Migrate, Disable, Duplicate };
// A detached, cancellable result. Publication checks the original revision again.
// Reuses the existing native transaction publisher; no Lua code is executed.
struct Plan {
    LuaSubtitleTransaction transaction;
    LuaSubtitleResult result;
    std::set<int> selection;
    int active = 0;
    std::vector<std::string> groups;
};
std::string GroupForRow(AssFile const&, AssDialogue const&);
// Plain text clipboard data carries no complete group payload. Never alias
// file-local animation metadata IDs when pasting it in another document.
void StripForPlainCopy(AssFile const&, AssDialogue&);
void Validate(AssFile const&, std::string const& group);
// Called on a detached loaded ASS: restores precision only when the serialized
// times still match the disabled snapshot; never rewrites external timing edits.
void RestoreDisabledTiming(AssFile&);
Plan Prepare(agi::Context*, Operation, std::set<int> const& rows);
void Publish(agi::Context*, Plan&&);
void ApplySelected(agi::Context*, Operation);
}
