// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once
#include "scene_refine.h"
#include "subtitle_project_access.h"
namespace agi { struct Context; }
class wxString;
bool ApplySceneRefinements(SubtitleProjectAccess::Interaction& edit, scene_refine::Plan const& plan,
    std::set<size_t> const& choices, wxString& error);
void ShowSceneRefinementDialog(agi::Context *c);
