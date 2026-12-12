// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once
#include "animation_group.h"
#include <map>
#include <string>
#include <vector>

class AssFile;
namespace animation_timeline {
struct Block {
    int source_id = 0, start_ms = 0, end_ms = 0, track = -1;
    std::string identity, text, group;
    bool disabled = false, valid_time = false;
    std::optional<animation_group::FadeParameters> fade;
    std::string status;
};
struct Model {
    std::vector<Block> blocks;
    std::map<int,int> output_sources;
    int tracks = 0, invalid_times = 0, unreadable_groups = 0;
    int SourceForRow(int row) const;
};
// Stable start-time ordering; [start,end) intervals reuse the first free track.
// Invalid intervals remain in the model for a diagnostic, but occupy no track.
int AssignTracks(std::vector<Block>&);
Model Build(AssFile const&);
}
