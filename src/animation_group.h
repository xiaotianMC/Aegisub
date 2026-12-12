// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once
#include "subtitle_lua_transaction.h"
#include <string>
#include <map>
#include <optional>

class AssFile;
class AssDialogue;
namespace agi { struct Context; }

namespace animation_group {
enum class Operation { Migrate, Disable, Duplicate, Generate, Regenerate, Enable };
struct FadeParameters { int in_ms = 200, out_ms = 200; };
// Value-only view for the editor. Unsupported presets remain readable, never
// silently replaced by builtin.fade. Invalid groups throw without changing data.
struct View {
    bool disabled = false;
    int version = 0;
    std::string preset;
    std::map<std::string, int> sources;
    std::map<int, int> output_sources;
    std::optional<FadeParameters> fade;
    std::string unsupported;
};
View Inspect(AssFile const&, std::string const& group);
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
// Called on a detached loaded ASS: restores precision for disabled sources and
// enabled builtin.fade sources only when serialized times match the snapshot.
void RestoreDisabledTiming(AssFile&);
Plan Prepare(agi::Context*, Operation, std::set<int> const& rows, FadeParameters = {});
void Publish(agi::Context*, Plan&&);
void ApplySelected(agi::Context*, Operation);
}
