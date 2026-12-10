// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include <gtest/gtest.h>
#include "scene_refine.h"
#include "ass_file.h"
#include "transcribe_local.h"
#include <libaegisub/audio/provider.h>
#include <libaegisub/audio/resample.h>
#include <cstdlib>

namespace {
AssDialogue& Line(AssFile& f, int start, int end, std::string text = "A short sentence", std::string style = "Default") {
    auto r = new AssDialogue;
    r->Start = start; r->End = end; r->Text = text; r->Style = style;
    f.Events.push_back(*r);
    return *r;
}
std::set<int> All(AssFile const& f) { std::set<int> ids; for (auto const& r : f.Events) ids.insert(r.Id); return ids; }
scene_refine::Speech Quiet() { return {{{0, 20000}}, {}}; }
int Start(agi::vfr::Framerate const& f, int frame) { return agi::Time(f.TimeAtFrame(frame, agi::vfr::START)); }
int End(agi::vfr::Framerate const& f, int frame) { return agi::Time(f.TimeAtFrame(frame - 1, agi::vfr::END)); }
}

TEST(scene_refine, keeps_text_ids_fields_and_requires_audio_review_when_unknown) {
    AssFile file; agi::vfr::Framerate fps(25, 1);
    auto& r = Line(file, Start(fps, 50) + 120, End(fps, 150) - 120);
    r.Actor = "speaker"; r.Margin = {12, 24, 36};
    auto p = scene_refine::Prepare(file, All(file), {{50}, {150}}, 250, fps, {});
    ASSERT_EQ(1u, p.changes.size());
    EXPECT_EQ(scene_refine::State::Review, p.changes[0].state);
    std::string error;
    auto updates = scene_refine::Selected(p, {0}, error);
    ASSERT_TRUE(error.empty()); ASSERT_EQ(1u, updates.size());
    EXPECT_EQ(r.Id, updates[0].Id); EXPECT_EQ(r.Text, updates[0].Text);
    EXPECT_EQ(r.Actor, updates[0].Actor); EXPECT_EQ(r.Margin, updates[0].Margin);
    EXPECT_EQ(Start(fps, 50), int(updates[0].Start)); EXPECT_EQ(End(fps, 150), int(updates[0].End));
    EXPECT_EQ(Start(fps, 50) + 120, int(r.Start)) << "prepare never writes";
    EXPECT_TRUE(scene_refine::Selected(p, {}, error).empty());
}
TEST(scene_refine, verified_silence_is_suggested_but_detected_words_are_not_trimmed) {
    AssFile file; agi::vfr::Framerate fps(25, 1);
    auto& r = Line(file, Start(fps, 50) - 80, 4800);
    auto p = scene_refine::Prepare(file, All(file), {{50}}, 250, fps, {}, Quiet());
    ASSERT_EQ(1u, p.changes.size()); EXPECT_EQ(scene_refine::State::Ready, p.changes[0].state);
    auto speech = Quiet(); speech.voice.push_back({int(r.Start), Start(fps, 50) + 60});
    auto guarded = scene_refine::Prepare(file, All(file), {{50}}, 250, fps, {}, speech);
    EXPECT_FALSE(guarded.changes[0].Changed()); EXPECT_EQ(scene_refine::Reason::Voice, guarded.changes[0].reason);
    speech.coverage = {{5000, 6000}}; speech.voice.clear();
    auto unknown = scene_refine::Prepare(file, All(file), {{50}}, 250, fps, {}, speech);
    EXPECT_EQ(scene_refine::State::Review, unknown.changes[0].state) << "outside coverage is not silence";
}
TEST(scene_refine, fades_need_review_and_long_crossing_lines_keep_their_text) {
    AssFile file; agi::vfr::Framerate fps(25, 1);
    Line(file, Start(fps, 50) + 120, 4800);
    auto fade = scene_refine::Prepare(file, All(file), {{50, false}}, 250, fps, {}, Quiet());
    EXPECT_EQ(scene_refine::State::Review, fade.changes[0].state);
    EXPECT_EQ(scene_refine::Reason::Gradual, fade.changes[0].reason);
    file.Events.front().Start = 1000; file.Events.front().End = 8500;
    auto crossing = scene_refine::Prepare(file, All(file), {{50}, {150}}, 250, fps, {}, Quiet());
    EXPECT_FALSE(crossing.changes[0].Changed()); EXPECT_EQ(scene_refine::Reason::Crossing, crossing.changes[0].reason);
    EXPECT_EQ(1u, file.Events.size()); EXPECT_EQ("A short sentence", file.Events.front().Text.get());
    file.Events.front().Start = 2100; file.Events.front().End = 5800;
    auto adjusted = scene_refine::Prepare(file, All(file), {{50}, {100}, {150}}, 250, fps, {}, Quiet());
    ASSERT_TRUE(adjusted.changes[0].Selectable());
    EXPECT_EQ(scene_refine::State::Review, adjusted.changes[0].state);
    EXPECT_EQ(scene_refine::Reason::Crossing, adjusted.changes[0].reason);
}
TEST(scene_refine, protects_effects_comments_drawings_and_short_or_fast_lines) {
    agi::vfr::Framerate fps(25, 1);
    for (auto text : {"{\\k20}word", "{\\t(0,100,\\fs40)}word", "{\\move(1,2,3,4)}word", "{\\fad(50,50)}word", "{\\p1}m 0 0 l 10 10"}) {
        AssFile f; Line(f, 2100, 5800, text);
        auto p = scene_refine::Prepare(f, All(f), {{50}, {150}}, 250, fps, {}, Quiet());
        ASSERT_EQ(1u, p.changes.size()); EXPECT_FALSE(p.changes[0].Selectable()) << text;
    }
    AssFile f; auto& row = Line(f, 1900, 2060);
    auto short_line = scene_refine::Prepare(f, All(f), {{50}}, 250, fps, {}, Quiet());
    EXPECT_FALSE(short_line.changes[0].Changed());
    row.Start = 1000; row.End = End(fps, 50) + 80; row.Text = std::string(100, 'a');
    auto fast = scene_refine::Prepare(f, All(f), {{50}}, 250, fps, {}, Quiet());
    EXPECT_FALSE(fast.changes[0].Changed()); EXPECT_EQ(scene_refine::Reason::Reading, fast.changes[0].reason);
}
TEST(scene_refine, pairs_bilingual_rows_and_rejects_partial_or_mixed_bindings) {
    AssFile f; agi::vfr::Framerate fps(25, 1);
    auto& jp = Line(f, 2100, 5800, "A short sentence", "JP");
    auto& cn = Line(f, 2100, 5800, "", "CN");
    auto p = scene_refine::Prepare(f, {cn.Id}, {{50}, {150}}, 250, fps, {}, Quiet());
    ASSERT_EQ(1u, p.changes.size()); EXPECT_EQ(2u, p.changes[0].ids.size()); EXPECT_TRUE(p.changes[0].Selectable());
    auto id = f.AddExtradata("aegisub.enhanced.subtitle-binding", "0:test");
    jp.ExtradataIds = std::vector<uint32_t>{id}; cn.ExtradataIds = std::vector<uint32_t>{id};
    auto partial = scene_refine::Prepare(f, {jp.Id}, {{50}}, 250, fps, {}, Quiet());
    EXPECT_EQ(scene_refine::Reason::PartialGroup, partial.changes[0].reason);
    cn.End = 6000;
    auto mixed = scene_refine::Prepare(f, All(f), {{50}}, 250, fps, {}, Quiet());
    EXPECT_EQ(scene_refine::Reason::Group, mixed.changes[0].reason);
}
TEST(scene_refine, validates_the_chosen_combination_against_other_styles_and_unselected_rows) {
    AssFile f; agi::vfr::Framerate fps(25, 1);
    int cut = Start(fps, 50);
    Line(f, 1000, cut + 70, "First", "Speaker A");
    Line(f, cut + 170, 4000, "Second", "Speaker B");
    auto p = scene_refine::Prepare(f, All(f), {{50}}, 250, fps, {}, Quiet());
    ASSERT_EQ(2u, p.changes.size()); ASSERT_TRUE(p.changes[0].Selectable()); ASSERT_TRUE(p.changes[1].Selectable());
    std::string error;
    EXPECT_TRUE(scene_refine::Selected(p, {1}, error).empty()); EXPECT_FALSE(error.empty());
    EXPECT_EQ(2u, scene_refine::Selected(p, {0, 1}, error).size()); EXPECT_TRUE(error.empty());
    EXPECT_TRUE(scene_refine::Selected(p, {42}, error).empty()); EXPECT_FALSE(error.empty());
}
TEST(scene_refine, repeat_analysis_is_stable_and_ass_serialization_keeps_target_frames) {
    std::vector<int> timecodes;
    for (int i = 0; i < 250; ++i) timecodes.push_back(i * 40 + (i > 100 ? (i - 100) * 10 : 0));
    for (auto fps : {agi::vfr::Framerate(25, 1), agi::vfr::Framerate(24000, 1001), agi::vfr::Framerate(timecodes)}) {
        AssFile f; Line(f, Start(fps, 50) + 120, End(fps, 150) - 120);
        auto p = scene_refine::Prepare(f, All(f), {{0}, {50}, {150}, {999}}, 250, fps, {}, Quiet());
        ASSERT_TRUE(p.changes[0].Selectable());
        std::string error;
        auto updates = scene_refine::Selected(p, {0}, error);
        ASSERT_EQ(1u, updates.size());
        EXPECT_EQ(50, fps.FrameAtTime(agi::Time(updates[0].Start.GetAssFormatted()), agi::vfr::START));
        EXPECT_EQ(149, fps.FrameAtTime(agi::Time(updates[0].End.GetAssFormatted()), agi::vfr::END));
        static_cast<AssDialogueBase&>(f.Events.front()) = updates[0];
        auto again = scene_refine::Prepare(f, All(f), {{50}, {150}}, 250, fps, {}, Quiet());
        EXPECT_FALSE(again.changes[0].Changed());
    }
}
TEST(scene_refine, existing_overlaps_are_kept_and_not_retimed) {
    AssFile f; agi::vfr::Framerate fps(25, 1);
    Line(f, 2100, 5800); Line(f, 5000, 8000, "Concurrent", "Other style");
    auto p = scene_refine::Prepare(f, All(f), {{50}, {150}}, 250, fps, {}, Quiet());
    for (auto const& c : p.changes) { EXPECT_FALSE(c.Selectable()); EXPECT_EQ(scene_refine::Reason::Overlap, c.reason); }
}
TEST(scene_refine, large_distances_cannot_move_a_sentence_past_another_sentence) {
    AssFile f; agi::vfr::Framerate fps(25, 1);
    auto& first = Line(f, 500, 1100, "First"); Line(f, 1500, 2100, "Second");
    scene_refine::Options options; options.distances = {10000, 10000, 10000, 10000};
    auto p = scene_refine::Prepare(f, {first.Id}, {{100}, {120}}, 250, fps, options, Quiet());
    ASSERT_EQ(1u, p.changes.size()); EXPECT_FALSE(p.changes[0].Selectable());
    EXPECT_EQ(scene_refine::Reason::Conflict, p.changes[0].reason);
}
TEST(scene_refine, cancelled_planning_never_mutates_its_input) {
    AssFile f; agi::vfr::Framerate fps(25, 1); auto& row = Line(f, 2100, 5800);
    EXPECT_THROW(scene_refine::Prepare(f, All(f), {{50}, {150}}, 250, fps, {}, {}, [] { return true; }), agi::UserCancelException);
    EXPECT_EQ(2100, int(row.Start)); EXPECT_EQ(5800, int(row.End)); EXPECT_EQ("A short sentence", row.Text.get());
}
TEST(scene_refine, real_vad_reports_speech_on_the_original_sample_timeline) {
    auto model = std::getenv("AEGISUB_WHISPER_VAD");
    if (!model || !transcribe::CanRunLocal()) GTEST_SKIP() << "No VAD model supplied";
    auto wav = agi::fs::path(AEGISUB_SOURCE_ROOT) / "subprojects/whisper.cpp-1.9.5/samples/jfk.wav";
    auto audio = agi::CreateConvertAudioProvider(agi::CreatePCMAudioProvider(wav, nullptr));
    auto samples = agi::ResampleToFloat(*audio, 16000);
    auto voice = transcribe::DetectVoice(model, samples, nullptr);
    ASSERT_FALSE(voice.empty());
    for (auto v : voice) { EXPECT_GE(v.start, 0); EXPECT_GT(v.end, v.start); EXPECT_LE(v.end, 11100); }
    EXPECT_LT(voice.front().start, 2000); EXPECT_GT(voice.back().end, 9000);
}
