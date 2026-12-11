// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
// Storage and group-operation integration using the real controller and ASS codec.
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
#include "animation_group.h"
#include "animation_tags.h"
#include "command/command.h"
#include "command/edit.h"
#include <libaegisub/cajun/reader.h>
#include <libaegisub/cajun/writer.h>
#include "../support/live_model_test_access.h"
#include <algorithm>
#include <functional>
#include <fstream>
#include <map>
#include <sstream>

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
    using J=json::UnknownElement;
    static json::Object& object(J& v) { return static_cast<json::Object&>(v); }
    static json::Array& array(J& v) { return static_cast<json::Array&>(v); }
    static J& field(J& v,char const* key) { return object(v).at(key); }
    static std::string text(J const& v) { return static_cast<json::String const&>(v); }
    static J parse(std::string const& text) { J v; std::istringstream in(text); json::Reader::Read(v,in); return v; }
    static std::string dump(J const& v) { std::ostringstream out; agi::JsonWriter::Write(v,out); return out.str(); }
    J group_json() { return parse(payloads(live(),live().Events.front()).at("fx.animation.group")); }
    std::string uid() { return animation_group::GroupForRow(live(),live().Events.front()); }
    std::set<int> all() { std::set<int> ids; for(auto const& r:live().Events) ids.insert(r.Id); return ids; }
    std::vector<std::string> apply(animation_group::Operation op, std::set<int> ids={}) {
        if(ids.empty()) ids.insert(live().Events.front().Id);
        auto plan=animation_group::Prepare(c.get(),op,ids);
        auto groups=plan.groups;
        animation_group::Publish(c.get(),std::move(plan)); return groups;
    }
    void change_group(std::function<void(J&)> const& change) {
        auto j=group_json(); change(j);
        auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope);
        auto edit=c->subtitleAccess->Edit(scope->Lease());
        auto entries=live().GetExtradata(live().Events.front().ExtradataIds);
        auto e=std::find_if(entries.begin(),entries.end(),[](auto const& e){return e.key=="fx.animation.group";});
        ASSERT_NE(entries.end(),e); edit.SetExtradataValue(e->id,dump(j));
        edit.Commit("Arrange group contract fixture",AssFile::COMMIT_EXTRADATA);
    }
    void ordinary(bool short_line=false) {
        AssFile file(live()); file.Events.clear_and_dispose([](auto row){delete row;});
        auto source=new AssDialogue;
        source->Text=R"({\pos(320,240)\fad(12,34)\bord2}Fade preset)";
        source->Start=1003; source->End=short_line ? 1104 : 3007;
        source->Actor="original actor"; source->Layer=3; source->Margin={10,20,30};
        source->ExtradataIds=std::vector<uint32_t>{file.AddExtradata("another.plugin","source metadata")};
        file.Events.push_back(*source);
        auto unrelated=new AssDialogue; unrelated->Text="Unrelated fx line"; unrelated->Effect="fx";
        unrelated->Start=4000; unrelated->End=5000;
        unrelated->ExtradataIds=std::vector<uint32_t>{file.AddExtradata("another.plugin","unrelated metadata")};
        file.Events.push_back(*unrelated);
        format.WriteFile(&file,"ordinary-fade-input.ass",0,"UTF-8");
        c->subsController->Load("ordinary-fade-input.ass","UTF-8");
        // Set precise runtime times through the actual ordinary-edit boundary.
        auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
        edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Start,agi::Time(1003));
        edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::End,agi::Time(short_line ? 1104 : 3007));
        edit.Commit("Arrange precise source times",AssFile::COMMIT_DIAG_TIME);
        c->selectionController->SetSelectionAndActiveIDs({live().Events.front().Id},live().Events.front().Id);
    }
    void undo_redo(std::vector<std::string> const& before, std::vector<Payloads> const& metadata) {
        auto after=rows(live()); auto after_metadata=row_payloads(live());
        c->subsController->Undo(); EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live()));
        c->subsController->Redo(); EXPECT_EQ(after,rows(live())); EXPECT_EQ(after_metadata,row_payloads(live()));
    }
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

using Op=animation_group::Operation;
TEST_F(animation_persistence, explicit_migration_is_atomic_preserves_extensions_and_is_idempotent) {
    change_group([](J& j){object(j)["extension"]="keep this";});
    auto before=row_payloads(live()); auto old_rows=rows(live());
    apply(Op::Migrate);
    auto j=group_json(); EXPECT_EQ(2,static_cast<json::Integer const&>(field(j,"version")));
    EXPECT_EQ("enabled",text(field(j,"state"))); EXPECT_EQ("keep this",text(field(j,"extension")));
    for(auto& s:array(field(j,"sources"))) EXPECT_TRUE(array(field(s,"extradata")).empty());
    auto migrated=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    std::ofstream("animation-group-v2.sample.json",std::ios::binary)<<dump(j);
    EXPECT_TRUE(apply(Op::Migrate).empty()); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    c->subsController->Undo(); EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(old_rows,rows(live()));
    c->subsController->Redo(); EXPECT_EQ(migrated,row_payloads(live()));
    save("migrated-group.ass"); c->subsController->Load("migrated-group.ass","UTF-8");
    animation_group::Validate(live(),uid()); EXPECT_EQ(migrated,row_payloads(live()));
}

TEST_F(animation_persistence, disabling_restores_source_fields_metadata_and_precise_times_after_reopen) {
    change_group([](J& j){
        auto& sources=array(field(j,"sources")); auto& s=sources[0];
        object(s)["actor"]="original actor"; object(s)["effect"]="original effect";
        object(s)["layer"]=7; array(field(s,"margins"))[0]=123;
        object(sources[1])["was_comment"]=true;
    });
    int unrelated_id;
    {
        auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto& f=LiveWriteForTest(*c);
        auto ids=f.Events.front().ExtradataIds.get(); ids.push_back(f.AddExtradata("another.plugin","opaque bytes 中文")); f.Events.front().ExtradataIds=ids;
        auto other=new AssDialogue; other->Text="unrelated"; other->Effect="fx"; unrelated_id=other->Id; f.Events.push_back(*other);
        f.Commit("Arrange unrelated content",AssFile::COMMIT_DIAG_ADDREM|AssFile::COMMIT_EXTRADATA);
    }
    apply(Op::Migrate); auto enabled=row_payloads(live());
    apply(Op::Disable);
    ASSERT_EQ(3u,live().Events.size()); auto const& source=live().Events.front();
    EXPECT_FALSE(source.Comment); EXPECT_EQ("未来へ",source.Text.get());
    EXPECT_EQ("original actor",source.Actor.get()); EXPECT_EQ("original effect",source.Effect.get());
    EXPECT_EQ(7,source.Layer); EXPECT_EQ(123,source.Margin[0]);
    EXPECT_EQ(1003,source.Start.GetMilliseconds()); EXPECT_EQ(3007,source.End.GetMilliseconds());
    EXPECT_TRUE(std::next(live().Events.begin())->Comment);
    EXPECT_EQ(unrelated_id,live().Events.back().Id); EXPECT_EQ("fx",live().Events.back().Effect.get());
    EXPECT_EQ("opaque bytes 中文",payloads(live(),source).at("another.plugin"));
    auto disabled=row_payloads(live()); EXPECT_TRUE(apply(Op::Disable).empty());
    c->subsController->Undo(); EXPECT_EQ(5u,live().Events.size()); EXPECT_EQ(enabled,row_payloads(live()));
    c->subsController->Redo(); EXPECT_EQ(disabled,row_payloads(live()));
    save("disabled-group.ass"); c->subsController->Load("disabled-group.ass","UTF-8");
    EXPECT_EQ(disabled,row_payloads(live())); animation_group::Validate(live(),uid());
    EXPECT_EQ(1003,live().Events.front().Start.GetMilliseconds()); EXPECT_EQ(3007,live().Events.front().End.GetMilliseconds());
}

TEST_F(animation_persistence, complete_copy_remaps_all_identities_but_preserves_template_seed_text_and_original) {
    change_group([](J& j){
        auto& k=array(field(j,"keyframes"))[0]; auto& t=field(k,"time");
        object(t)["anchor"]="unit.start"; object(t)["unit_uid"]="u1";
        object(t)["source_uid"]=text(field(array(field(j,"sources"))[0],"source_uid"));
        object(j)["extension"]=text(field(j,"group_uid")); // must not be globally string-replaced
    });
    apply(Op::Migrate); auto before=row_payloads(live()); auto original_uid=uid(); auto old=group_json();
    auto copies=apply(Op::Duplicate,all()); ASSERT_EQ(1u,copies.size()); EXPECT_NE(original_uid,copies[0]);
    ASSERT_EQ(8u,live().Events.size()); animation_group::Validate(live(),copies[0]); animation_group::Validate(live(),original_uid);
    auto first_copy=std::next(live().Events.begin(),4);
    auto copy_runtime_id=first_copy->Id;
    auto copy=parse(payloads(live(),*first_copy).at("fx.animation.group"));
    EXPECT_EQ(original_uid,text(field(copy,"extension")));
    EXPECT_EQ(dump(field(old,"template")),dump(field(copy,"template")));
    EXPECT_EQ(dump(field(old,"random")),dump(field(copy,"random")));
    for(auto [table,id]:{std::pair{"sources","source_uid"},{"instances","instance_uid"},{"layers","layer_uid"},{"units","uid"}}) {
        auto& a=array(field(old,table)); auto& b=array(field(copy,table)); ASSERT_EQ(a.size(),b.size());
        for(size_t i=0;i<a.size();++i) EXPECT_NE(text(field(a[i],id)),text(field(b[i],id)));
    }
    auto& a=array(field(field(old,"generation"),"output_uids")); auto& b=array(field(field(copy,"generation"),"output_uids"));
    for(size_t i=0;i<a.size();++i) EXPECT_NE(text(a[i]),text(b[i]));
    auto original=live().Events.begin();
    for(size_t i=0;i<4;++i,++original) EXPECT_EQ(before[i],payloads(live(),*original));
    auto copied=row_payloads(live());
    c->subsController->Undo(); EXPECT_EQ(before,row_payloads(live()));
    c->subsController->Redo(); EXPECT_EQ(copied,row_payloads(live()));
    apply(Op::Disable,{copy_runtime_id});
    EXPECT_EQ(6u,live().Events.size()); animation_group::Validate(live(),original_uid);
    save("copied-groups.ass"); c->subsController->Load("copied-groups.ass","UTF-8");
    animation_group::Validate(live(),copies[0]); animation_group::Validate(live(),original_uid);
}

TEST_F(animation_persistence, copying_disabled_group_preserves_restoration_and_rejects_partial_selection) {
    apply(Op::Migrate); auto before=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    EXPECT_THROW(apply(Op::Duplicate,{live().Events.front().Id}),std::exception);
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    apply(Op::Disable); auto copies=apply(Op::Duplicate,all());
    EXPECT_EQ(4u,live().Events.size()); animation_group::Validate(live(),copies.at(0));
    for(auto const& row:live().Events) EXPECT_FALSE(row.Comment);
}

TEST_F(animation_persistence, future_version_is_preserved_and_all_group_operations_refuse_it) {
    change_group([](J& j){object(j)["version"]=999;});
    save("future-animation.ass"); c->subsController->Load("future-animation.ass","UTF-8");
    auto before=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    for(auto op:{Op::Migrate,Op::Disable,Op::Duplicate}) EXPECT_THROW(apply(op,all()),std::exception);
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
}

TEST_F(animation_persistence, malformed_migrations_never_change_rows_metadata_or_history) {
    std::vector<std::function<void(J&)>> invalid{
        [](J& j){object(j)["version"]=true;},
        [](J& j){object(j)["state"]="conflicting v1 extension";},
        [](J& j){object(field(j,"random"))["seed"]="18446744073709551616";},
        [](J& j){object(array(field(j,"resources"))[0])["relative_path"]="../font.ttf";},
        [](J& j){object(array(field(j,"keyframes"))[0])["value"]=true;},
        [](J& j){object(array(field(j,"keyframes"))[0])["value"]=5;},
        [](J& j){object(field(array(field(j,"keyframes"))[0],"time"))["source_uid"]="missing";},
        [](J& j){object(array(field(j,"units"))[0])["span_utf8"]=parse("[1,6]");},
        [](J& j){object(array(field(j,"sources"))[0])["was_comment"]=1;},
    };
    auto baseline=payloads(live(),live().Events.front()).at("fx.animation.group");
    for(size_t i=0;i<invalid.size();++i) {
        SCOPED_TRACE(i);
        change_group([&](J& j){j=parse(baseline);invalid[i](j);});
        auto before=row_payloads(live()); auto row_data=rows(live()); auto history=c->subsController->GetUndoDescription();
        EXPECT_THROW(apply(Op::Migrate),std::exception);
        EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(row_data,rows(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    }
}

TEST_F(animation_persistence, abandoned_and_stale_plans_leave_no_partial_results) {
    auto before=row_payloads(live()); auto initial=c->subsController->GetUndoDescription();
    { auto abandoned=animation_group::Prepare(c.get(),Op::Migrate,{live().Events.front().Id}); }
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(initial,c->subsController->GetUndoDescription());
    auto stale=animation_group::Prepare(c.get(),Op::Migrate,{live().Events.front().Id});
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Actor,std::string("external edit"));
      edit.Commit("External edit",AssFile::COMMIT_DIAG_META); }
    auto row_data=rows(live()); auto history=c->subsController->GetUndoDescription();
    EXPECT_THROW(animation_group::Publish(c.get(),std::move(stale)),LuaSubtitleRejected);
    EXPECT_EQ(row_data,rows(live())); EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
}

TEST_F(animation_persistence, damaged_group_ownership_refuses_restoration_and_copying) {
    apply(Op::Migrate);
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto& file=LiveWriteForTest(*c);
      delete &file.Events.front(); file.Commit("Remove primary fixture",AssFile::COMMIT_DIAG_ADDREM); }
    auto before=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    for(auto op:{Op::Migrate,Op::Disable,Op::Duplicate}) EXPECT_THROW(apply(op,all()),std::exception);
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
}

TEST_F(animation_persistence, metadata_conflict_is_not_overwritten_when_disabling) {
    apply(Op::Migrate);
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto& f=LiveWriteForTest(*c);
      auto ids=f.Events.front().ExtradataIds.get(); ids.push_back(f.AddExtradata("another.plugin","new user data"));
      f.Events.front().ExtradataIds=ids; f.Commit("External metadata",AssFile::COMMIT_EXTRADATA); }
    auto before=row_payloads(live()); EXPECT_THROW(apply(Op::Disable),std::exception);
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(4u,live().Events.size());
}

TEST_F(animation_persistence, native_commands_migrate_duplicate_and_disable_with_one_undo_each) {
    cmd::call("animation/group/migrate",c.get());
    c->selectionController->SetSelectionAndActiveIDs(all(),live().Events.front().Id);
    cmd::call("edit/line/duplicate",c.get()); ASSERT_EQ(8u,live().Events.size());
    cmd::call("animation/group/disable",c.get()); EXPECT_EQ(6u,live().Events.size());
    c->subsController->Undo(); EXPECT_EQ(8u,live().Events.size());
    c->subsController->Undo(); EXPECT_EQ(4u,live().Events.size());
    c->subsController->Undo(); auto j=group_json(); EXPECT_EQ(1,static_cast<json::Integer const&>(field(j,"version")));
}

TEST_F(animation_persistence, plain_paste_never_aliases_original_group_and_comparison_blocks_group_commands) {
    auto before=row_payloads(live());
    auto comparison=c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(comparison);
    for(auto op:{Op::Migrate,Op::Disable,Op::Duplicate}) EXPECT_THROW(apply(op,all()),LuaSubtitleRejected);
    EXPECT_EQ(before,row_payloads(live())); comparison.reset();
    auto raw=live().Events.front().GetEntryData();
    cmd::PasteSubtitleLines(c.get(),raw);
    EXPECT_EQ(5u,live().Events.size());
    auto pasted=c->selectionController->ReadActiveLine(); ASSERT_NE(nullptr,pasted);
    EXPECT_TRUE(animation_group::GroupForRow(live(),*pasted).empty());
    auto group=animation_group::GroupForRow(live(),*std::next(live().Events.begin()));
    animation_group::Validate(live(),group);
}

TEST_F(animation_persistence, externally_changed_disabled_times_are_preserved_on_load) {
    apply(Op::Migrate); apply(Op::Disable);
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Start,agi::Time(1500));
      edit.Commit("External timing",AssFile::COMMIT_DIAG_TIME); }
    save("disabled-external.ass"); c->subsController->Load("disabled-external.ass","UTF-8");
    EXPECT_EQ(1500,live().Events.front().Start.GetMilliseconds());
}

TEST_F(animation_persistence, duplicate_identity_and_conflicting_output_owner_fail_without_any_write) {
    apply(Op::Migrate);
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto& f=LiveWriteForTest(*c);
      auto duplicate=new AssDialogue(f.Events.front()); f.Events.push_back(*duplicate);
      f.Commit("Arrange identity collision",AssFile::COMMIT_DIAG_ADDREM); }
    auto before=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    for(auto op:{Op::Disable,Op::Duplicate,Op::Migrate}) EXPECT_THROW(apply(op,all()),std::exception);
    EXPECT_EQ(before,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    c->subsController->Undo();
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      auto const& output=*std::next(live().Events.begin()); auto id=output.ExtradataIds.get().front();
      auto owner=parse(payloads(live(),output).at("fx.animation.output"));
      object(owner)["instance_uid"]="i2"; edit.SetExtradataValue(id,dump(owner));
      edit.Commit("Arrange invalid owner",AssFile::COMMIT_EXTRADATA); }
    before=row_payloads(live()); EXPECT_THROW(apply(Op::Disable),std::exception); EXPECT_EQ(before,row_payloads(live()));
}

TEST_F(animation_persistence, marker_extensions_survive_migration_copy_and_disable) {
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      for(auto const& e:live().Extradata) if(e.key=="fx.animation.source" || e.key=="fx.animation.output") {
          auto marker=parse(e.value); object(marker)["plugin_extension"]="keep marker extension";
          edit.SetExtradataValue(e.id,dump(marker));
      }
      edit.Commit("Arrange marker extensions",AssFile::COMMIT_EXTRADATA); }
    apply(Op::Migrate); auto copies=apply(Op::Duplicate,all());
    for(auto const& row:live().Events) for(auto const& e:live().GetExtradata(row.ExtradataIds))
        if(e.key=="fx.animation.source" || e.key=="fx.animation.output") {
            auto marker=parse(e.value); EXPECT_EQ("keep marker extension",text(field(marker,"plugin_extension")));
        }
    auto copy_source=std::next(live().Events.begin(),4)->Id; apply(Op::Disable,{copy_source});
    for(auto const& row:live().Events) for(auto const& e:live().GetExtradata(row.ExtradataIds)) if(e.key=="fx.animation.source") {
        auto marker=parse(e.value); EXPECT_EQ("keep marker extension",text(field(marker,"plugin_extension")));
    }
    animation_group::Validate(live(),copies.at(0));
}

TEST_F(animation_persistence, local_identity_domains_remap_independently_even_when_strings_overlap) {
    change_group([](J& j){
        auto& unit=array(field(j,"units"))[0]; object(unit)["uid"]="i1";
        auto& t=field(array(field(j,"keyframes"))[0],"time");
        object(t)["anchor"]="unit.start"; object(t)["unit_uid"]="i1";
        object(t)["source_uid"]=text(field(unit,"source_uid"));
    });
    apply(Op::Migrate); auto copies=apply(Op::Duplicate,all());
    animation_group::Validate(live(),copies.at(0));
    auto copy=parse(payloads(live(),*std::next(live().Events.begin(),4)).at("fx.animation.group"));
    auto unit=text(field(array(field(copy,"units"))[0],"uid"));
    auto instance=text(field(array(field(copy,"instances"))[0],"instance_uid"));
    EXPECT_NE(unit,instance);
    EXPECT_EQ(unit,text(field(field(array(field(copy,"keyframes"))[0],"time"),"unit_uid")));
}

TEST_F(animation_persistence, builtin_fade_native_lifecycle_persists_regenerates_restores_and_enables) {
    ordinary(); auto original=rows(live()); auto metadata=row_payloads(live());
    auto unrelated=live().Events.back().GetEntryData(); auto unrelated_meta=payloads(live(),live().Events.back());
    EXPECT_FALSE(cmd::get("animation/group/regenerate")->Validate(c.get()));
    EXPECT_TRUE(cmd::get("animation/preset/fade")->Validate(c.get()));
    cmd::call("animation/preset/fade",c.get()); ASSERT_EQ(3u,live().Events.size());
    auto group=uid(); auto j=group_json(); auto sid=text(field(j,"primary_source_uid"));
    auto output_id=text(array(field(field(j,"generation"),"output_uids"))[0]);
    EXPECT_EQ("ready",text(field(field(j,"generation"),"state")));
    EXPECT_NE(std::string(64,'0'),text(field(field(j,"generation"),"input_sha256")));
    auto const& output=*std::next(live().Events.begin());
    EXPECT_TRUE(live().Events.front().Comment); EXPECT_FALSE(output.Comment);
    auto animation=animation::Read(output.Text,2004); ASSERT_TRUE(animation.fade);
    EXPECT_EQ(200,animation.fade->t2); EXPECT_EQ(1804,animation.fade->t3);
    EXPECT_EQ(1003,output.Start.GetMilliseconds()); EXPECT_EQ(3007,output.End.GetMilliseconds());
    EXPECT_NE(std::string::npos,output.Text.get().find("\\pos(320,240)"));
    EXPECT_EQ(std::string::npos,output.Text.get().find("\\fad(12,34)"));
    EXPECT_EQ("source metadata",payloads(live(),output).at("another.plugin"));
    undo_redo(original,metadata);
    save("builtin-fade-generated.ass");
    // A baked ASS used by the independent renderer contains only visible lines.
    AssFile baked(live());
    baked.Events.remove_and_dispose_if([](auto const& row){return row.Comment;},[](auto row){delete row;});
    for(auto& row:baked.Events) animation_group::StripForPlainCopy(baked,row);
    format.WriteFile(&baked,"builtin-fade-export.ass",0,"UTF-8");
    c->subsController->Load("builtin-fade-generated.ass","UTF-8");
    EXPECT_EQ(1003,live().Events.front().Start.GetMilliseconds());
    auto before=rows(live()); metadata=row_payloads(live());
    cmd::call("animation/group/regenerate",c.get()); ASSERT_EQ(3u,live().Events.size());
    j=group_json(); EXPECT_EQ(group,uid()); EXPECT_EQ(sid,text(field(j,"primary_source_uid")));
    EXPECT_EQ(output_id,text(array(field(field(j,"generation"),"output_uids"))[0]));
    EXPECT_EQ(2004,std::next(live().Events.begin())->End.GetMilliseconds()-std::next(live().Events.begin())->Start.GetMilliseconds());
    EXPECT_EQ(1003,std::next(live().Events.begin())->Start.GetMilliseconds()); EXPECT_EQ(3007,std::next(live().Events.begin())->End.GetMilliseconds());
    undo_redo(before,metadata);
    before=rows(live()); metadata=row_payloads(live());
    cmd::call("animation/group/disable",c.get()); ASSERT_EQ(2u,live().Events.size());
    AssDialogue restored(static_cast<AssDialogueBase const&>(live().Events.front())); animation_group::StripForPlainCopy(live(),restored);
    EXPECT_EQ(original[0],restored.GetEntryData());
    EXPECT_FALSE(live().Events.front().Comment); EXPECT_EQ(1003,live().Events.front().Start.GetMilliseconds());
    EXPECT_EQ(3007,live().Events.front().End.GetMilliseconds());
    EXPECT_EQ(R"({\pos(320,240)\fad(12,34)\bord2}Fade preset)",live().Events.front().Text.get());
    EXPECT_EQ(3,live().Events.front().Layer); EXPECT_EQ((std::array<int,3>{10,20,30}),live().Events.front().Margin);
    EXPECT_EQ("original actor",live().Events.front().Actor.get());
    undo_redo(before,metadata);
    save("builtin-fade-disabled.ass"); c->subsController->Load("builtin-fade-disabled.ass","UTF-8");
    before=rows(live()); metadata=row_payloads(live());
    EXPECT_THROW(apply(Op::Regenerate),std::exception); EXPECT_EQ(before,rows(live()));
    cmd::call("animation/group/enable",c.get()); ASSERT_EQ(3u,live().Events.size());
    j=group_json(); EXPECT_EQ(group,uid()); EXPECT_EQ(sid,text(field(j,"primary_source_uid")));
    EXPECT_NE(output_id,text(array(field(field(j,"generation"),"output_uids"))[0]));
    undo_redo(before,metadata);
    auto enabled=rows(live()); auto enabled_meta=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    cmd::call("animation/group/enable",c.get()); EXPECT_EQ(enabled,rows(live())); EXPECT_EQ(enabled_meta,row_payloads(live()));
    EXPECT_EQ(history,c->subsController->GetUndoDescription());
    apply(Op::Regenerate); EXPECT_EQ(enabled,rows(live())); EXPECT_EQ(enabled_meta,row_payloads(live()));
    EXPECT_EQ(unrelated,live().Events.back().GetEntryData()); EXPECT_EQ(unrelated_meta,payloads(live(),live().Events.back()));
    save("builtin-fade-enabled.ass"); c->subsController->Load("builtin-fade-enabled.ass","UTF-8");
    apply(Op::Regenerate); animation_group::Validate(live(),group); EXPECT_EQ(3u,live().Events.size());
}

TEST_F(animation_persistence, builtin_fade_short_lines_replace_existing_fades_and_keep_exact_duration) {
    ordinary(true); auto plan=animation_group::Prepare(c.get(),Op::Generate,{live().Events.front().Id},{300,100});
    animation_group::Publish(c.get(),std::move(plan));
    auto const& output=*std::next(live().Events.begin()); auto parsed=animation::Read(output.Text,101);
    ASSERT_TRUE(parsed.fade); EXPECT_EQ(75,parsed.fade->t2); EXPECT_EQ(75,parsed.fade->t3); EXPECT_EQ(101,parsed.fade->t4);
    EXPECT_EQ(1003,output.Start.GetMilliseconds()); EXPECT_EQ(1104,output.End.GetMilliseconds());
    EXPECT_TRUE(animation::Read(output.Text,101).position.has_value());
    EXPECT_EQ(std::string::npos,output.Text.get().find("\\fade("));
    EXPECT_EQ(std::string::npos,output.Text.get().find("\\fad(12,34)"));
    auto stable=rows(live()); apply(Op::Regenerate); EXPECT_EQ(stable,rows(live()));
    apply(Op::Disable); EXPECT_EQ(R"({\pos(320,240)\fad(12,34)\bord2}Fade preset)",live().Events.front().Text.get());
}

TEST_F(animation_persistence, builtin_fade_multiple_sources_are_separate_groups_and_mixed_selections_are_rejected) {
    ordinary(); auto before=rows(live()); auto metadata=row_payloads(live());
    auto groups=apply(Op::Generate,all()); ASSERT_EQ(2u,groups.size()); ASSERT_EQ(4u,live().Events.size());
    for(auto const& group:groups) animation_group::Validate(live(),group);
    EXPECT_NE(groups[0],groups[1]); undo_redo(before,metadata);
    c->subsController->Undo(); apply(Op::Generate);
    before=rows(live()); metadata=row_payloads(live());
    for(auto op:{Op::Generate,Op::Regenerate,Op::Enable}) EXPECT_THROW(apply(op,all()),std::exception);
    EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live()));
    // Existing complex and simple fade tags are both replaced in output only.
    c->subsController->Undo();
    std::string original=R"({\fade(255,50,255,0,10,70,100)\bord3}First{\fad(1,2)} second  )";
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Text,original); edit.Commit("Existing fade tags",AssFile::COMMIT_DIAG_TEXT); }
    apply(Op::Generate); auto const& output=*std::next(live().Events.begin());
    EXPECT_EQ(std::string::npos,output.Text.get().find("\\fade("));
    auto first=output.Text.get().find("\\fad("); ASSERT_NE(std::string::npos,first);
    EXPECT_EQ(std::string::npos,output.Text.get().find("\\fad(",first+1));
    save("builtin-fade-whitespace.ass"); c->subsController->Load("builtin-fade-whitespace.ass","UTF-8");
    EXPECT_EQ(original,live().Events.front().Text.get()); apply(Op::Regenerate); apply(Op::Disable);
    EXPECT_EQ(original,live().Events.front().Text.get());
}

TEST_F(animation_persistence, ass_event_text_keeps_trailing_spaces_with_optional_default_indentation) {
    {
        std::ofstream out("event-whitespace.ass",std::ios::binary);
        out << "[Script Info]  \nScriptType: v4.00+  \nTitle: trimmed metadata  \n[Events]  \n"
            << "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Dialogue spaces  \n"
            << "  Dialogue: 0,0:00:02.00,0:00:03.00,Default,,0,0,0,,Indented dialogue  \n"
            << "Comment: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,Comment spaces  \n"
            << "\tComment: 0,0:00:04.00,0:00:05.00,Default,,0,0,0,,Indented comment  \n";
    }
    AssFile file; read(file,"event-whitespace.ass"); ASSERT_EQ(4u,file.Events.size());
    auto row=file.Events.begin();
    EXPECT_EQ("Dialogue spaces  ",row->Text.get()); EXPECT_FALSE(row->Comment); ++row;
    EXPECT_EQ("Indented dialogue  ",row->Text.get()); EXPECT_FALSE(row->Comment); ++row;
    EXPECT_EQ("Comment spaces  ",row->Text.get()); EXPECT_TRUE(row->Comment); ++row;
    EXPECT_EQ("Indented comment  ",row->Text.get()); EXPECT_TRUE(row->Comment);
    EXPECT_EQ("trimmed metadata",file.GetScriptInfo("Title"));
    // preserve_whitespace retains its previous strict treatment of indentation.
    { std::ofstream out("event-preserve-whitespace.ass",std::ios::binary);
      out << "[Script Info]\nScriptType: v4.00+\n[Events]\n"
          << "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Preserved  \n"
          << " Dialogue: 0,0:00:02.00,0:00:03.00,Default,,0,0,0,,Still ignored  \n"; }
    AssFile strict; SubtitleReadOptions options; options.preserve_whitespace=true;
    format.ReadFile(&strict,"event-preserve-whitespace.ass",0,"UTF-8",options);
    ASSERT_EQ(1u,strict.Events.size()); EXPECT_EQ("Preserved  ",strict.Events.front().Text.get());
}

TEST_F(animation_persistence, builtin_fade_copy_groups_regenerate_and_enable_independently) {
    ordinary(); apply(Op::Generate); auto original_group=uid();
    auto source=live().Events.begin(); auto output=std::next(source);
    auto copies=apply(Op::Duplicate,{source->Id,output->Id}); ASSERT_EQ(1u,copies.size()); ASSERT_EQ(5u,live().Events.size());
    auto original_rows=std::vector<std::string>{live().Events.front().GetEntryData(),std::next(live().Events.begin())->GetEntryData()};
    auto copy_source=std::next(live().Events.begin(),2)->Id;
    auto before=rows(live()); auto metadata=row_payloads(live()); apply(Op::Regenerate,{copy_source}); undo_redo(before,metadata);
    before=rows(live()); metadata=row_payloads(live()); apply(Op::Disable,{copy_source}); ASSERT_EQ(4u,live().Events.size()); undo_redo(before,metadata);
    before=rows(live()); metadata=row_payloads(live()); apply(Op::Enable,{copy_source}); ASSERT_EQ(5u,live().Events.size()); undo_redo(before,metadata);
    EXPECT_EQ(original_rows[0],live().Events.front().GetEntryData()); EXPECT_EQ(original_rows[1],std::next(live().Events.begin())->GetEntryData());
    animation_group::Validate(live(),original_group); animation_group::Validate(live(),copies[0]);
    apply(Op::Disable,{live().Events.front().Id}); EXPECT_EQ(4u,live().Events.size());
    apply(Op::Regenerate,{copy_source}); EXPECT_EQ(4u,live().Events.size());
    apply(Op::Disable,{copy_source}); EXPECT_EQ(3u,live().Events.size());
    // Disabled copies have no output IDs to remap, and can still generate separately.
    auto copy2=apply(Op::Duplicate,{copy_source}); ASSERT_EQ(1u,copy2.size());
    auto newest=std::find_if(live().Events.begin(),live().Events.end(),[&](auto const& row){return animation_group::GroupForRow(live(),row)==copy2[0];});
    ASSERT_NE(live().Events.end(),newest); apply(Op::Enable,{newest->Id});
    animation_group::Validate(live(),copy2[0]); animation_group::Validate(live(),copies[0]); animation_group::Validate(live(),original_group);
}

TEST_F(animation_persistence, builtin_fade_cancel_stale_parameters_comments_and_comparison_are_atomic) {
    ordinary(); auto before=rows(live()); auto metadata=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
    { auto cancelled=animation_group::Prepare(c.get(),Op::Generate,{live().Events.front().Id}); }
    EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    for(auto parameters:{animation_group::FadeParameters{-1,200},animation_group::FadeParameters{200,600001}})
        EXPECT_THROW(animation_group::Prepare(c.get(),Op::Generate,{live().Events.front().Id},parameters),std::exception);
    EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live()));
    auto comparison=c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(comparison);
    EXPECT_THROW(apply(Op::Generate),LuaSubtitleRejected); EXPECT_EQ(before,rows(live())); comparison.reset();
    { auto writer=c->subtitleAccess->TryWrite(); ASSERT_TRUE(writer); EXPECT_THROW(apply(Op::Generate),LuaSubtitleRejected); }
    auto stale=animation_group::Prepare(c.get(),Op::Generate,{live().Events.front().Id});
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Comment,true); edit.Commit("Keep comment",AssFile::COMMIT_DIAG_META); }
    before=rows(live()); history=c->subsController->GetUndoDescription();
    EXPECT_THROW(animation_group::Publish(c.get(),std::move(stale)),LuaSubtitleRejected);
    EXPECT_THROW(apply(Op::Generate),std::exception); EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live()));
    EXPECT_EQ(history,c->subsController->GetUndoDescription()); EXPECT_FALSE(cmd::get("animation/preset/fade")->Validate(c.get()));
    c->subsController->Undo(); apply(Op::Generate);
    comparison=c->subtitleEditGate.TryBeginComparison(); ASSERT_TRUE(comparison);
    for(auto op:{Op::Regenerate,Op::Enable,Op::Disable}) EXPECT_THROW(apply(op),LuaSubtitleRejected);
}

TEST_F(animation_persistence, builtin_fade_unknown_template_parameters_and_source_edits_never_overwrite_data) {
    ordinary(); apply(Op::Generate); auto baseline=payloads(live(),live().Events.front()).at("fx.animation.group");
    std::vector<std::function<void(J&)>> invalid{
        [](J& j){object(field(j,"template"))["id"]="unknown.preset";},
        [](J& j){object(field(j,"template"))["revision"]=2;},
        [](J& j){object(field(j,"generation"))["engine_version"]="future-engine";},
        [](J& j){auto& p=array(field(array(field(field(field(j,"template"),"base_snapshot"),"nodes"))[0],"properties"))[0]; object(p)["value"]=-1;},
        [](J& j){auto& p=array(field(array(field(field(field(j,"template"),"base_snapshot"),"nodes"))[0],"properties"))[0]; object(p)["value"]=true;},
        [](J& j){object(j)["version"]=999;}
    };
    for(size_t i=0;i<invalid.size();++i) {
        SCOPED_TRACE(i); change_group([&](J& j){j=parse(baseline); invalid[i](j);});
        auto before=rows(live()); auto metadata=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
        for(auto op:{Op::Regenerate,Op::Enable}) EXPECT_THROW(apply(op),std::exception);
        EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription());
    }
    change_group([&](J& j){j=parse(baseline);});
    for(int field_index=0;field_index<4;++field_index) {
        { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease()); auto id=live().Events.front().Id;
          if(field_index==0) edit.SetDialogueField(id,&AssDialogueBase::Text,std::string("user changed source"));
          if(field_index==1) edit.SetDialogueField(id,&AssDialogueBase::Style,std::string("user style"));
          if(field_index==2) edit.SetDialogueField(id,&AssDialogueBase::Start,agi::Time(1500));
          if(field_index==3) { auto extras=payloads(live(),live().Events.front()); auto entries=live().GetExtradata(live().Events.front().ExtradataIds);
              for(auto const& e:entries) if(e.key=="another.plugin") edit.SetExtradataValue(e.id,"user metadata"); }
          edit.Commit("User source edit",AssFile::COMMIT_DIAG_FULL | AssFile::COMMIT_EXTRADATA); }
        auto before=rows(live()); auto metadata=row_payloads(live()); auto history=c->subsController->GetUndoDescription();
        for(auto op:{Op::Regenerate,Op::Enable,Op::Disable}) EXPECT_THROW(apply(op),std::exception);
        EXPECT_EQ(before,rows(live())); EXPECT_EQ(metadata,row_payloads(live())); EXPECT_EQ(history,c->subsController->GetUndoDescription()); c->subsController->Undo();
    }
    apply(Op::Disable);
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Actor,std::string("disabled edit")); edit.Commit("Disabled user edit",AssFile::COMMIT_DIAG_META); }
    auto before=rows(live()); EXPECT_THROW(apply(Op::Enable),std::exception); EXPECT_EQ(before,rows(live()));
    c->subsController->Undo(); apply(Op::Enable);
    // A real external timing change survives save/load and is still a conflict.
    { auto scope=c->subtitleAccess->TryWrite(); ASSERT_TRUE(scope); auto edit=c->subtitleAccess->Edit(scope->Lease());
      edit.SetDialogueField(live().Events.front().Id,&AssDialogueBase::Start,agi::Time(1500)); edit.Commit("External timing",AssFile::COMMIT_DIAG_TIME); }
    save("builtin-fade-external-edit.ass"); c->subsController->Load("builtin-fade-external-edit.ass","UTF-8");
    EXPECT_EQ(1500,live().Events.front().Start.GetMilliseconds()); before=rows(live()); EXPECT_THROW(apply(Op::Regenerate),std::exception); EXPECT_EQ(before,rows(live()));
}
}
