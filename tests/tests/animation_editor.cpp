// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include <gtest/gtest.h>
#include "animation_timeline.h"
#include "dialog_animation_editor.h"
#include "dialog_detached_video.h"
#include "dialog_manager.h"
#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_attachment.h"
#include "ass_info.h"
#include "ass_style.h"
#include "command/command.h"
#include "include/aegisub/context.h"
#include "options.h"
#include "project.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "subtitle_format_ass.h"
#include "subtitle_project_access.h"
#include "video_box.h"
#include "video_controller.h"
#include <algorithm>
#include <cstdlib>
#include <random>
#include <tuple>
#include <wx/app.h>
#include <wx/frame.h>
#include <wx/stattext.h>
#include <wx/timer.h>

namespace {
using animation_timeline::Block;
Block Interval(int id,int start,int end) { Block b; b.source_id=id; b.start_ms=start; b.end_ms=end; return b; }
TEST(animation_tracks, adjacent_overlap_equal_start_nested_and_invalid_intervals) {
    std::vector<Block> blocks{Interval(1,1000,2000),Interval(2,2000,3000),Interval(3,1500,4000),
        Interval(4,1500,1600),Interval(5,1600,1700),Interval(6,1,1),Interval(7,2,1),Interval(8,-1,20)};
    EXPECT_EQ(3,animation_timeline::AssignTracks(blocks));
    EXPECT_EQ(0,blocks[0].track); EXPECT_EQ(0,blocks[1].track);
    EXPECT_EQ(1,blocks[2].track); EXPECT_EQ(2,blocks[3].track); EXPECT_EQ(2,blocks[4].track);
    for(int i=5;i<8;++i) EXPECT_EQ(-1,blocks[i].track);
}
TEST(animation_tracks, one_hundred_random_sets_match_maximum_concurrency) {
    std::mt19937 random(20261212);
    for(int sample=0;sample<100;++sample) {
        std::vector<Block> blocks; std::vector<std::pair<int,int>> endpoints;
        for(int i=0;i<70;++i) {
            int start=int(random()%1000),end=start+1+int(random()%300);
            blocks.push_back(Interval(i,start,end)); endpoints.emplace_back(start,1); endpoints.emplace_back(end,-1);
        }
        std::sort(endpoints.begin(),endpoints.end()); int active=0,maximum=0;
        for(auto [time,delta]:endpoints) maximum=std::max(maximum,active+=delta);
        EXPECT_EQ(maximum,animation_timeline::AssignTracks(blocks));
        for(size_t i=0;i<blocks.size();++i) for(size_t j=i+1;j<blocks.size();++j)
            if(blocks[i].track==blocks[j].track) EXPECT_TRUE(blocks[i].end_ms<=blocks[j].start_ms || blocks[j].end_ms<=blocks[i].start_ms);
    }
}
TEST(animation_tracks, model_keeps_input_order_and_ass_layer_unchanged) {
    AssFile file; file.LoadDefault(false);
    for(auto [start,end,layer]:{std::tuple{3000,4000,13},std::tuple{1000,2000,-3},std::tuple{2000,3000,9}}) {
        auto row=new AssDialogue; row->Start=start; row->End=end; row->Layer=layer; row->Text="source"; file.Events.push_back(*row);
    }
    auto before=file.Events.front().GetEntryData(); auto id=file.Events.front().Id;
    auto model=animation_timeline::Build(file);
    ASSERT_EQ(3u,model.blocks.size()); EXPECT_EQ(1,model.tracks);
    EXPECT_EQ(id,model.blocks.front().source_id); EXPECT_EQ(before,file.Events.front().GetEntryData());
    EXPECT_EQ(13,file.Events.front().Layer);
}

class animation_editor : public testing::Test {
protected:
    std::unique_ptr<agi::Context> c;
    wxFrame* parent=nullptr;
    std::vector<int> ids;
    void SetUp() override {
        c=std::make_unique<agi::Context>(); parent=new wxFrame(nullptr,wxID_ANY,"Isolated animation editor host"); c->parent=parent;
        Load();
        for(auto const& r:c->subtitleAccess->Read().Events) if(!r.Comment) ids.push_back(r.Id);
        c->selectionController->SetSelectionAndActiveIDs({ids[0]},ids[0]);
    }
    void TearDown() override { delete parent; c.reset(); }
    void Load() {
        AssFile file; file.LoadDefault(false);
        int i=0;
        for(auto [start,end]:{std::pair{1000,3000},std::pair{3000,5000},std::pair{2500,4000},std::pair{5000,5040}}) {
            auto r=new AssDialogue; r->Start=start; r->End=end; r->Layer=10-i;
            r->Text=std::vector<std::string>{"First subtitle / 第一行","Next subtitle / 次の一行","Overlapping subtitle","Short"}[i++];
            file.Events.push_back(*r);
        }
        auto comment=new AssDialogue; comment->Comment=true; comment->Text="Ordinary comment is not a subtitle block"; file.Events.push_back(*comment);
        AssSubtitleFormat format; format.WriteFile(&file,"animation-editor-input.ass",0,"UTF-8");
        c->subsController->Load("animation-editor-input.ass","UTF-8");
    }
    void Generate(int source,animation_group::FadeParameters p) {
        auto plan=animation_group::Prepare(c.get(),animation_group::Operation::Generate,{source},p);
        animation_group::Publish(c.get(),std::move(plan));
    }
};
TEST_F(animation_editor, selection_expand_and_real_video_seek_then_restore_pointers) {
    auto old_box=new VideoBox(parent,true,c.get()); auto old_display=c->videoDisplay; auto old_slider=c->videoSlider;
    c->project->LoadVideo("?dummy:25:250:640:360:48:48:48:"); ASSERT_NE(nullptr,c->project->VideoProvider());
    bool detached=OPT_GET("Video/Detached/Enabled")->GetBool();
    {
        DialogAnimationEditor dialog(c.get());
        EXPECT_NE(old_display,c->videoDisplay); EXPECT_NE(old_slider,c->videoSlider);
        ASSERT_EQ(4u,dialog.TimelineModel().blocks.size()); EXPECT_EQ(2,dialog.TimelineModel().tracks);
        ASSERT_TRUE(dialog.SelectBlock(ids[2])); EXPECT_EQ(ids[2],c->selectionController->ActiveID());
        EXPECT_EQ(ids[2],dialog.ExpandedSourceID());
        EXPECT_EQ(c->videoController->FrameAtTime(2500,agi::vfr::START),c->videoController->GetFrameN());
        EXPECT_EQ(c->videoController->TimeAtFrame(c->videoController->GetFrameN()),dialog.CurrentTime());
        auto frame=c->videoController->GetFrameN(); dialog.Seek(2501);
        EXPECT_EQ(frame,c->videoController->GetFrameN());
        EXPECT_EQ(c->videoController->TimeAtFrame(frame,agi::vfr::EXACT),dialog.CurrentTime());
        EXPECT_TRUE(dialog.SelectBlock(ids[2])); EXPECT_EQ(0,dialog.ExpandedSourceID());
        EXPECT_TRUE(dialog.SelectBlock(ids[1])); EXPECT_EQ(ids[1],dialog.ExpandedSourceID());
    }
    EXPECT_EQ(old_display,c->videoDisplay); EXPECT_EQ(old_slider,c->videoSlider);
    EXPECT_EQ(detached,OPT_GET("Video/Detached/Enabled")->GetBool()); (void)old_box;
}
TEST_F(animation_editor, generate_has_no_duplicate_blocks_and_history_preserves_source_selection) {
    DialogAnimationEditor dialog(c.get()); dialog.SelectBlock(ids[0]);
    dialog.RunOperation(animation_group::Operation::Generate);
    ASSERT_EQ(4u,dialog.TimelineModel().blocks.size());
    EXPECT_EQ(ids[0],dialog.SelectedSourceID()); EXPECT_EQ(ids[0],dialog.ExpandedSourceID());
    ASSERT_EQ(1u,dialog.TimelineModel().output_sources.size());
    int output=dialog.TimelineModel().output_sources.begin()->first;
    c->selectionController->SetSelectionAndActiveIDs({output},output);
    EXPECT_EQ(ids[0],dialog.SelectedSourceID());
    ASSERT_NE(0,dialog.SelectedSourceID()) << "before regenerate";
    dialog.RunOperation(animation_group::Operation::Regenerate); EXPECT_EQ(4u,dialog.TimelineModel().blocks.size());
    ASSERT_NE(0,dialog.SelectedSourceID()) << "after regenerate";
    c->subsController->Undo(); EXPECT_EQ(ids[0],dialog.SelectedSourceID());
    ASSERT_NE(0,dialog.SelectedSourceID()) << "after undo";
    c->subsController->Redo(); EXPECT_EQ(ids[0],dialog.SelectedSourceID()); EXPECT_EQ(ids[0],dialog.ExpandedSourceID());
    ASSERT_NE(0,dialog.SelectedSourceID()) << "after redo / before disable";
    dialog.RunOperation(animation_group::Operation::Disable);
    EXPECT_TRUE(dialog.TimelineModel().output_sources.empty()); EXPECT_EQ(4u,dialog.TimelineModel().blocks.size());
    ASSERT_NE(0,dialog.SelectedSourceID()) << "after disable / before enable";
    EXPECT_EQ(ids[0],c->selectionController->ActiveID());
    dialog.RunOperation(animation_group::Operation::Enable);
    EXPECT_EQ(1u,dialog.TimelineModel().output_sources.size());
}
TEST_F(animation_editor, switching_sentences_restores_their_own_saved_parameters) {
    Generate(ids[0],{123,456}); Generate(ids[1],{12,34});
    DialogAnimationEditor dialog(c.get());
    auto fade=[&](int source){ dialog.SelectBlock(source); for(auto const& b:dialog.TimelineModel().blocks) if(b.source_id==source) return b.fade; return std::optional<animation_group::FadeParameters>{}; };
    auto first=fade(ids[0]); ASSERT_TRUE(first); EXPECT_EQ(123,first->in_ms); EXPECT_EQ(456,first->out_ms);
    auto second=fade(ids[1]); ASSERT_TRUE(second); EXPECT_EQ(12,second->in_ms); EXPECT_EQ(34,second->out_ms);
    first=fade(ids[0]); ASSERT_TRUE(first); EXPECT_EQ(123,first->in_ms);
}
TEST_F(animation_editor, no_video_and_compare_or_active_writer_refuse_generation) {
    DialogAnimationEditor dialog(c.get()); EXPECT_EQ(nullptr,c->project->VideoProvider()); dialog.SelectBlock(ids[0]);
    auto status=dynamic_cast<wxStaticText*>(wxWindow::FindWindowByName("animation_media_status",&dialog));
    ASSERT_NE(nullptr,status); EXPECT_TRUE(status->GetLabel().Contains("No video"));
    auto comparison=c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(comparison);
    EXPECT_ANY_THROW(dialog.RunOperation(animation_group::Operation::Generate)); EXPECT_EQ(5u,c->subtitleAccess->Read().Events.size());
    comparison.reset(); auto writer=c->subtitleAccess->TryWrite(); ASSERT_TRUE(writer);
    EXPECT_ANY_THROW(dialog.RunOperation(animation_group::Operation::Generate)); EXPECT_EQ(5u,c->subtitleAccess->Read().Events.size());
}
TEST_F(animation_editor, delete_and_reload_do_not_keep_retired_nodes_or_selection) {
    DialogAnimationEditor dialog(c.get()); dialog.SelectBlock(ids[1]);
    cmd::call("edit/line/delete",c.get()); EXPECT_EQ(3u,dialog.TimelineModel().blocks.size());
    EXPECT_NE(ids[1],dialog.SelectedSourceID());
    Load(); EXPECT_EQ(4u,dialog.TimelineModel().blocks.size());
    EXPECT_FALSE(c->subtitleEditGate.NeedsRebinding());
    for(auto id:ids) EXPECT_FALSE(dialog.SelectBlock(id));
}
TEST_F(animation_editor, modal_manager_close_restores_context_before_unregistering_window) {
    auto old_box=new VideoBox(parent,true,c.get()); auto old_display=c->videoDisplay; auto old_slider=c->videoSlider;
    c->project->LoadVideo("?dummy:25:250:640:360:48:48:48:"); ASSERT_NE(nullptr,c->project->VideoProvider());
    parent->CallAfter([this]{
        auto dialog=c->dialog->Get<DialogAnimationEditor>(); ASSERT_NE(nullptr,dialog);
        auto display=c->videoDisplay; auto slider=c->videoSlider;
        EXPECT_FALSE(cmd::get("video/detach")->Validate(c.get()));
        (*cmd::get("video/detach"))(c.get());
        EXPECT_EQ(nullptr,c->dialog->Get<DialogDetachedVideo>());
        EXPECT_EQ(display,c->videoDisplay); EXPECT_EQ(slider,c->videoSlider);
        dialog->Close();
    });
    c->dialog->ShowModal<DialogAnimationEditor>(c.get());
    EXPECT_EQ(nullptr,c->dialog->Get<DialogAnimationEditor>());
    EXPECT_EQ(old_display,c->videoDisplay); EXPECT_EQ(old_slider,c->videoSlider); (void)old_box;
}
TEST_F(animation_editor, opening_during_comparison_or_writer_keeps_original_preview) {
    auto old_box=new VideoBox(parent,true,c.get()); auto display=c->videoDisplay; auto slider=c->videoSlider;
    auto compare=c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(compare);
    EXPECT_ANY_THROW(DialogAnimationEditor dialog(c.get()));
    EXPECT_EQ(display,c->videoDisplay); EXPECT_EQ(slider,c->videoSlider);
    compare.reset(); auto writer=c->subtitleAccess->TryWrite(); ASSERT_TRUE(writer);
    EXPECT_ANY_THROW(DialogAnimationEditor dialog(c.get()));
    EXPECT_EQ(display,c->videoDisplay); EXPECT_EQ(slider,c->videoSlider); (void)old_box;
}
TEST_F(animation_editor, parent_close_unwinds_modal_manager_before_replaying_close) {
    int delivered=0;
    parent->Bind(wxEVT_CLOSE_WINDOW,[&](wxCloseEvent& event){++delivered; event.Veto();});
    wxTimer close_parent(parent);
    parent->Bind(wxEVT_TIMER,[&](wxTimerEvent&){parent->Close();},close_parent.GetId()); close_parent.StartOnce(50);
    wxTimer timeout(parent);
    parent->Bind(wxEVT_TIMER,[&](wxTimerEvent&){
        ADD_FAILURE()<<"Parent close did not finish the animation modal loop";
        if(auto dialog=c->dialog->Get<DialogAnimationEditor>()) dialog->Close();
    },timeout.GetId()); timeout.StartOnce(3000);
    c->dialog->ShowModal<DialogAnimationEditor>(c.get());
    timeout.Stop();
    EXPECT_EQ(nullptr,c->dialog->Get<DialogAnimationEditor>());
    wxTheApp->ProcessPendingEvents();
    EXPECT_EQ(1,delivered);
    EXPECT_EQ(nullptr,c->videoDisplay); EXPECT_EQ(nullptr,c->videoSlider);
}
TEST(animation_tracks, empty_document_and_corrupt_metadata_have_explicit_diagnostics) {
    AssFile file; file.LoadDefault(false);
    auto empty=animation_timeline::Build(file); EXPECT_TRUE(empty.blocks.empty()); EXPECT_EQ(0,empty.tracks);
    auto broken=new AssDialogue; broken->Text="Unrecoverable group"; broken->Start=0; broken->End=1000;
    broken->ExtradataIds=std::vector<uint32_t>{file.AddExtradata("fx.animation.group","{not json}")}; file.Events.push_back(*broken);
    auto model=animation_timeline::Build(file); EXPECT_TRUE(model.blocks.empty()); EXPECT_GT(model.unreadable_groups,0);
}
TEST_F(animation_editor, preview_host) {
    // Opt-in native screenshot host. ordinary_main routes all options, media and
    // files to its isolated test directory; no real user profile is consulted.
    if(!std::getenv("AEGISUB_ANIMATION_EDITOR_PREVIEW")) GTEST_SKIP()<<"Set AEGISUB_ANIMATION_EDITOR_PREVIEW=1 for a 120-second native preview";
    c->project->LoadVideo("?dummy:25:500:1280:720:38:42:48:");
    Generate(ids[0],{200,300});
    DialogAnimationEditor dialog(c.get()); dialog.SelectBlock(ids[0]); dialog.Seek(1600);
    wxTimer timer(&dialog);
    dialog.Bind(wxEVT_TIMER,[&](wxTimerEvent&){dialog.Close();}); timer.StartOnce(120000);
    dialog.ShowModal();
}
}
