// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once

#include "ass_dialogue.h"
#include "keyframe_snap.h"
#include "timing_check.h"
#include <libaegisub/vfr.h>
#include <set>
#include <functional>
#include <string>
#include <vector>

class AssFile;
namespace scene_refine {
struct Cut { int frame = 0; bool hard = true; };
struct Interval { int start = 0, end = 0; };
// Coverage is explicit: silence outside an analysed window is unknown.
struct Speech { std::vector<Interval> coverage, voice; };
struct Options {
    KeyframeSnapThresholds distances{100, 500, 500, 100};
    TimingCheckLimits checks;
};
enum class State { Ready, Review, Skipped, Unchanged };
enum class Reason { Aligned, AudioUnknown, Voice, Gradual, Protected, Group, PartialGroup,
    NoCut, Crossing, Short, Reading, Conflict, Overlap, Invalid };
char const* Explain(Reason reason);
struct Change {
    std::vector<int> ids;
    int row = 0, start = 0, end = 0, new_start = 0, new_end = 0;
    std::string text;
    State state = State::Unchanged;
    Reason reason = Reason::NoCut;
    bool Changed() const { return start != new_start || end != new_end; }
    bool Selectable() const { return Changed() && (state == State::Ready || state == State::Review); }
};
struct Plan {
    std::vector<AssDialogueBase> original;
    std::vector<Change> changes;
    agi::vfr::Framerate fps;
    int frame_count = 0;
    Options options;
};
// All inputs are owned values or an independent snapshot. Never edits the file.
Plan Prepare(AssFile const& file, std::set<int> const& targets, std::vector<Cut> cuts,
    int frame_count, agi::vfr::Framerate const& fps, Options const& options, Speech const& speech = {},
    std::function<bool()> const& cancelled = {});
// Validates the selected combination again, including unchanged neighbours.
// A failure returns no rows and a message; there can be no partial application.
std::vector<AssDialogueBase> Selected(Plan const& plan, std::set<size_t> const& choices, std::string& error);
}
