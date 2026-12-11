// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
// S0 storage probes: exercise the real controller and ASS codec. These do not
// implement animation regeneration, disabling, copying or migration.
#include <gtest/gtest.h>
#include <libaegisub/vfr.h>
#include "ass_attachment.h"
#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_info.h"
#include "ass_style.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "subtitle_format_ass.h"
#include "subtitle_project_access.h"
#include "../support/live_model_test_access.h"
#include <algorithm>
#include <map>

namespace {
using Payloads = std::map<std::string, std::string>;
Payloads payloads(AssFile const& file, AssDialogue const& row) {
    Payloads result;
    for (auto const& e : file.GetExtradata(row.ExtradataIds)) result.emplace(e.key, e.value);
    return result;
}
std::vector<Payloads> row_payloads(AssFile const& file) {
    std::vector<Payloads> result;
    for (auto const& row : file.Events) result.push_back(payloads(file, row));
    return result;
}
std::vector<std::string> rows(AssFile const& file) {
    std::vector<std::string> result;
    for (auto const& row : file.Events) result.push_back(row.GetEntryData());
    return result;
}
class animation_persistence : public testing::Test {
protected:
    std::unique_ptr<agi::Context> c;
    AssSubtitleFormat format;
    void SetUp() override {
        c = std::make_unique<agi::Context>();
        // Loading must never write a backup next to the tracked fixture.
        auto path = agi::fs::path(AEGISUB_SOURCE_ROOT) / "docs/animation-editor/s0/source-and-generated.sample.ass";
        AssFile file;
        format.ReadFile(&file, path, 0, "UTF-8");
        format.WriteFile(&file, "animation-input.ass", 0, "UTF-8");
        c->subsController->Load("animation-input.ass", "UTF-8");
    }
    AssFile const& live() { return c->subtitleAccess->Read(); }
    void read(AssFile& file, char const* name) { format.ReadFile(&file, name, 0, "UTF-8"); }
    void save(char const* name) { c->subsController->Save(name, "UTF-8"); }
};

TEST_F(animation_persistence, native_save_reopen_preserves_all_payloads_and_source_output_rows) {
    ASSERT_EQ(4u, live().Events.size());
    auto before = rows(live());
    auto metadata = row_payloads(live());
    auto runtime_id = live().Events.front().Id;
    save("animation-roundtrip.ass");
    c->subsController->Load("animation-roundtrip.ass", "UTF-8");
    EXPECT_EQ(before, rows(live()));
    EXPECT_EQ(metadata, row_payloads(live()));
    EXPECT_NE(runtime_id, live().Events.front().Id);
    EXPECT_TRUE(live().Events.front().Comment);
    EXPECT_FALSE(std::next(live().Events.begin())->Comment);
    // Repeat through another save; cleanup must not accumulate metadata.
    save("animation-roundtrip-2.ass");
    AssFile reopened; read(reopened, "animation-roundtrip-2.ass");
    EXPECT_EQ(metadata, row_payloads(reopened));
    EXPECT_EQ(4u, reopened.Extradata.size());
}

TEST_F(animation_persistence, millisecond_source_snapshot_survives_centisecond_event_serialization) {
    auto group = payloads(live(), live().Events.front()).at("fx.animation.group");
    EXPECT_NE(std::string::npos, group.find("\"start_ms\":1003"));
    EXPECT_NE(std::string::npos, group.find("\"end_ms\":3007"));
    save("animation-times.ass");
    AssFile reopened; read(reopened, "animation-times.ass");
    EXPECT_EQ(group, payloads(reopened, reopened.Events.front()).at("fx.animation.group"));
    EXPECT_EQ(1000, reopened.Events.front().Start.GetMilliseconds());
    EXPECT_EQ(3010, reopened.Events.front().End.GetMilliseconds());
}

TEST_F(animation_persistence, unknown_json_and_unrelated_metadata_are_preserved_opaquely) {
    std::string future = R"({"schema":"fx.animation.group","version":999,"opaque":{"value":"中文,#:{=1}"}})";
    {
        auto write = c->subtitleAccess->TryWrite(); ASSERT_TRUE(write);
        auto& file = LiveWriteForTest(*c); // fixture arrangement only
        auto& row = file.Events.front();
        auto ids = row.ExtradataIds.get();
        c->subtitleAccess->Edit(write->Lease()).SetExtradataValue(ids.front(), future);
        ids.push_back(file.AddExtradata("another.plugin", "keep\n中文,#:{}"));
        row.ExtradataIds = ids;
        file.Commit("Arrange opaque metadata", AssFile::COMMIT_EXTRADATA);
    }
    auto before = row_payloads(live());
    save("animation-opaque.ass");
    c->subsController->Load("animation-opaque.ass", "UTF-8");
    EXPECT_EQ(before, row_payloads(live()));
    EXPECT_EQ(future, payloads(live(), live().Events.front()).at("fx.animation.group"));
}

TEST_F(animation_persistence, metadata_edit_undo_redo_and_save_use_real_history) {
    auto before = row_payloads(live());
    auto id = live().Events.front().ExtradataIds.get().front();
    {
        auto write = c->subtitleAccess->TryWrite(); ASSERT_TRUE(write);
        auto edit = c->subtitleAccess->Edit(write->Lease());
        edit.SetExtradataValue(id, "{\"version\":1,\"probe\":true}");
        edit.Commit("Animation metadata probe", AssFile::COMMIT_EXTRADATA);
    }
    auto changed = row_payloads(live());
    EXPECT_NE(before, changed);
    c->subsController->Undo(); EXPECT_EQ(before, row_payloads(live()));
    c->subsController->Redo(); EXPECT_EQ(changed, row_payloads(live()));
    save("animation-history.ass");
    AssFile reopened; read(reopened, "animation-history.ass");
    EXPECT_EQ(changed, row_payloads(reopened));
}

TEST_F(animation_persistence, comparison_blocks_save_and_metadata_changes) {
    auto before = row_payloads(live());
    auto name = c->subsController->Filename();
    auto comparison = c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(comparison);
    EXPECT_FALSE(c->subtitleAccess->TryWrite());
    EXPECT_THROW(save("animation-blocked.ass"), SubtitleProjectBusy);
    EXPECT_EQ(name, c->subsController->Filename());
    EXPECT_EQ(before, row_payloads(live()));
}

TEST_F(animation_persistence, failed_save_preserves_filename_dirty_state_and_metadata) {
    auto before = row_payloads(live());
    auto name = c->subsController->Filename();
    auto dirty = c->subsController->IsModified();
    EXPECT_ANY_THROW(save("animation-missing-directory/output.ass"));
    EXPECT_EQ(name, c->subsController->Filename());
    EXPECT_EQ(dirty, c->subsController->IsModified());
    EXPECT_EQ(before, row_payloads(live()));
}

TEST_F(animation_persistence, deleting_primary_source_loses_group_but_keeps_dangling_markers) {
    // Record the storage hazard: S1 must detect/recover it, not silently regenerate.
    auto write = c->subtitleAccess->TryWrite(); ASSERT_TRUE(write);
    auto& file = LiveWriteForTest(*c);
    delete &file.Events.front();
    file.Commit("Delete primary source probe", AssFile::COMMIT_DIAG_ADDREM);
    write.reset();
    save("animation-orphan.ass");
    AssFile reopened; read(reopened, "animation-orphan.ass");
    EXPECT_EQ(3u, reopened.Events.size());
    EXPECT_EQ(3u, reopened.Extradata.size());
    EXPECT_TRUE(std::none_of(reopened.Extradata.begin(), reopened.Extradata.end(),
        [](auto const& e) { return e.key == "fx.animation.group"; }));
    EXPECT_EQ(2, std::count_if(reopened.Extradata.begin(), reopened.Extradata.end(),
        [](auto const& e) { return e.key == "fx.animation.output"; }));
    c->subsController->Undo(); EXPECT_EQ(4u, live().Events.size());
    EXPECT_TRUE(payloads(live(), live().Events.front()).count("fx.animation.group"));
}

TEST_F(animation_persistence, export_keeps_baked_rows_but_drops_authoring_payloads) {
    auto before = row_payloads(live());
    format.ExportFile(&live(), "animation-export.ass", 0, "UTF-8");
    AssFile reopened; read(reopened, "animation-export.ass");
    EXPECT_TRUE(reopened.Extradata.empty());
    ASSERT_EQ(live().Events.size(), reopened.Events.size());
    auto original = live().Events.begin();
    for (auto const& row : reopened.Events) {
        EXPECT_EQ(original->Text.get(), row.Text.get());
        EXPECT_EQ(original->Comment, row.Comment);
        ++original;
    }
    EXPECT_EQ(before, row_payloads(live()));
}

TEST_F(animation_persistence, missing_reference_never_resolves_to_next_id_and_reference_order_is_independent) {
    AssFile file;
    file.Extradata = {{1, "first", "one"}, {3, "third", "three"}};
    EXPECT_TRUE(file.GetExtradata({2}).empty());
    auto reversed = file.GetExtradata({3, 1});
    ASSERT_EQ(2u, reversed.size());
    EXPECT_EQ("third", reversed[0].key);
    EXPECT_EQ("first", reversed[1].key);
    auto row = new AssDialogue;
    row->ExtradataIds = std::vector<uint32_t>{2, 3, 1};
    file.Events.push_back(*row);
    file.CleanExtradata();
    EXPECT_EQ((std::vector<uint32_t>{1, 3}), row->ExtradataIds.get());
    EXPECT_EQ(2u, file.Extradata.size());
}
}
