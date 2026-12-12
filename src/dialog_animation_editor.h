// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#pragma once
#include "animation_timeline.h"
#include <libaegisub/signal.h>
#include <memory>
#include <wx/dialog.h>

namespace agi { struct Context; }
class AnimationEditorTimeline;
class wxStaticText;
class wxButton;
class VideoBox;

class DialogAnimationEditor final : public wxDialog {
    std::shared_ptr<int> model_observer_lifetime=std::make_shared<int>(0);
    struct PreviewLease;
    agi::Context* context;
    std::unique_ptr<PreviewLease> preview;
    std::vector<agi::signal::Connection> connections;
    animation_timeline::Model model;
    AnimationEditorTimeline* timeline=nullptr;
    VideoBox* video_box=nullptr;
    wxStaticText *details=nullptr, *media_status=nullptr, *time_label=nullptr, *summary=nullptr;
    wxButton *generate=nullptr, *regenerate=nullptr, *disable=nullptr, *enable=nullptr;
    int selected=0, expanded=0, current_ms=0;
    std::string selected_identity;
    bool changing_selection=false;
    std::optional<bool> parent_close_requested;
    void UpdateDetails();
    void FollowSelection();
    void UpdateMedia();
    void OnClose(wxCloseEvent&);
    void OnParentClose(wxCloseEvent&);
public:
    explicit DialogAnimationEditor(agi::Context*);
    ~DialogAnimationEditor();
    animation_timeline::Model const& TimelineModel() const { return model; }
    int SelectedSourceID() const { return selected; }
    int ExpandedSourceID() const { return expanded; }
    int CurrentTime() const { return current_ms; }
    // Same actions used by the native controls; no mutable document views escape.
    void RefreshModel(bool follow_selection = true);
    bool SelectBlock(int source_id);
    void Seek(int milliseconds);
    void RunOperation(animation_group::Operation);
};
