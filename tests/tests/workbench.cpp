// SPDX-License-Identifier: ISC
#include "../../src/workbench_ui.h"
#include "../../src/workbench_store.h"
#include "../../src/workbench_internal.h"
#include "../../src/workbench_monitor.h"
#include "../../src/workbench_process.h"
#include "../../src/workbench_tools.h"
#include "../../src/workbench_browser.h"
#include "../../src/workbench_download.h"
#include "../../src/workbench_backup.h"
#include "../../src/workbench_release.h"
#include "../../src/workbench_downloads_page.h"
#include "../../src/auto4_base.h"
#include "../../src/compat.h"
#include "../../src/frame_main.h"
#include "../../src/include/aegisub/context.h"
#include "../../src/libresrc/libresrc.h"
#include "../../src/main.h"
#include "../../src/options.h"
#include "../../src/project.h"
#include "../../src/subs_controller.h"
#include "../../src/ass_exporter.h"

#include <libaegisub/cajun/writer.h>
#include <libaegisub/json.h>
#include <libaegisub/path.h>
#include <gtest/gtest.h>
#include <sqlite3.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/collpane.h>
#include <wx/choicdlg.h>
#include <wx/dirdlg.h>
#include <wx/display.h>
#include <wx/popupwin.h>
#include <wx/filedlg.h>
#include <wx/image.h>
#include <wx/infobar.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/dnd.h>
#include <wx/evtloop.h>
#include <wx/richmsgdlg.h>
#include <wx/srchctrl.h>
#include <wx/log.h>
#include <wx/modalhook.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/mstream.h>
#include <wx/radiobut.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textdlg.h>
#include <wx/textctrl.h>
#include <wx/weakref.h>

namespace {
using namespace workbench;
namespace fs = std::filesystem;

std::string Bytes(Path const& path) {
	std::ifstream input(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(input), {}};
}
void Put(Path const& path, std::string const& bytes) {
	std::ofstream output(path, std::ios::binary);
	output.exceptions(std::ios::badbit | std::ios::failbit);
	output << bytes;
	output.close();
}
json::UnknownElement Decode(std::string const& bytes) {
	std::istringstream input(bytes);
	return agi::json_util::parse(input);
}
void WriteJson(Path const& path, json::UnknownElement const& object) {
	std::ostringstream output;
	agi::JsonWriter::Write(object, output);
	Put(path, output.str());
}

class SqlFixture {
	std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, &sqlite3_close};
public:
	explicit SqlFixture(Path const& file) {
		sqlite3* raw = nullptr;
		auto status = sqlite3_open(file.string().c_str(), &raw);
		db.reset(raw);
		if (status != SQLITE_OK) throw std::runtime_error("Cannot open test database");
		Exec("PRAGMA foreign_keys=ON");
	}
	void Exec(std::string const& text) {
		auto sql = text.c_str();
		if (sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db.get()));
	}
	std::string Query(char const* sql) const {
		sqlite3_stmt* raw = nullptr;
		if (sqlite3_prepare_v2(db.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db.get()));
		std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> s(raw, &sqlite3_finalize);
		if (sqlite3_step(s.get()) != SQLITE_ROW) throw std::runtime_error("Expected a test query result");
		auto value = sqlite3_column_text(s.get(), 0);
		return value ? reinterpret_cast<char const*>(value) : "";
	}
};

// The test's own name, shortened on Windows, where deep restores and moves under the build folder would pass
// MAX_PATH: a prefix to recognise it by and a hash of the whole name to keep it apart from the others.
std::string TestFolderName() {
	std::string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
#ifdef _WIN32
	if (name.size() > 32) {
		uint32_t hash = 2166136261u;
		for (unsigned char c : name) hash = (hash ^ c) * 16777619u;
		char suffix[10];
		std::snprintf(suffix, sizeof suffix, "-%08x", hash);
		name = name.substr(0, 23) + suffix;
	}
#endif
	return name;
}

class workbench_storage : public testing::Test {
protected:
	Path root;
	Folders folders = DefaultFolders(Kind::Project);
	void SetUp() override {
		root = Path(fs::current_path()) / "workbench-storage" / TestFolderName();
		ASSERT_TRUE(fs::create_directories(root));
#ifdef _WIN32
		// The private temporary area lives in Local AppData on Windows: the test's own, not the account's.
		auto local = root / "local-app-data";
		fs::create_directories(local);
		ASSERT_EQ(0, _wputenv_s(L"LOCALAPPDATA", local.wstring().c_str()));
#endif
	}
};

#ifdef _WIN32
TEST_F(workbench_storage, directory_publication_waits_for_a_temporary_windows_handle_without_replacing_a_target) {
	auto source = root / "pending", destination = root / "published";
	fs::create_directory(source);
	auto handle = CreateFileW(source.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                          nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	ASSERT_NE(INVALID_HANDLE_VALUE, handle);
	std::jthread release([handle] { std::this_thread::sleep_for(std::chrono::milliseconds(120)); CloseHandle(handle); });
	EXPECT_TRUE(detail::MoveNoReplace(source, destination));
	release.join();
	EXPECT_TRUE(fs::is_directory(destination));
	EXPECT_FALSE(fs::exists(source));
	fs::create_directory(source);
	Put(destination / "keep.txt", "existing target");
	EXPECT_FALSE(detail::MoveNoReplace(source, destination));
	EXPECT_EQ("existing target", Bytes(destination / "keep.txt"));
	EXPECT_TRUE(fs::is_directory(source));
}
#endif

TEST_F(workbench_storage, directory_templates_apply_only_to_new_projects_and_series) {
	auto directory = root / "my templates";
	auto custom = folders;
	custom["subtitles"] = "生产/字幕";
	SaveTemplate(directory, Kind::Project, custom, LoadTemplate(directory, Kind::Project));
	auto old_template = LoadTemplate(directory, Kind::Project);
	auto first = Create(root, "第一集", Kind::Project, old_template.folders);
	EXPECT_TRUE(fs::is_directory(first.root / "生产/字幕"));
	EXPECT_EQ(custom, Open(first.root).folders);
	SaveTemplate(directory, Kind::Project, folders, old_template);
	EXPECT_THROW(SaveTemplate(directory, Kind::Project, custom, old_template), std::runtime_error);
	auto second = Create(root, "第二集", Kind::Project, LoadTemplate(directory, Kind::Project).folders);
	EXPECT_NE(first.id, second.id);
	EXPECT_TRUE(fs::is_directory(second.root / "subtitles"));
	EXPECT_EQ(custom, Open(first.root).folders);
	auto series = Create(root, "合集", Kind::Series, LoadTemplate(directory, Kind::Series).folders);
	EXPECT_TRUE(fs::is_regular_file(series.root / ".aeg/series.json"));
	EXPECT_TRUE(fs::is_directory(series.root / "episodes"));
	EXPECT_TRUE(fs::is_directory(series.root / ".aeg/covers"));
	EXPECT_EQ(Kind::Series, Open(series.root).kind);
	auto json = Decode(first.bytes);
	EXPECT_EQ("todo", static_cast<json::String const&>(static_cast<json::Object const&>(json).at("status")));
}

TEST_F(workbench_storage, registering_an_existing_folder_preserves_its_contents_and_rejects_a_second_registration) {
	auto material = root / "原片";
	fs::create_directory(material);
	Put(material / "movie.dat", "existing material");
	auto manifest = RegisterFolder(material, "旧素材", Kind::Project, folders);
	EXPECT_EQ("existing material", Bytes(material / "movie.dat"));
	EXPECT_FALSE(fs::exists(material / "video"));
	EXPECT_EQ(manifest.id, Open(material).id);
	EXPECT_ANY_THROW(RegisterFolder(material, "replacement", Kind::Series, DefaultFolders(Kind::Series)));
	EXPECT_ANY_THROW(Create(root, "原片", Kind::Project, folders));
	EXPECT_EQ(manifest.bytes, Open(material).bytes);
	EXPECT_EQ("existing material", Bytes(material / "movie.dat"));
}

TEST_F(workbench_storage, a_shared_template_round_trips_and_does_not_replace_unrelated_files) {
	auto library = root / "library", shared = root / "share.json";
	auto edited = folders;
	edited["video"] = "视频素材";
	ExportTemplate(shared, Kind::Project, edited);
	EXPECT_EQ(edited, ImportTemplate(shared, Kind::Project));
	EXPECT_ANY_THROW(ImportTemplate(shared, Kind::Series));
	auto defaults = LoadTemplate(library, Kind::Project);
	EXPECT_EQ(folders, defaults.folders);
	auto initial = Decode(Bytes(shared));
	auto id = static_cast<json::String const&>(static_cast<json::Object const&>(initial).at("template_id"));
	auto incoming = ImportTemplate(shared, Kind::Project);
	SaveTemplate(library, Kind::Project, incoming, defaults);
	auto project = Create(root, "from-template", Kind::Project, LoadTemplate(library, Kind::Project).folders);
	EXPECT_EQ(incoming, Open(project.root).folders);
	ExportTemplate(shared, Kind::Project, folders);
	auto updated = Decode(Bytes(shared));
	auto const& fields = static_cast<json::Object const&>(updated);
	EXPECT_EQ(id, static_cast<json::String const&>(fields.at("template_id")));
	EXPECT_EQ(2, static_cast<json::Integer const&>(fields.at("revision")));
	auto unrelated = root / "original.json";
	Put(unrelated, R"({"name":"unrelated document"})");
	EXPECT_ANY_THROW(ExportTemplate(unrelated, Kind::Project, folders));
	EXPECT_EQ(R"({"name":"unrelated document"})", Bytes(unrelated));
}

TEST_F(workbench_storage, invalid_templates_and_names_fail_before_creating_a_project) {
	for (std::string bad : {"../outside", ".aeg/elsewhere", "one//two", "one/two/", "one///two",
	                        "/tmp", "C:/temp", "AUX.txt", "audio", "a\\b", ""}) {
		auto invalid = folders;
		invalid["video"] = bad;
		EXPECT_ANY_THROW(Create(root, "bad", Kind::Project, invalid)) << bad;
		EXPECT_FALSE(fs::exists(root / "bad"));
	}
	EXPECT_ANY_THROW(Create(root, "..", Kind::Project, folders));
	EXPECT_ANY_THROW(Create(root, "test.", Kind::Project, folders));
}

TEST_F(workbench_storage, concurrent_or_external_writers_preserve_the_first_save_and_its_backup) {
	auto original = Create(root, "project", Kind::Project, folders);
	auto file = original.root / ".aeg/project.json";
	auto fields = Decode(original.bytes);
	static_cast<json::Object&>(fields)["custom"] = "preserve this extension";
	WriteJson(file, fields);
	auto left = Open(original.root), right = Open(original.root);
	EXPECT_ANY_THROW(Rename(original, "stale with same revision"));
	auto changed = Rename(left, "新名称");
	EXPECT_EQ(left.id, changed.id);
	EXPECT_EQ(left.revision + 1, changed.revision);
	EXPECT_EQ("新名称", Open(original.root).name);
	EXPECT_EQ(left.bytes, Bytes(original.root / ".aeg/backups/config/project-r1.json"));
	auto saved = Decode(changed.bytes);
	auto const& view = static_cast<json::Object const&>(saved);
	EXPECT_EQ("preserve this extension", static_cast<json::String const&>(view.at("custom")));
	EXPECT_EQ(1u, static_cast<json::Array const&>(view.at("history")).size());
	EXPECT_ANY_THROW(Rename(right, "late write"));
	EXPECT_ANY_THROW(Rename(changed, std::string("bad\0name", 8)));
	EXPECT_EQ(changed.bytes, Bytes(file));
}

TEST_F(workbench_storage, unreadable_future_ambiguous_and_conflicting_metadata_stay_untouched) {
	auto project = Create(root, "project", Kind::Project, folders);
	auto data = project.root / ".aeg", file = data / "project.json";
	auto reserved = data / "backups/config/project-r1.json";
	Put(reserved, "other backup");
	EXPECT_ANY_THROW(Rename(project, "cannot publish"));
	EXPECT_EQ("other backup", Bytes(reserved));
	EXPECT_EQ(project.bytes, Bytes(file));
	Put(data / "series.json", "other manifest");
	EXPECT_ANY_THROW(Open(project.root));
	ASSERT_TRUE(fs::remove(data / "series.json"));
	Put(file, "broken");
	EXPECT_ANY_THROW(Open(project.root));
	EXPECT_EQ("broken", Bytes(file));
	auto future = Decode(project.bytes);
	static_cast<json::Object&>(future)["schema_version"] = 999;
	WriteJson(file, future);
	auto expected = Bytes(file);
	EXPECT_ANY_THROW(Open(project.root));
	EXPECT_EQ(expected, Bytes(file));
}

TEST_F(workbench_storage, project_locations_survive_a_new_connection_and_reject_an_ambiguous_copy) {
	auto db = root / "machine/workbench.sqlite";
	auto first = Create(root, "first", Kind::Project, folders);
	auto second = Create(root, "second", Kind::Project, folders);
	{
		Index index(db);
		index.Remember(second);
		index.Remember(first);
		index.Remember(first);
	}
	Index reopened(db);
	auto page = reopened.List(0, 1);
	ASSERT_EQ(1u, page.size());
	EXPECT_EQ(first.id, page[0].id);
	EXPECT_EQ(first.root, page[0].root);
	EXPECT_EQ(second.id, reopened.List(1, 1).at(0).id);
	auto copy = root / "copy";
	fs::copy(first.root, copy, fs::copy_options::recursive);
	EXPECT_ANY_THROW(reopened.Remember(Open(copy)));
	EXPECT_EQ(first.root, reopened.List().at(0).root);
	auto renamed = Rename(first, "updated");
	reopened.Remember(renamed);
	EXPECT_EQ("updated", reopened.List(1, 1).at(0).name);
	EXPECT_TRUE(reopened.List(2, 1).empty());
	EXPECT_ANY_THROW(reopened.List(0, 101));
}

TEST_F(workbench_storage, database_with_unknown_version_or_damaged_contents_is_preserved) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	{ Index db(file); db.Remember(project); }
	auto future = Bytes(file);
	ASSERT_GT(future.size(), 64u);
	future[63] = 99; // SQLite database header bytes 60–63 contain the big-endian user_version.
	for (auto const& bytes : {future, std::string("damaged library"), std::string{}}) {
		Put(file, bytes);
		EXPECT_ANY_THROW({ Index index(file); });
		EXPECT_EQ(bytes, Bytes(file));
		EXPECT_EQ(project.id, Open(project.root).id);
	}
}

TEST_F(workbench_storage, a_missing_initialized_database_stays_missing_until_the_original_is_restored) {
	auto file = root / "workbench.sqlite", moved = root / "saved-original";
	auto project = Create(root, "project", Kind::Project, folders);
	{ Index index(file); index.Remember(project); }
	fs::rename(file, moved);
	EXPECT_ANY_THROW({ Index index(file); });
	EXPECT_FALSE(fs::exists(file));
	EXPECT_EQ(project.id, Open(project.root).id);
	fs::rename(moved, file);
	Index restored(file);
	EXPECT_EQ(project.id, restored.List().at(0).id);
#ifndef _WIN32
	fs::rename(file, moved);
	EXPECT_ANY_THROW(restored.List());
	EXPECT_ANY_THROW(restored.Remember(project));
	EXPECT_FALSE(fs::exists(file));
#endif
}

TEST_F(workbench_storage, opening_or_saving_metadata_does_not_follow_a_link_outside_the_project) {
	auto project = Create(root, "project", Kind::Project, folders);
	auto outside = root / "unrelated";
	fs::create_directory(outside);
	auto backups = project.root / ".aeg/backups/config";
	ASSERT_TRUE(fs::remove(backups));
	std::error_code error;
	fs::create_directory_symlink(outside, backups, error);
	if (error) GTEST_SKIP() << "Cannot create a directory symlink in this test account: " << error.message();
	EXPECT_ANY_THROW(Rename(project, "other"));
	EXPECT_TRUE(fs::is_empty(outside));
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	auto alias = root / "directory";
	fs::create_directory(alias);
	fs::create_directory_symlink(project.root / ".aeg", alias / ".aeg");
	EXPECT_ANY_THROW(Open(alias));
}

TEST_F(workbench_storage, legacy_preferences_are_previewed_selected_and_backed_up_without_touching_the_source) {
	auto source = root / "old.json", target = root / "config.json";
	std::string defaults = R"({"App":{"Call Tips":false,"Show Toolbar":true}})";
	std::string legacy = R"({"App":{"Call Tips":true,"Show Toolbar":false},"Path":{"Automation":"do not copy"}})";
	std::string previous = R"({"App":{"Show Toolbar":true},"Unrelated":"keep"})";
	Put(source, legacy);
	Put(target, previous);
	agi::Options active(target, defaults, agi::Options::FLUSH_SKIP);
	auto preview = PreviewPreferences(source, target, active);
	ASSERT_EQ(2u, preview.choices.size());
	EXPECT_EQ("App/Call Tips", preview.choices[0].key);
	EXPECT_TRUE(ImportPreferences(preview, {}, active).empty());
	EXPECT_EQ(previous, Bytes(target));
	EXPECT_FALSE(active.Get("App/Call Tips")->GetBool());
	EXPECT_FALSE(fs::exists(root / "workbench"));
	auto backup = ImportPreferences(preview, {0}, active);
	EXPECT_EQ(previous, Bytes(backup));
	EXPECT_EQ(legacy, Bytes(source));
	EXPECT_TRUE(active.Get("App/Call Tips")->GetBool());
	EXPECT_TRUE(active.Get("App/Show Toolbar")->GetBool());
	auto persisted = Decode(Bytes(target));
	auto const& values = static_cast<json::Object const&>(persisted);
	EXPECT_TRUE(static_cast<json::Boolean const&>(static_cast<json::Object const&>(values.at("App")).at("Call Tips")));
	EXPECT_EQ("keep", static_cast<json::String const&>(values.at("Unrelated")));
	EXPECT_FALSE(values.contains("Path"));
	EXPECT_ANY_THROW(ImportPreferences(preview, {1}, active));
	EXPECT_ANY_THROW(PreviewPreferences(target, target, active));
}

TEST_F(workbench_storage, invalid_old_preferences_and_external_target_changes_leave_both_files_intact) {
	auto source = root / "old.json", target = root / "config.json";
	auto defaults = R"({"App":{"Call Tips":false}})";
	agi::Options active(target, defaults, agi::Options::FLUSH_SKIP);
	Put(source, R"({"App":{"Call Tips":"not a boolean"}})");
	EXPECT_ANY_THROW(PreviewPreferences(source, target, active));
	EXPECT_FALSE(fs::exists(target));
	Put(source, R"({"App":{"Call Tips":true}})");
	auto preview = PreviewPreferences(source, target, active);
	Put(target, "external edit");
	EXPECT_ANY_THROW(ImportPreferences(preview, {0}, active));
	EXPECT_EQ("external edit", Bytes(target));
	EXPECT_FALSE(active.Get("App/Call Tips")->GetBool());
	EXPECT_ANY_THROW(PreviewPreferences(source, target, active));
}

TEST_F(workbench_storage, portable_roots_share_one_database_and_keep_library_data_outside_projects) {
	agi::Path paths;
	for (auto token : {"?user", "?cache", "?state", "?data"}) paths.SetToken(token, root);
	auto portable = Roots::Resolve(paths);
	EXPECT_EQ(root / "workbench/workbench.sqlite", portable.database);
	EXPECT_EQ(root / "workbench/templates", portable.templates);
	auto project = Create(root, "project", Kind::Project, folders);
	{ Index index(portable.database); index.Remember(project); }
	{ Index index(Roots::Resolve(paths).database); EXPECT_EQ(project.id, index.List().at(0).id); }
	unsigned count = 0;
	for (auto const& file : fs::recursive_directory_iterator(root))
		if (file.path().extension() == ".sqlite") ++count;
	EXPECT_EQ(1u, count);
	paths.SetToken("?user", root / "profile");
	paths.SetToken("?state", root / "state");
	paths.SetToken("?cache", root / "cache");
	auto installed = Roots::Resolve(paths);
	EXPECT_NE(portable.database, installed.database);
	EXPECT_NE((root / "cache/workbench/workbench.sqlite"), installed.database);
	EXPECT_EQ(root / "profile/workbench/templates", installed.templates);
#if !defined(_WIN32) && !defined(__APPLE__)
	EXPECT_EQ(root / "state/workbench/workbench.sqlite", installed.database);
#endif
}

// The library version this build writes, and how to take a current library back to an earlier one for the upgrade
// tests of older versions.
std::string const current_version = "9";
std::string const undo_v9 = "DROP TABLE downloads; ";
std::string const undo_v8 = undo_v9 + "DROP TABLE browser_consents; ";
std::string const undo_v7 = undo_v8 + "DROP TABLE credential_cleanup; DROP TABLE sensitive_files; "
	"ALTER TABLE account_profiles DROP COLUMN auth_source; ALTER TABLE account_profiles DROP COLUMN persistence; "
	"ALTER TABLE account_profiles DROP COLUMN browser; ALTER TABLE account_profiles DROP COLUMN state; "
	"ALTER TABLE account_profiles DROP COLUMN checked_at; ALTER TABLE account_profiles DROP COLUMN binding; "
	"ALTER TABLE account_profiles DROP COLUMN scope_domains; ALTER TABLE account_profiles DROP COLUMN cookie_count; "
	"ALTER TABLE account_profiles DROP COLUMN login_cookie; ALTER TABLE account_profiles DROP COLUMN login_expires; ";

TEST_F(workbench_storage, upgrading_a_v1_database_keeps_locations_and_a_readable_preupgrade_copy) {
	auto file = root / "workbench.sqlite";
	{
		SqlFixture old(file);
		old.Exec("PRAGMA application_id=0x41454757; PRAGMA user_version=1;"
		         "CREATE TABLE locations(id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL, name TEXT NOT NULL, root TEXT NOT NULL UNIQUE);"
		         "INSERT INTO locations VALUES('97f8b42c-bef1-469b-b08c-2cbaa80e2550','project','existing','/existing')");
	}
	Put(root / "backups", "keep this unrelated file");
	EXPECT_ANY_THROW({ Index unavailable(file); });
	EXPECT_EQ("1", SqlFixture(file).Query("PRAGMA user_version"));
	EXPECT_EQ("keep this unrelated file", Bytes(root / "backups"));
	ASSERT_TRUE(fs::remove(root / "backups"));
	Index migrated(file);
	SqlFixture current(file);
	EXPECT_EQ("existing", current.Query("SELECT name FROM locations"));
	EXPECT_EQ(current_version, current.Query("PRAGMA user_version"));
	EXPECT_EQ("0", current.Query("SELECT count(*) FROM tasks"));
	EXPECT_EQ("ok", current.Query("PRAGMA quick_check"));
	int backups = 0;
	for (auto const& entry : fs::recursive_directory_iterator(root / "backups")) {
		if (entry.path().extension() != ".sqlite3") continue;
		++backups;
		SqlFixture backup(Path(entry.path()));
		EXPECT_EQ("1", backup.Query("PRAGMA user_version"));
		EXPECT_EQ("existing", backup.Query("SELECT name FROM locations"));
		EXPECT_EQ("0", backup.Query("SELECT count(*) FROM sqlite_master WHERE name='tasks'"));
	}
	EXPECT_EQ(1, backups);
}

bool DecodesCover(std::string const& bytes) {
	wxLogNull quiet;
	wxMemoryInputStream stream(bytes.data(), bytes.size());
	wxImage image;
	return image.LoadFile(stream);
}

TEST_F(workbench_storage, v2_upgrade_preserves_queued_work_and_recent_visits_are_user_actions) {
	auto database = root / "library.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	auto series = Create(root, "中文", Kind::Series, DefaultFolders(Kind::Series));
	Put(project.root / "subtitles/sample.srt", "contents");
	std::string task;
	{
		Index index(database);
		index.Remember(project); index.Remember(series);
		task = index.QueueRegistration(project, {Path("subtitles/sample.srt")});
	}
	SqlFixture(database).Exec(undo_v7 + "DROP TABLE folder_removals; DROP TABLE paused_tasks; DROP TABLE visits; "
	                          "DROP TABLE recent_files; DROP TABLE status_hints; DROP TABLE reviewed_downloads; "
	                          "ALTER TABLE file_entries DROP COLUMN search_key; ALTER TABLE locations DROP COLUMN search_text; PRAGMA user_version=2");
	Index index(database);
	EXPECT_EQ(task, index.Registrations().at(0).id);
	EXPECT_EQ(2u, index.List().size());
	EXPECT_TRUE(index.List(0, 50, LibraryView::Recent).empty());
	index.Visit(series, "series"); index.Visit(project, "dashboard"); index.Remember(series);
	Index reopened(database);
	EXPECT_EQ(project.id, reopened.List(0, 1, LibraryView::Recent).at(0).id);
	EXPECT_EQ("dashboard", reopened.List(0, 1, LibraryView::Recent).at(0).page);
	EXPECT_EQ(series.id, reopened.List(0, 1, LibraryView::Series, "中文").at(0).id);
	EXPECT_TRUE(reopened.List(0, 50, LibraryView::All, "%").empty());
	for (auto const& folder : fs::directory_iterator(root / "backups"))
		EXPECT_EQ("2", SqlFixture(Path(folder.path()) / "workbench.sqlite3").Query("PRAGMA user_version"));
}

TEST_F(workbench_storage, v4_upgrade_preserves_a_detached_project_and_its_paused_work) {
	auto database = root / "library.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Path subtitle = "subtitles/retained.srt";
	Put(project.root / subtitle, "retained");
	std::string task;
	{
		Index index(database);
		index.Remember(project);
		task = index.QueueRegistration(project, {subtitle});
		index.Unmanage(index.RegisteredLocation(project.id));
	}
	SqlFixture(database).Exec(undo_v7 + "DROP TABLE folder_removals; ALTER TABLE file_entries DROP COLUMN search_key; "
	                          "ALTER TABLE locations DROP COLUMN search_text; PRAGMA user_version=4");
	Index index(database);
	EXPECT_TRUE(index.List().empty());
	EXPECT_EQ("paused_project", index.Registrations().at(0).state);
	EXPECT_EQ(task, index.Registrations().at(0).id);
	EXPECT_EQ(project.id, index.Registrations().at(0).project_id);
	EXPECT_TRUE(index.UncertainFolderRemovals().empty());
	index.RegisterExisting(project);
	EXPECT_EQ("queued", index.Registrations().at(0).state);
	EXPECT_EQ(subtitle, index.Outputs(task).at(0).relative);
	for (auto const& folder : fs::directory_iterator(root / "backups"))
		EXPECT_EQ("4", SqlFixture(Path(folder.path()) / "workbench.sqlite3").Query("PRAGMA user_version"));
}

TEST_F(workbench_storage, dashboard_filters_actual_files_and_suggestions_require_a_current_explicit_decision) {
	auto database = root / "library.sqlite";
	auto project = Create(root, "example", Kind::Project, folders);
	Index index(database); index.Visit(project, "dashboard");
	Path sub = "subtitles/一.SRT", video = "video/source.MP4";
	Put(project.root / sub, "sub"); Put(project.root / video, "video");
	index.RebuildFiles(project);
	EXPECT_EQ(sub, index.Files(project.id, 0, 1, FileView::Subtitles).at(0).relative);
	EXPECT_EQ(video, index.Files(project.id, 0, 1, FileView::Video).at(0).relative);
	EXPECT_TRUE(index.Files(project.id, 0, 1, FileView::Recent).empty());
	index.RecordFile(project, sub, FileEvent::Opened);
	EXPECT_FALSE(index.SuggestedStatus(project));
	EXPECT_ANY_THROW(ResolveProjectFile(project, "../other.srt"));
	index.RecordFile(project, sub, FileEvent::Saved);
	auto saved = index.SuggestedStatus(project).value();
	EXPECT_EQ("doing", saved.status); EXPECT_EQ("todo", Open(project.root).metadata.status);
	index.RecordFile(project, sub, FileEvent::Exported);
	EXPECT_ANY_THROW(index.ResolveSuggestion(project, saved, true));
	auto exported = index.SuggestedStatus(project).value();
	EXPECT_EQ("review", exported.status);
	auto dismissed = index.ResolveSuggestion(project, exported, false);
	EXPECT_EQ(project.bytes, dismissed.bytes);
	EXPECT_FALSE(Index(database).SuggestedStatus(dismissed));
	index.RecordFile(project, sub, FileEvent::Saved);
	auto changed = index.ResolveSuggestion(project, *index.SuggestedStatus(project), true);
	EXPECT_EQ("doing", Open(project.root).metadata.status);
	EXPECT_FALSE(index.SuggestedStatus(changed));
	EXPECT_EQ(sub, Index(database).Files(project.id, 0, 1, FileView::Recent).at(0).relative);
	fs::rename(project.root, root / "offline");
	EXPECT_ANY_THROW(ResolveProjectFile(changed, sub));
}

TEST_F(workbench_storage, only_a_verified_download_offers_a_dismissible_status_change) {
	auto database = root / "library.sqlite";
	auto project = Create(root, "example", Kind::Project, folders);
	Index index(database); index.Visit(project, "dashboard");
	SqlFixture sql(database);
	auto insert = "INSERT INTO tasks(task_id,project_id,name,source_kind,auth_mode,state,created_at,updated_at) VALUES('web','"
	    + project.id + "','clip','web','anonymous','succeeded',1," + std::to_string(project.updated_at) + ")";
	sql.Exec(insert.c_str());
	EXPECT_FALSE(index.SuggestedStatus(project));
	sql.Exec("INSERT INTO outputs VALUES('output','web','asset','video/sample.mp4',1,'hash','id','registered')");
	auto hint = index.SuggestedStatus(project).value();
	EXPECT_TRUE(hint.download);
	EXPECT_EQ("todo", Open(project.root).metadata.status);
	EXPECT_EQ(project.bytes, index.ResolveSuggestion(project, hint, false).bytes);
	EXPECT_FALSE(Index(database).SuggestedStatus(project));
	EXPECT_EQ(1u, index.Tasks(TaskView::Downloads, 0, 50, project.id).size());
	EXPECT_TRUE(index.Tasks(TaskView::Downloads, 0, 50, "another").empty());
}

TEST_F(workbench_storage, metadata_preserves_other_fields_and_stale_edits_cannot_replace_the_latest_revision) {
	auto project = Create(root, "metadata", Kind::Project, folders);
	auto json = Decode(project.bytes);
	auto& object = static_cast<json::Object&>(json);
	object.erase("owner"); object.erase("tags");
	object["extension"] = "keep this field";
	WriteJson(project.root / ".aeg/project.json", json);
	project = Open(project.root);
	EXPECT_TRUE(project.metadata.owner.empty());
	EXPECT_TRUE(project.metadata.tags.empty());
	Metadata values;
	values.description = "第一行\n第二行"; values.source = "example-id";
	values.source_language = "日本語"; values.target_language = "简体中文";
	values.owner = "字幕组"; values.tags = {"资料,待核", "访谈"}; values.status = "review";
	auto updated = UpdateMetadata(project, values);
	EXPECT_EQ(values, Open(updated.root).metadata);
	EXPECT_EQ(updated.bytes, UpdateMetadata(updated, values).bytes);
	EXPECT_EQ(project.bytes, Bytes(updated.root / ".aeg/backups/config/project-r1.json"));
	EXPECT_ANY_THROW(UpdateMetadata(project, Metadata{}));
	auto invalid = values; invalid.status = "unrecognized";
	EXPECT_ANY_THROW(UpdateMetadata(updated, invalid));
	EXPECT_EQ(updated.bytes, Open(updated.root).bytes);
	Put(updated.root / "video/clip", "clip");
	Index index(root / "workbench.sqlite"); index.Remember(updated);
	index.RunRegistration(index.QueueRegistration(updated, {"video/clip"}));
	auto registered = Open(updated.root);
	EXPECT_EQ(values, registered.metadata);
	auto after = Decode(registered.bytes);
	auto const& fields = static_cast<json::Object const&>(after);
	EXPECT_EQ("keep this field", static_cast<json::String const&>(fields.at("extension")));
	auto const& history = static_cast<json::Array const&>(fields.at("history"));
	ASSERT_EQ(2u, history.size());
	auto const& edit = static_cast<json::Object const&>(history.front());
	EXPECT_EQ("todo", static_cast<json::String const&>(edit.at("previous_status")));
	EXPECT_EQ("review", static_cast<json::String const&>(edit.at("status")));
}

TEST_F(workbench_storage, project_and_series_covers_travel_with_the_manifest_and_its_backups) {
	auto source = root / "source.png", replacement = root / "replacement.png";
	wxImage red(3, 2); red.SetRGB(wxRect(0, 0, 3, 2), 255, 0, 0);
	wxImage blue(2, 3); blue.SetRGB(wxRect(0, 0, 2, 3), 0, 0, 255);
	ASSERT_TRUE(red.SaveFile(to_wx(source), wxBITMAP_TYPE_PNG));
	ASSERT_TRUE(blue.SaveFile(to_wx(replacement), wxBITMAP_TYPE_PNG));
	auto red_bytes = Bytes(source), blue_bytes = Bytes(replacement);
	for (auto kind : {Kind::Project, Kind::Series}) {
		std::string name = kind == Kind::Project ? "project" : "series";
		auto blank = Create(root, name, kind, DefaultFolders(kind));
		auto first = SetCover(blank, source, DecodesCover);
		EXPECT_EQ(2, first.revision);
		EXPECT_EQ(red_bytes, Bytes(CoverFile(first)));
		EXPECT_EQ(first.bytes, SetCover(first, source, DecodesCover).bytes);
		EXPECT_ANY_THROW(SetCover(blank, replacement, DecodesCover));
		Put(root / "bad.png", red_bytes.substr(0, 14));
		EXPECT_ANY_THROW(SetCover(first, root / "bad.png", DecodesCover));
		EXPECT_EQ(first.bytes, Open(first.root).bytes);
		auto second = SetCover(first, replacement, DecodesCover);
		EXPECT_EQ(first.bytes, Bytes(first.root / ".aeg/backups/config" / (name + "-r2.json")));
		ASSERT_TRUE(second.cover.parent_path() == Path(".aeg/covers"));
		ASSERT_NE(second.cover, first.cover);
		auto moved = root / (name + "-moved");
		fs::rename(second.root, moved);
		auto reopened = Open(moved);
		EXPECT_EQ(second.id, reopened.id);
		EXPECT_EQ(second.bytes, reopened.bytes);
		EXPECT_EQ(blue_bytes, Bytes(CoverFile(reopened)));
		EXPECT_EQ(red_bytes, Bytes(moved / first.cover));
		std::error_code ec;
		fs::rename(moved / ".aeg/covers", moved / "saved-covers");
		fs::create_directory_symlink(moved / "saved-covers", moved / ".aeg/covers", ec);
		EXPECT_TRUE(CoverFile(reopened).empty());
		if (!ec) { EXPECT_ANY_THROW(SetCover(reopened, source, DecodesCover)); }
		EXPECT_EQ(reopened.bytes, Open(moved).bytes);
	}
	EXPECT_EQ(red_bytes, Bytes(source));
	EXPECT_EQ(blue_bytes, Bytes(replacement));
}

TEST_F(workbench_storage, only_the_requested_project_index_is_replaced_while_business_records_survive) {
	auto file = root / "workbench.sqlite";
	auto first = Create(root, "first", Kind::Project, folders), other = Create(root, "other", Kind::Project, folders);
	Put(first.root / "subtitles/字幕_100%.srt", "subtitle");
	Put(first.root / "old", "old"); Put(other.root / "keep", "other project");
	Create(first.root, "nested", Kind::Project, folders);
	Put(first.root / "nested/video/unrelated", "child project");
	Index index(file); index.Remember(first); index.Remember(other);
	index.RebuildFiles(first); index.RebuildFiles(other);
	ASSERT_EQ(2, index.Scan(first.id).files);
	EXPECT_EQ(1, index.Scan(other.id).files);
	auto task = index.QueueRegistration(first, {"subtitles/字幕_100%.srt"});
	auto output = index.Outputs(task).at(0);
	SqlFixture actual(file);
	actual.Exec("INSERT INTO account_profiles(account_id,site,name,secret_ref,credential_revision) VALUES('fixture-account','test.invalid','fixture','opaque-reference',2);"
	            "INSERT INTO tasks(task_id,name,source_kind,auth_mode,account_id,state,created_at,updated_at)"
	            " VALUES('fixture-web','fixture','web','account','fixture-account','paused',1,1);"
	            "INSERT INTO attempts VALUES('fixture-attempt','fixture-web','fixture-account',2,'interrupted',1,2)");
	ASSERT_TRUE(fs::remove(first.root / "old"));
	Put(first.root / "video/new", "new");
	index.RebuildFiles(first);
	auto reopened = Index(file);
	EXPECT_EQ(2, reopened.Scan(first.id).generation);
	EXPECT_EQ(1, reopened.Scan(other.id).generation);
	ASSERT_EQ(2u, reopened.Files(first.id).size());
	EXPECT_EQ(Path("subtitles/字幕_100%.srt"), reopened.Files(first.id, 0, 1).at(0).relative);
	EXPECT_EQ(Path("video/new"), reopened.Files(first.id, 1, 1).at(0).relative);
	EXPECT_EQ(Path("keep"), reopened.Files(other.id).at(0).relative);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_EQ(output.id, reopened.Outputs(task).at(0).id);
	EXPECT_EQ(2u, reopened.List().size());
	EXPECT_EQ("paused", actual.Query("SELECT state FROM tasks WHERE task_id='fixture-web'"));
	EXPECT_EQ("opaque-reference", actual.Query("SELECT secret_ref FROM account_profiles"));
	EXPECT_EQ("2", actual.Query("SELECT credential_revision FROM attempts"));
	EXPECT_EQ("0", actual.Query("SELECT count(*) FROM pragma_foreign_key_check"));
}

TEST_F(workbench_storage, a_failed_or_cancelled_rescan_preserves_the_last_complete_list) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Put(project.root / "before", "original");
	Index index(file); index.Remember(project); index.RebuildFiles(project);
	Put(project.root / "added", "new");
	SqlFixture sql(file);
	sql.Exec("CREATE TRIGGER refuse_scan BEFORE INSERT ON file_entries BEGIN SELECT RAISE(ABORT,'test disk failure'); END");
	EXPECT_ANY_THROW(index.RebuildFiles(project));
	EXPECT_EQ(1, index.Scan(project.id).generation);
	EXPECT_EQ(Path("before"), index.Files(project.id).at(0).relative);
	EXPECT_EQ(1u, index.Files(project.id).size());
	sql.Exec("DROP TRIGGER refuse_scan");
	std::stop_source halt; halt.request_stop();
	EXPECT_ANY_THROW(index.RebuildFiles(project, halt.get_token()));
	EXPECT_EQ(1, index.Scan(project.id).generation);
	index.RebuildFiles(project);
	EXPECT_EQ(2u, index.Files(project.id).size());
}

struct FileHooks {
	detail::FileOperationHooks& hooks = detail::file_operation_hooks;
	~FileHooks() { hooks = {}; }
};

std::string HistoryOperation(Manifest const& project, size_t from_end = 0) {
	auto json = Decode(project.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	return static_cast<json::String const&>(static_cast<json::Object const&>(history.at(history.size() - 1 - from_end)).at("operation"));
}

std::vector<std::string> IndexedFiles(Index const& index, Manifest const& project) {
	std::vector<std::string> names;
	for (auto const& entry : index.Files(project.id, 0, 100)) names.push_back(entry.relative.generic_string() + ":" + std::to_string(entry.bytes));
	return names;
}

template<class Check> bool Eventually(Check ready) {
	auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
	while (!ready() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	return ready();
}

TEST_F(workbench_storage, change_notices_read_only_the_named_places_again_and_never_touch_the_files) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "watched", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	fs::create_directories(project.root / "video/old");
	Put(project.root / "video/old/clip.mkv", "clip");
	Index index(file); index.Remember(project);
	// Before the first complete scan there is nothing to update.
	EXPECT_FALSE(index.ApplyChanges(project, {"subtitles/a.srt"}));
	EXPECT_EQ(0, index.Scan(project.id).generation);
	index.RebuildFiles(project);
	Put(project.root / "subtitles/a.srt", "longer");
	Put(project.root / "subtitles/b.srt", "b");
	fs::rename(project.root / "video/old", project.root / "video/new");
	Put(project.root / "unnoticed", "x");
	fs::create_directories(project.root / "video/new/.aegisub-move-1.tmp");
	Put(project.root / "video/new/.aegisub-move-1.tmp/inner", "work");
	Put(project.root / ".aeg/extra", "data");
	Create(project.root, "child", Kind::Project, folders);
	Put(project.root / "child/video/inner.mkv", "child");
	std::error_code no_link; // Windows lets only some accounts make links; the notice for a link is then for a missing name
	fs::create_symlink(project.root / "subtitles", project.root / "linked", no_link);
	EXPECT_TRUE(index.ApplyChanges(project, {"subtitles/a.srt", "subtitles/b.srt", "video/old", "video/new", ".aeg/extra", "child",
	                                         "child/video/inner.mkv", "linked", "linked/a.srt", "missing/never", "../outside"}));
	EXPECT_EQ((std::vector<std::string>{"subtitles/a.srt:6", "subtitles/b.srt:1", "video/new/clip.mkv:4"}), IndexedFiles(index, project));
	EXPECT_EQ(3, index.Scan(project.id).files);
	EXPECT_EQ(1, index.Scan(project.id).generation);
	// A notice for something that went away takes its rows and nothing else.
	fs::remove_all(project.root / "video/new");
	ASSERT_TRUE(fs::remove(project.root / "subtitles/b.srt"));
	EXPECT_TRUE(index.ApplyChanges(project, {"video/new", "subtitles/b.srt", "subtitles"}));
	EXPECT_EQ((std::vector<std::string>{"subtitles/a.srt:6"}), IndexedFiles(index, project));
	EXPECT_EQ(1, index.Scan(project.id).files);
	EXPECT_EQ("x", Bytes(project.root / "unnoticed"));
	EXPECT_EQ("child", Bytes(project.root / "child/video/inner.mkv"));
	index.RebuildFiles(project);
	EXPECT_EQ((std::vector<std::string>{"subtitles/a.srt:6", "unnoticed:1"}), IndexedFiles(index, project));
}

TEST_F(workbench_storage, the_indexer_scans_first_then_reads_noticed_places_and_rescans_when_notices_overflow) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "indexed", Kind::Project, folders);
	Put(project.root / "first", "1");
	Index index(file); index.Remember(project);
	FileHooks hooks;
	std::atomic<FileIndexer*> live{nullptr};
	std::atomic<int> walks{0};
	hooks.hooks.step = [&](std::string_view step) {
		if (step != "index:walked") return;
		auto walk = ++walks;
		if (walk == 2) {
			// Noticed while the scan is published: read again after it.
			Put(project.root / "during", "d");
			live.load()->Changed("during");
		}
		if (walk == 3)
			// More notices than the limit wait at once: they become one more full scan.
			for (auto name : {"a", "b", "c", "d"}) { Put(project.root / name, "x"); live.load()->Changed(name); }
	};
	std::atomic<int> calls{0};
	FileIndexer indexer(file, project, [&] { ++calls; }, 3);
	live = &indexer;
	ASSERT_TRUE(Eventually([&] { return indexer.Idle(); }));
	EXPECT_TRUE(indexer.Current().complete);
	EXPECT_EQ(1, index.Scan(project.id).generation);
	EXPECT_GE(calls.load(), 2);

	Put(project.root / "second", "22");
	indexer.Changed("second");
	ASSERT_TRUE(Eventually([&] { return indexer.Idle() && index.Scan(project.id).files == 2; }));
	EXPECT_EQ(1, index.Scan(project.id).generation);

	indexer.Rescan();
	ASSERT_TRUE(Eventually([&] { return indexer.Idle() && index.Scan(project.id).files == 3; }));
	EXPECT_EQ(2, index.Scan(project.id).generation);

	indexer.Rescan();
	ASSERT_TRUE(Eventually([&] { return indexer.Idle() && index.Scan(project.id).generation == 4; }));
	EXPECT_EQ(7, index.Scan(project.id).files);
	EXPECT_EQ(4, walks.load());

	// The folder is gone: the last complete scan stays and the failure is shown.
	auto away = root / "indexed-away";
	fs::rename(project.root, away);
	indexer.Changed("first");
	ASSERT_TRUE(Eventually([&] { return indexer.Idle() && !indexer.Current().error.empty(); }));
	EXPECT_FALSE(indexer.Current().complete);
	EXPECT_EQ(7u, index.Files(project.id, 0, 100).size());
	// Once it is back, the next notice brings a full scan.
	fs::rename(away, project.root);
	ASSERT_TRUE(fs::remove(project.root / "a"));
	indexer.Changed("second");
	ASSERT_TRUE(Eventually([&] { return indexer.Idle() && index.Scan(project.id).generation == 5; }));
	EXPECT_TRUE(indexer.Current().error.empty());
	EXPECT_TRUE(indexer.Current().complete);
	EXPECT_EQ(6, index.Scan(project.id).files);
}

std::vector<std::string> Found(Index const& index, std::string const& text, std::optional<SearchKind> only = {}, int offset = 0, int count = 50) {
	std::vector<std::string> rows;
	for (auto const& row : index.Search(text, only, offset, count)) {
		char const* kinds[] = {"project", "series", "task", "file"};
		rows.push_back(std::string(kinds[static_cast<int>(row.kind)]) + ":" + (row.kind == SearchKind::File ? row.relative.generic_string() : row.name)
		               + (row.offline ? " (offline)" : ""));
	}
	return rows;
}

TEST_F(workbench_storage, search_finds_projects_series_tasks_and_file_names_in_one_unicode_form) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "字幕 Project", Kind::Project, folders);
	auto series = Create(root, "中文系列", Kind::Series, DefaultFolders(Kind::Series));
	auto other = Create(root, "Other", Kind::Project, folders);
	auto unscanned = Create(root, "Later", Kind::Project, folders);
	Metadata details;
	details.owner = "Zoë Example";
	details.source = "BD-0042";
	details.tags = {"翻译", "100%_done"};
	project = UpdateMetadata(project, details);
	for (auto name : {"subtitles/第1話.ass", "video/Straße.MKV", "subtitles/100%_x.txt", "subtitles/100ax.txt",
	                  "subtitles/cafe\xcc\x81.srt", "subtitles/ＡＢＣ.txt", "subtitles/project notes.txt"})
		Put(project.root / name, "x");
	Put(other.root / "subtitles/第2話.ass", "y");
	Put(unscanned.root / "subtitles/第3話.ass", "z");
	Index index(file);
	for (auto const& m : {project, series, other, unscanned}) index.Remember(m);
	index.RebuildFiles(project); index.RebuildFiles(other);
	auto task = index.QueueRegistration(project, {"subtitles/第1話.ass"});
	SqlFixture sql(file);
	sql.Exec("INSERT INTO account_profiles(account_id,site,name,secret_ref,credential_revision) VALUES('fixture-account','Example-Site','fixture','opaque',1);"
	         "INSERT INTO tasks(task_id,name,source_kind,auth_mode,account_id,state,created_at,updated_at,reason)"
	         " VALUES('fixture-web','Download 第1話','web','account','fixture-account','failed',1,1,'network_timeout')");

	// The same form for names and queries: case, ß and ss, full width letters, composed and decomposed accents.
	EXPECT_EQ((std::vector<std::string>{"file:video/Straße.MKV"}), Found(index, "STRASSE.mkv"));
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/ＡＢＣ.txt"}), Found(index, "abc"));
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/cafe\xcc\x81.srt"}), Found(index, "CAF\xc3\x89"));
	// % and _ are ordinary characters.
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project", "file:subtitles/100%_x.txt"}), Found(index, "100%_"));
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project", "file:subtitles/100%_x.txt"}), Found(index, "%"));
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project", "file:subtitles/100%_x.txt"}), Found(index, "_"));
	// Details of a project, a series name, a task by its site and its error, a file inside a folder.
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project"}), Found(index, "ZOË"));
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project"}), Found(index, "bd-0042"));
	EXPECT_EQ((std::vector<std::string>{"series:中文系列"}), Found(index, "中文"));
	EXPECT_EQ((std::vector<std::string>{"task:Download 第1話"}), Found(index, "example-site"));
	EXPECT_EQ((std::vector<std::string>{"task:Download 第1話"}), Found(index, "NETWORK TIMEOUT"));
	// Projects first, then tasks, then files; a name that starts with the text before one that holds it.
	EXPECT_EQ((std::vector<std::string>{"task:Download 第1話", "task:第1話.ass", "file:subtitles/第1話.ass", "file:subtitles/第2話.ass"}), Found(index, "話"));
	auto registration = index.Search(task.substr(0, 8), SearchKind::Task);
	ASSERT_EQ(1u, registration.size());
	EXPECT_EQ(task, registration[0].id);
	EXPECT_EQ(project.id, registration[0].project_id);
	EXPECT_EQ((std::vector<std::string>{"project:字幕 Project", "file:subtitles/project notes.txt"}), Found(index, "project"));
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/project notes.txt"}), Found(index, "project", SearchKind::File));
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/第1話.ass"}), Found(index, "話", SearchKind::File, 0, 1));
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/第2話.ass"}), Found(index, "話", SearchKind::File, 1, 1));
	EXPECT_TRUE(Found(index, "  ").empty());
	std::stop_source halt; halt.request_stop();
	EXPECT_THROW(index.Search("話", {}, 0, 50, halt.get_token()), agi::UserCancelException);

	// What the file search could not cover is counted, and a file of an offline project is marked.
	auto scope = index.Scope();
	EXPECT_EQ(3, scope.projects);
	EXPECT_EQ(1, scope.unscanned);
	EXPECT_EQ(0, scope.offline);
	fs::rename(other.root, root / "elsewhere");
	EXPECT_EQ(1, index.Scope().offline);
	EXPECT_EQ((std::vector<std::string>{"file:subtitles/第2話.ass (offline)"}), Found(index, "第2"));

	// A version 5 library gets its search keys from the names and paths it already has.
	sql.Exec(undo_v7 + "ALTER TABLE file_entries DROP COLUMN search_key; ALTER TABLE locations DROP COLUMN search_text; PRAGMA user_version=5");
	Index upgraded(file);
	EXPECT_EQ(current_version, sql.Query("PRAGMA user_version"));
	EXPECT_EQ((std::vector<std::string>{"file:video/Straße.MKV"}), Found(upgraded, "strasse"));
	EXPECT_EQ((std::vector<std::string>{"series:中文系列"}), Found(upgraded, "中文"));
}

TEST_F(workbench_storage, a_moved_folder_takes_over_its_registration_and_a_copy_waits_for_a_choice) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "moving", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Index index(file);
	index.Remember(project);
	index.RebuildFiles(project);
	auto task = index.QueueRegistration(project, {"subtitles/a.srt"});
	EXPECT_EQ(Placement::Registered, index.CheckPlacement(project).state);

	// Moved outside: the old folder no longer holds it.
	auto moved_root = root / "moved";
	fs::rename(project.root, moved_root);
	auto moved = Open(moved_root);
	auto check = index.CheckPlacement(moved);
	ASSERT_EQ(Placement::Moved, check.state);
	EXPECT_EQ(project.root, check.registered.root);
	auto stale = check.registered; stale.generation -= 1;
	EXPECT_ANY_THROW(index.Relocate(moved, stale));
	SqlFixture sql(file);
	sql.Exec("UPDATE tasks SET state='registering'");
	EXPECT_ANY_THROW(index.Relocate(moved, check.registered));
	sql.Exec("UPDATE tasks SET state='queued'");
	index.Relocate(moved, check.registered);
	EXPECT_EQ(moved_root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ(Placement::Registered, index.CheckPlacement(moved).state);
	// The file list is read again from the new folder; the task stays with the project.
	EXPECT_EQ(0, index.Scan(project.id).generation);
	EXPECT_EQ(project.id, index.Registrations().at(0).project_id);
	EXPECT_EQ(task, index.Registrations().at(0).id);
	EXPECT_EQ(Path("subtitles/a.srt"), index.Outputs(task).at(0).relative);

	// A copy: both folders hold the ID.
	auto copy_root = root / "copy";
	fs::copy(moved_root, copy_root, fs::copy_options::recursive);
	auto copy = Open(copy_root);
	ASSERT_EQ(Placement::Duplicate, index.CheckPlacement(copy).state);
	EXPECT_EQ(moved_root, index.CheckPlacement(copy).registered.root);
	auto separate = NewIdentity(copy);
	EXPECT_NE(project.id, separate.id);
	EXPECT_EQ("new_identity", HistoryOperation(separate));
	EXPECT_EQ(Placement::New, index.CheckPlacement(separate).state);
	EXPECT_EQ(Placement::Registered, index.CheckPlacement(Open(moved_root)).state);
	index.Remember(separate);
	EXPECT_EQ(2u, index.List().size());
	EXPECT_ANY_THROW(NewIdentity(copy));

	// The user can also pick the copy: the registration and its task move there, the other folder stays on disk.
	auto second_root = root / "second";
	fs::copy(moved_root, second_root, fs::copy_options::recursive);
	auto second = Open(second_root);
	check = index.CheckPlacement(second);
	ASSERT_EQ(Placement::Duplicate, check.state);
	index.Relocate(second, check.registered);
	EXPECT_EQ(second_root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ(Placement::Duplicate, index.CheckPlacement(Open(moved_root)).state);
	EXPECT_EQ("a", Bytes(moved_root / "subtitles/a.srt"));

	index.Unmanage(index.RegisteredLocation(project.id));
	EXPECT_EQ(Placement::Detached, index.CheckPlacement(second).state);
}

TEST_F(workbench_storage, a_series_brings_its_episodes_on_a_new_machine_and_after_it_moved) {
	fs::create_directories(root / "library");
	auto series = Create(root / "library", "季", Kind::Series, DefaultFolders(Kind::Series));
	auto one = CreateEpisodeProject(series, "一", folders);
	auto two = CreateEpisodeProject(series, "二", folders);
	auto three = CreateEpisodeProject(series, "三", folders);
	{
		Index first(root / "first.sqlite");
		series = first.AddEpisode(series, one, "01");
		series = first.AddEpisode(series, two, "02");
		series = first.AddEpisode(series, three, "03");
	}
	// Another machine without the first library: the series and its episodes keep their IDs.
	Index index(root / "second.sqlite");
	EXPECT_EQ(Placement::New, index.CheckPlacement(series).state);
	EXPECT_ANY_THROW(index.PlaceEpisodes(series));
	index.Remember(series);
	auto placed = index.PlaceEpisodes(series);
	EXPECT_EQ(3, placed.registered);
	EXPECT_EQ(0, placed.missing);
	EXPECT_EQ(one.root, index.RegisteredLocation(one.id).root);
	EXPECT_EQ(4u, index.List().size());
	EXPECT_EQ(0, index.PlaceEpisodes(series).registered);

	// The whole series moves; one episode is gone and one was copied out and registered elsewhere.
	auto moved_root = root / "elsewhere";
	fs::rename(series.root, moved_root);
	auto moved = Open(moved_root);
	auto check = index.CheckPlacement(moved);
	ASSERT_EQ(Placement::Moved, check.state);
	index.Relocate(moved, check.registered);
	auto moved_three = moved_root / three.root.lexically_relative(series.root);
	fs::remove_all(moved_root / one.root.lexically_relative(series.root));
	auto outside = root / "outside-two";
	fs::copy(moved_root / two.root.lexically_relative(series.root), outside, fs::copy_options::recursive);
	{
		auto copy = Open(outside);
		auto at = index.CheckPlacement(copy);
		ASSERT_EQ(Placement::Moved, at.state);
		index.Relocate(copy, at.registered);
	}
	placed = index.PlaceEpisodes(moved);
	EXPECT_EQ(0, placed.registered);
	EXPECT_EQ(1, placed.relocated);
	EXPECT_EQ(1, placed.missing);
	EXPECT_EQ(1, placed.duplicates);
	ASSERT_EQ(2u, placed.notes.size());
	EXPECT_EQ(Path(moved_three), index.RegisteredLocation(three.id).root);
	// The missing episode stays registered at its old place, offline, and nothing is created for it.
	EXPECT_EQ(one.root, index.RegisteredLocation(one.id).root);
	EXPECT_FALSE(fs::exists(one.root));
	EXPECT_EQ(outside, index.RegisteredLocation(two.id).root);
}

TEST_F(workbench_storage, a_moved_project_folder_keeps_its_registration_and_finds_media_named_from_the_old_place) {
	auto file = root / "workbench.sqlite";
	fs::create_directories(root / "work");
	fs::create_directories(root / "media");
	fs::create_directories(root / "dest");
	auto project = Create(root / "work", "moving", Kind::Project, folders);
	Put(root / "media/ep.mkv", "outside");
	Put(project.root / "video/in.mkv", "inside");
	Put(project.root / "subtitles/ep.ass", "[Script Info]\r\nTitle: x\r\n\r\n[Aegisub Project Garbage]\r\n"
	    "Audio File: ../video/in.mkv\r\nVideo File: ../../../media/ep.mkv\r\nKeyframes File: ?dummy:x\r\n\r\n[Events]\r\n");
	Index index(file);
	index.Remember(project);
	index.RebuildFiles(project);
	auto task = index.QueueRegistration(project, {"video/in.mkv"});

	EXPECT_ANY_THROW(PreviewFolderMove(project, project.root / "subtitles"));
	EXPECT_ANY_THROW(PreviewFolderMove(project, root / "work"));
	fs::create_directories(root / "taken/moving");
	EXPECT_ANY_THROW(PreviewFolderMove(project, root / "taken"));
	auto preview = PreviewFolderMove(project, root / "dest");
	EXPECT_EQ(root / "dest/moving", preview.target);
	EXPECT_FALSE(preview.across_volumes);
	EXPECT_EQ((std::vector<std::string>{"subtitles/ep.ass → ../../../media/ep.mkv"}), preview.external);

	SqlFixture sql(file);
	sql.Exec("UPDATE tasks SET state='registering'");
	EXPECT_ANY_THROW(index.MoveFolder(preview));
	EXPECT_TRUE(fs::exists(project.root));
	sql.Exec("UPDATE tasks SET state='queued'");
	auto outcome = index.MoveFolder(preview);
	EXPECT_FALSE(fs::exists(project.root));
	EXPECT_EQ(root / "dest/moving", outcome.moved.root);
	EXPECT_EQ("move_folder", HistoryOperation(outcome.moved));
	EXPECT_EQ(outcome.moved.root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ(Placement::Registered, index.CheckPlacement(outcome.moved).state);
	EXPECT_EQ(1, index.Scan(project.id).generation);
	EXPECT_EQ(task, index.Registrations().at(0).id);

	// The subtitle keeps its text; media named from the old place is found there, media inside moved along.
	auto subtitle = outcome.moved.root / "subtitles/ep.ass";
	EXPECT_TRUE(Bytes(subtitle).find("Video File: ../../../media/ep.mkv") != std::string::npos);
	EXPECT_EQ(root / "media/ep.mkv", MovedMedia(subtitle, "../../../media/ep.mkv"));
	EXPECT_EQ(Path(), MovedMedia(subtitle, "../../../media/missing.mkv"));
	EXPECT_EQ(Path(), MovedMedia(root / "media/ep.mkv", "x.mkv"));
	EXPECT_EQ(outcome.moved.root / "video/in.mkv", MovedMedia(subtitle, (project.root / "video/in.mkv").string()));
}

TEST_F(workbench_storage, a_move_to_another_drive_checks_the_copy_and_keeps_what_changed_at_the_old_place) {
	auto file = root / "workbench.sqlite";
	fs::create_directories(root / "far");
	auto project = Create(root, "drive", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "subtitles/b.srt", "b");
	Index index(file);
	index.Remember(project);
	FileHooks hooks;
	hooks.hooks.same_volume = [](Path const&, Path const&) { return false; };
	auto preview = PreviewFolderMove(project, root / "far");
	ASSERT_TRUE(preview.across_volumes);

	// A failure before the registration follows removes the copy and leaves the old folder as it was.
	hooks.hooks.step = [](std::string_view step) { if (step == "folder:recorded") throw std::runtime_error("test failure"); };
	EXPECT_ANY_THROW(index.MoveFolder(preview));
	EXPECT_FALSE(fs::exists(root / "far/drive"));
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	EXPECT_EQ(project.root, index.RegisteredLocation(project.id).root);
	for (auto const& entry : fs::directory_iterator(root / "far")) ADD_FAILURE() << entry.path();

	// Files changed after the copy stay behind; everything else leaves the old place.
	hooks.hooks.step = [&](std::string_view step) {
		if (step != "folder:registered") return;
		Put(project.root / "subtitles/b.srt", "changed");
		Put(project.root / "subtitles/new.srt", "new");
	};
	auto outcome = index.MoveFolder(preview);
	EXPECT_EQ(root / "far/drive", outcome.moved.root);
	EXPECT_EQ(outcome.moved.root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ("a", Bytes(outcome.moved.root / "subtitles/a.srt"));
	EXPECT_EQ("b", Bytes(outcome.moved.root / "subtitles/b.srt"));
	std::set<Path> left(outcome.left.begin(), outcome.left.end());
	EXPECT_EQ((std::set<Path>{project.root / "subtitles/b.srt", project.root / "subtitles/new.srt"}), left);
	EXPECT_FALSE(fs::exists(project.root / "subtitles/a.srt"));
	EXPECT_FALSE(fs::exists(project.root / ".aeg"));
	EXPECT_EQ("changed", Bytes(project.root / "subtitles/b.srt"));
}

TEST_F(workbench_storage, a_series_moves_with_its_episodes_and_an_episode_alone_does_not) {
	auto file = root / "workbench.sqlite";
	fs::create_directories(root / "dest");
	auto series = Create(root, "季", Kind::Series, DefaultFolders(Kind::Series));
	auto one = CreateEpisodeProject(series, "一", folders);
	auto two = CreateEpisodeProject(series, "二", folders);
	Index index(file);
	series = index.AddEpisode(series, one, "01");
	series = index.AddEpisode(series, two, "02");
	EXPECT_ANY_THROW(PreviewFolderMove(Open(one.root), root / "dest"));
	auto preview = PreviewFolderMove(series, root / "dest");
	EXPECT_EQ(2u, preview.episodes.size());
	auto outcome = index.MoveFolder(preview);
	auto moved_one = outcome.moved.root / Path(one.root.lexically_relative(series.root));
	EXPECT_EQ(Path(moved_one), index.RegisteredLocation(one.id).root);
	EXPECT_EQ(Path(outcome.moved.root / two.root.lexically_relative(series.root)), index.RegisteredLocation(two.id).root);
	EXPECT_EQ(2u, InspectSeries(outcome.moved).states.size());
	EXPECT_EQ(Placement::Registered, index.CheckPlacement(Open(moved_one)).state);
}

namespace {
ProcessOptions Shell(std::string script, Path folder) {
	ProcessOptions options;
	options.argv = {"/bin/sh", "-c", std::move(script)};
	options.folder = std::move(folder);
	return options;
}
#ifndef _WIN32
bool Running(std::string const& pid) { return !pid.empty() && kill(std::stoi(pid), 0) == 0; }
#endif
}

TEST_F(workbench_storage, a_tool_runs_with_its_own_environment_input_and_separate_bounded_outputs) {
#ifdef _WIN32
	GTEST_SKIP() << "requires /bin/sh";
#else
	auto relative = Shell("true", root);
	relative.argv[0] = "sh";
	EXPECT_ANY_THROW(RunProcess(relative));
	auto missing = Shell("", root);
	missing.argv = {(root / "missing").string()};
	EXPECT_ANY_THROW(RunProcess(missing));

	setenv("AEGISUB_TEST_SECRET", "leaked", 1);
	auto options = Shell("printf 'one\\r\\ntwo\\rthree\\n'; echo err >&2; cat; echo \"[$AEGISUB_TEST_SECRET][$GIVEN]\"; pwd; "
#ifdef __linux__
	                     "ls /proc/$$/fd; "
#endif
	                     "exit 3", root);
	options.environment = {{"GIVEN", "yes"}};
	options.input = "from stdin\nlast";
	std::vector<std::string> seen;
	options.on_line = [&](bool error, std::string_view line) { seen.push_back((error ? "E:" : "O:") + std::string(line)); };
	auto result = RunProcess(options);
	unsetenv("AEGISUB_TEST_SECRET");
	EXPECT_EQ(3, result.exit_code);
	EXPECT_FALSE(result.Succeeded());
	EXPECT_EQ((std::vector<std::string>{"err"}), result.errors);
	std::vector<std::string> expected{"one", "two", "three", "from stdin", "last[][yes]", fs::canonical(root).string()};
#ifdef __linux__
	// Only the three standard streams reach the tool.
	expected.insert(expected.end(), {"0", "1", "2"});
#endif
	EXPECT_EQ(expected, result.output);
	EXPECT_NE(std::find(seen.begin(), seen.end(), "E:err"), seen.end());
	EXPECT_NE(std::find(seen.begin(), seen.end(), "O:three"), seen.end());

	auto many = Shell("i=0; while [ $i -lt 500 ]; do echo $i; i=$((i+1)); done; head -c 100000 /dev/zero | tr '\\0' x", root);
	many.keep_lines = 3;
	many.max_line = 10;
	result = RunProcess(many);
	EXPECT_TRUE(result.Succeeded());
	EXPECT_TRUE(result.truncated);
	EXPECT_EQ((std::vector<std::string>{"498", "499", "xxxxxxxxxx"}), result.output);
#endif
}

#ifndef _WIN32
TEST_F(workbench_storage, a_tool_can_close_stdin_before_reading_all_input) {
	auto options = Shell("exec 0<&-; echo closed; exit 3", root);
	options.input.assign(1024 * 1024, 'x');
	options.timeout = std::chrono::seconds(5);
	auto result = RunProcess(options);
	EXPECT_EQ(3, result.exit_code);
	EXPECT_EQ((std::vector<std::string>{"closed"}), result.output);
}
#else
TEST_F(workbench_storage, a_throwing_tool_output_callback_cancels_the_tool_and_propagates) {
	auto system_root = std::getenv("SystemRoot");
	ASSERT_NE(nullptr, system_root);
	ProcessOptions options;
	options.argv = {(Path(system_root) / "System32/cmd.exe").string(), "/D", "/Q", "/S", "/C",
	                "echo ready & for /L %i in (1,1,2147483647) do @rem"};
	options.folder = root;
	options.timeout = std::chrono::seconds(15);
	options.on_line = [](bool, std::string_view) { throw std::logic_error("output callback failed"); };
	auto began = std::chrono::steady_clock::now();
	EXPECT_THROW(RunProcess(options), std::logic_error);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
}
#endif

TEST_F(workbench_storage, a_tool_and_what_it_started_end_on_cancel_timeout_and_when_it_exits_first) {
#ifdef _WIN32
	GTEST_SKIP() << "requires POSIX shell jobs and kill";
#else
	auto pid_file = root / "child.pid";
	auto child = [&] { std::ifstream in(pid_file); std::string pid; in >> pid; return pid; };
	auto starts = [&](std::string const& tail) {
		return Shell("sleep 30 & echo $! > " + pid_file.string() + "; echo started; " + tail, root);
	};

	auto timed = starts("wait");
	timed.timeout = std::chrono::milliseconds(300);
	auto began = std::chrono::steady_clock::now();
	auto result = RunProcess(timed);
	EXPECT_TRUE(result.timed_out);
	EXPECT_FALSE(result.Succeeded());
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
	EXPECT_FALSE(Running(child()));

	std::stop_source stop;
	auto cancelled = starts("wait");
	cancelled.on_line = [&](bool, std::string_view line) { if (line == "started") stop.request_stop(); };
	result = RunProcess(cancelled, stop.get_token());
	EXPECT_TRUE(result.cancelled);
	EXPECT_FALSE(Running(child()));

	// A tool that exits while what it started still holds its output does not leave that running.
	began = std::chrono::steady_clock::now();
	result = RunProcess(starts("exit 0"));
	EXPECT_EQ(0, result.exit_code);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
	EXPECT_FALSE(Running(child()));

	auto quiet = Shell("exec >/dev/null 2>&1; sleep 30", root);
	quiet.timeout = std::chrono::milliseconds(300);
	began = std::chrono::steady_clock::now();
	EXPECT_TRUE(RunProcess(quiet).timed_out);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
#endif
}

TEST_F(workbench_storage, the_tools_are_found_on_the_search_path_or_chosen_and_checked_for_their_versions) {
#ifdef _WIN32
	GTEST_SKIP() << "requires executable POSIX shell scripts and a colon-separated PATH";
#else
	auto tool = [&](Path folder, std::string name, std::string script) {
		fs::create_directories(folder);
		auto path = folder / name;
		Put(path, "#!/bin/sh\n" + script + "\n");
		fs::permissions(path, fs::perms::owner_all);
		return Path(path);
	};
	auto bin = root / "bin", other = root / "other";
	tool(bin, "yt-dlp", "echo 2026.08.19");
	tool(bin, "ffmpeg", "echo 'ffmpeg version 8.0.1-3ubuntu2 Copyright (c) 2000-2025'");
	tool(bin, "ffprobe", "echo 'ffprobe version 8.0.1 Copyright'");
	tool(bin, "deno", "echo 'deno 2.1.0 (stable, release, x86_64)'");
	tool(bin, "node", "echo v22.22.1");
	Put(bin / "qjs", "not executable");
	auto old_path = std::string(std::getenv("PATH"));
	setenv("PATH", (":" + bin.string() + ":relative").c_str(), 1);

	EXPECT_EQ(Path(bin / "node"), FindOnPath("node"));
	EXPECT_EQ(Path(), FindOnPath("qjs"));
	auto set = CheckTools();
	EXPECT_TRUE(set.Ready());
	EXPECT_EQ("2026.08.19", set.yt_dlp.version);
	EXPECT_EQ("8.0.1-3ubuntu2", set.ffmpeg.version);
	// Deno is preferred but too old here, so Node is used.
	EXPECT_EQ(Tool::Node, set.runtime.tool);
	EXPECT_EQ("22.22.1", set.runtime.version);
	EXPECT_EQ((std::vector<std::string>{"--no-remote-components", "--no-js-runtimes", "--js-runtimes", "node:" + (bin / "node").string(),
	                                    "--ffmpeg-location", bin.string()}), set.Arguments());
	auto deno = CheckTool(Tool::Deno);
	EXPECT_FALSE(deno.Usable());
	EXPECT_NE(std::string::npos, deno.problem.find("older than 2.3.0")) << deno.problem;

	// A chosen path wins, also for the runtime, which is then the only one tried.
	auto new_deno = tool(other, "deno", "echo 'deno 2.5.1 (stable)'");
	auto qjs = tool(other, "qjs", "echo 'QuickJS version 2024-01-13'; exit 1");
	set = CheckTools({{Tool::Deno, new_deno}});
	EXPECT_EQ(new_deno, set.runtime.path);
	EXPECT_TRUE(set.runtime.chosen);
	EXPECT_EQ(Tool::QuickJs, CheckTools({{Tool::QuickJs, qjs}}).runtime.tool);
	EXPECT_EQ("2024-01-13", CheckTool(Tool::QuickJs, qjs).version);
	EXPECT_FALSE(CheckTool(Tool::QuickJs, tool(other, "old-qjs", "echo 'QuickJS version 2021-03-27'")).Usable());
	EXPECT_TRUE(CheckTool(Tool::QuickJs, tool(other, "ng", "echo 'QuickJS-ng version 0.10.1'")).Usable());

	// What cannot be used says why.
	EXPECT_NE(std::string::npos, CheckTool(Tool::YtDlp, tool(other, "old", "echo 2024.12.23")).problem.find("older than 2025.11.12"));
	EXPECT_NE(std::string::npos, CheckTool(Tool::YtDlp, tool(other, "broken", "echo 2026.01.01; exit 2")).problem.find("exit code 2"));
	EXPECT_NE(std::string::npos, CheckTool(Tool::Ffmpeg, tool(other, "fake", "echo hello")).problem.find("does not report"));
	EXPECT_NE(std::string::npos, CheckTool(Tool::Ffmpeg, Path("ffmpeg")).problem.find("not a program that can be run"));
	set = CheckTools({{Tool::Ffprobe, tool(other, "ffprobe", "echo 'ffprobe version 7.1'")}});
	EXPECT_FALSE(set.Ready());
	EXPECT_NE(std::string::npos, set.ffprobe.problem.find("same folder")) << set.ffprobe.problem;
	set = CheckTools({{Tool::Node, other / "missing"}});
	EXPECT_FALSE(set.runtime.Usable());
	EXPECT_TRUE(set.Ready());
	EXPECT_EQ((std::vector<std::string>{"--no-remote-components", "--no-js-runtimes", "--ffmpeg-location", bin.string()}), set.Arguments());

	setenv("PATH", (root / "empty").c_str(), 1);
	set = CheckTools();
	setenv("PATH", old_path.c_str(), 1);
	EXPECT_FALSE(set.Ready());
	EXPECT_NE(std::string::npos, set.yt_dlp.problem.find("not found")) << set.yt_dlp.problem;
	EXPECT_NE(std::string::npos, set.runtime.problem.find("No JavaScript runtime")) << set.runtime.problem;
#endif
}

// A stand-in for yt-dlp reading a browser: it records how it was run, then behaves as the script says.
ToolStatus FakeReader(Path const& folder, std::string const& behaviour) {
	fs::create_directories(folder);
	auto path = folder / "yt-dlp";
	Put(path, "#!/bin/sh\n"
		"log=\"" + (folder / "runs.log").string() + "\"\n"
		"echo \"ARGS $*\" >> \"$log\"\n"
		"echo \"TMPDIR=$TMPDIR TEMP=$TEMP PWD=$(pwd) PROXY=$https_proxy\" >> \"$log\"\n"
		"out=''; prev=''\n"
		"for a in \"$@\"; do [ \"$prev\" = --cookies ] && out=$a; prev=$a; done\n"
		"echo \"OUT $out\" >> \"$log\"\n"
		+ behaviour + "\n");
	fs::permissions(path, fs::perms::owner_all);
	ToolStatus status;
	status.tool = Tool::YtDlp;
	status.path = path;
	status.version = "2026.03.17";
	return status;
}
std::string const two_sites = "printf '# Netscape HTTP Cookie File\\n"
	".bilibili.com\\tTRUE\\t/\\tTRUE\\t4102444800\\tSESSDATA\\tsecret\\n"
	".example.org\\tTRUE\\t/\\tFALSE\\t4102444800\\tother\\tsite\\n' > \"$out\"\n"
	"echo 'Extracting cookies from firefox' >&2; echo 'Extracted 2 cookies from firefox' >&2\n"
	"echo 'ERROR: You must provide at least one URL.' >&2; exit 2";

TEST_F(workbench_storage, a_browser_profile_is_read_without_an_address_and_only_the_site_cookies_are_kept) {
#ifdef _WIN32
	GTEST_SKIP() << "requires a POSIX shell yt-dlp fixture and POSIX permissions";
#else
	auto area = PrivateArea(root / "machine" / "workbench.sqlite3");
	EXPECT_EQ(fs::perms::owner_all, fs::status(area).permissions() & fs::perms::all);
	auto profile = root / "profile";
	fs::create_directories(profile);
	BrowserSource source{Browser::Firefox, profile};
	auto bilibili = *FindSite("bilibili");
	auto yt = FakeReader(root / "bin", two_sites);
	auto read = ReadBrowserCookies(yt, source, bilibili, area, 1000);
	EXPECT_EQ(BrowserProblem::None, read.problem) << read.detail;
	ASSERT_EQ(1u, read.cookies.size());
	EXPECT_EQ("SESSDATA", read.cookies[0].name);
	EXPECT_EQ(2u, read.read);
	EXPECT_EQ(1u, read.scope.dropped);
	EXPECT_TRUE(read.scope.login_cookie);
	EXPECT_FALSE(read.cleanup_failed);
	// The export, with the other site's cookie, is gone, and so is the folder the run had.
	EXPECT_TRUE(fs::is_empty(area));
	auto log = detail::ReadBytes(root / "bin" / "runs.log");
	EXPECT_NE(std::string::npos, log.find("ARGS --ignore-config --no-plugin-dirs --no-cache-dir --cookies-from-browser firefox:" +
	                                      profile.string() + " --cookies " + area.string())) << log;
	auto args = log.substr(0, log.find('\n'));
	EXPECT_EQ(std::string::npos, args.find("://")) << "no address is passed: " << args;
	auto out = log.substr(log.find("OUT ") + 4);
	out = out.substr(0, out.find('\n'));
	auto run_folder = Path(out).parent_path().string();
	EXPECT_NE(std::string::npos, log.find("TMPDIR=" + run_folder + " TEMP=" + run_folder + " PWD=" + run_folder + " PROXY=http://127.0.0.1:9")) << log;
#endif
}

TEST_F(workbench_storage, a_failed_browser_read_says_why_and_leaves_nothing_behind) {
#ifdef _WIN32
	GTEST_SKIP() << "requires a POSIX shell yt-dlp fixture";
#else
	auto area = PrivateArea(root / "machine" / "workbench.sqlite3");
	auto profile = root / "profile";
	BrowserSource source{Browser::Chrome, profile};
	auto bilibili = *FindSite("bilibili");
	auto read = [&](std::string const& name, std::string const& behaviour) {
		return ReadBrowserCookies(FakeReader(root / name, behaviour), source, bilibili, area, 1000);
	};
	struct Case { std::string name, behaviour; BrowserProblem problem; };
	std::vector<Case> cases{
		{"missing", "echo \"ERROR: could not find chrome cookies database in \\\"/x\\\"\" >&2; exit 1", BrowserProblem::NoProfile},
		{"locked", "echo 'ERROR: Could not copy Chrome cookie database. See  https://github.com/yt-dlp/yt-dlp/issues/7271' >&2; exit 1",
		 BrowserProblem::InUse},
		{"dpapi", "echo 'ERROR: Failed to decrypt with DPAPI. See https://github.com/yt-dlp/yt-dlp/issues/10927' >&2; exit 1",
		 BrowserProblem::Decryption},
		{"partial", two_sites + "; echo 'Extracted 9 cookies from chrome (3 could not be decrypted)' >&2", BrowserProblem::Partial},
		{"other", "printf '# Netscape HTTP Cookie File\\n.example.org\\tTRUE\\t/\\tFALSE\\t0\\tx\\ty\\n' > \"$out\"; exit 2",
		 BrowserProblem::NoSiteCookies},
		{"nothing", "exit 2", BrowserProblem::Failed},
		{"garbage", "echo 'not cookies' > \"$out\"; exit 2", BrowserProblem::Failed},
	};
	// The partial case writes its file first; what was decrypted is not used either way.
	cases[3].behaviour = "echo 'Extracted 9 cookies from chrome (3 could not be decrypted)' >&2; " + two_sites;
	for (auto const& c : cases) {
		auto result = read(c.name, c.behaviour);
		EXPECT_EQ(c.problem, result.problem) << c.name << ": " << result.detail;
		EXPECT_TRUE(result.cookies.empty() || c.problem == BrowserProblem::None) << c.name;
		EXPECT_TRUE(fs::is_empty(area)) << c.name;
	}
	EXPECT_NE(std::string::npos, read("dpapi2", cases[2].behaviour).detail.find("DPAPI"));
	ToolStatus none;
	none.problem = "yt-dlp was not found.";
	EXPECT_EQ(BrowserProblem::MissingTool, ReadBrowserCookies(none, source, bilibili, area, 0).problem);

	// A run still going when stopped is ended with its folder.
	std::stop_source stop;
	std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); stop.request_stop(); });
	auto slow = ReadBrowserCookies(FakeReader(root / "slow", "touch \"$out\"; sleep 30"), source, bilibili, area, 0, stop.get_token());
	later.join();
	EXPECT_EQ(BrowserProblem::Cancelled, slow.problem);
	EXPECT_TRUE(fs::is_empty(area));
#endif
}

TEST_F(workbench_storage, browser_profiles_and_their_fields_are_checked_before_yt_dlp_sees_them) {
#ifdef _WIN32
	GTEST_SKIP() << "requires Linux HOME and XDG browser profile locations";
#else
	auto home = root / "home";
	auto firefox = home / ".mozilla" / "firefox";
	fs::create_directories(firefox / "abc.default-release");
	fs::create_directories(firefox / "empty.profile");
	Put(firefox / "abc.default-release" / "cookies.sqlite", "");
	auto chrome = home / ".config" / "google-chrome";
	fs::create_directories(chrome / "Default" / "Network");
	Put(chrome / "Default" / "Network" / "Cookies", "");
	fs::create_directories(chrome / "Profile 2");
	Put(chrome / "Profile 2" / "Cookies", "");
	fs::create_directories(chrome / "System Profile");
	Put(chrome / "System Profile" / "Cookies", "");
	auto old_home = std::string(std::getenv("HOME"));
	auto old_config = std::getenv("XDG_CONFIG_HOME") ? std::string(std::getenv("XDG_CONFIG_HOME")) : std::string();
	setenv("HOME", home.c_str(), 1);
	unsetenv("XDG_CONFIG_HOME");
	auto ff = FindBrowserProfiles(Browser::Firefox);
	auto gc = FindBrowserProfiles(Browser::Chrome);
	auto edge = FindBrowserProfiles(Browser::Edge);
	setenv("HOME", old_home.c_str(), 1);
	if (!old_config.empty()) setenv("XDG_CONFIG_HOME", old_config.c_str(), 1);
	ASSERT_EQ(1u, ff.size());
	EXPECT_EQ(Path(firefox / "abc.default-release"), ff[0].path);
	ASSERT_EQ(2u, gc.size());
	EXPECT_EQ("Default", gc[0].name);
	EXPECT_EQ("Profile 2", gc[1].name);
	EXPECT_TRUE(edge.empty());

	auto profile = Path(firefox / "abc.default-release");
	EXPECT_EQ("firefox:" + profile.string(), BrowserSpec({Browser::Firefox, profile}));
	EXPECT_EQ("firefox:" + profile.string() + "::Work", BrowserSpec({Browser::Firefox, profile, "", "Work"}));
	EXPECT_EQ("chrome+GNOMEKEYRING:" + gc[0].path.string(), BrowserSpec({Browser::Chrome, gc[0].path, "gnomekeyring"}));
	EXPECT_EQ("Firefox · abc.default-release · Work", BrowserLabel({Browser::Firefox, profile, "", "Work"}));
	for (BrowserSource bad : std::vector<BrowserSource>{
	         {Browser::Firefox, Path()}, {Browser::Firefox, Path("relative")}, {Browser::Firefox, Path("/a::b")},
	         {Browser::Firefox, Path("/a\nb")}, {Browser::Firefox, Path("/a ")}, {Browser::Firefox, profile, "kwallet"},
	         {Browser::Chrome, profile, "--exec"}, {Browser::Chrome, profile, "", "Work"},
	         {Browser::Firefox, profile, "", "a:b"}, {Browser::Firefox, profile, "", "none"}, {Browser::Firefox, profile, "", " x"}})
		EXPECT_THROW(BrowserSpec(bad), std::runtime_error) << bad.profile << " " << bad.keyring << " " << bad.container;
#endif
}

TEST_F(workbench_storage, the_private_area_sweep_removes_what_ended_uses_left_and_keeps_running_ones) {
	auto area = PrivateArea(root / "machine" / "workbench.sqlite3");
	PrivateFolder running(area);
	Put(running.Get() / "cookies.txt", "live");
	fs::create_directories(area / "crashed" / "nested");
	Put(area / "crashed" / "nested" / "cookies.txt", "left");
	Put(area / "crashed.lock", "");
	fs::create_directories(area / "nolock");
	auto swept = SweepPrivateArea(area);
	EXPECT_EQ(2, swept.removed);
	EXPECT_EQ(0, swept.left);
	EXPECT_FALSE(fs::exists(area / "crashed"));
	EXPECT_FALSE(fs::exists(area / "crashed.lock"));
	EXPECT_TRUE(fs::exists(running.Get() / "cookies.txt"));
	auto path = running.Get();
	EXPECT_TRUE(running.Remove());
	EXPECT_FALSE(fs::exists(path));
	EXPECT_TRUE(fs::is_empty(area));
}

TEST_F(workbench_storage, not_asking_again_is_remembered_per_browser_profile_and_can_be_taken_back) {
	Index index(root / "machine" / "workbench.sqlite3");
	auto profile = Path(root / "p");
	EXPECT_FALSE(index.BrowserConsent("firefox", profile, ""));
	index.RememberBrowserConsent("firefox", profile, "");
	index.RememberBrowserConsent("firefox", profile, "");
	EXPECT_TRUE(index.BrowserConsent("firefox", profile, ""));
	EXPECT_FALSE(index.BrowserConsent("firefox", profile, "Work"));
	EXPECT_FALSE(index.BrowserConsent("chrome", profile, ""));
	ASSERT_EQ(1u, index.BrowserConsents().size());
	EXPECT_EQ(profile, index.BrowserConsents()[0].profile);
	index.RevokeBrowserConsent("firefox", profile, "");
	EXPECT_FALSE(index.BrowserConsent("firefox", profile, ""));
	EXPECT_TRUE(index.BrowserConsents().empty());
	EXPECT_EQ("Niconico", FindSite("niconico")->name);
	EXPECT_TRUE(DomainAllowed(".live.nicovideo.jp", *FindSite("niconico")));
}

TEST(workbench_cookies, netscape_files_are_checked_line_by_line_and_kept_only_for_the_site) {
	std::string const file = "\xEF\xBB\xBF# Netscape HTTP Cookie File\r\n"
		"# comment\r\n\r\n"
		".bilibili.com\tTRUE\t/\tTRUE\t4102444800\tSESSDATA\tsecret-value\r\n"
		"#HttpOnly_www.bilibili.com\tFALSE\t/video\tFALSE\t0\tsession\t\r\n"
		".bilibili.com\tTRUE\t/\tFALSE\t1000\told\tgone\r\n"
		".evilbilibili.com\tTRUE\t/\tFALSE\t0\tSESSDATA\tstolen\r\n"
		"bilibili.com.example\tFALSE\t/\tFALSE\t0\tSESSDATA\tstolen\r\n"
		".youtube.com\tTRUE\t/\tTRUE\t0\tSAPISID\tother-site\r\n";
	auto cookies = ParseCookieFile(file);
	ASSERT_EQ(6u, cookies.size());
	EXPECT_TRUE(cookies[1].http_only);
	EXPECT_EQ("www.bilibili.com", cookies[1].domain);
	EXPECT_EQ("", cookies[1].value);
	EXPECT_EQ(0, cookies[1].expires);
	EXPECT_EQ(cookies, ParseCookieFile(WriteCookieFile(cookies)));

	auto const& bilibili = *FindSite("bilibili");
	for (auto domain : {"bilibili.com", ".bilibili.com", "www.bilibili.com", "API.BILIBILI.COM"}) EXPECT_TRUE(DomainAllowed(domain, bilibili)) << domain;
	for (auto domain : {"evilbilibili.com", "bilibili.com.example", "com", ".com", "youtube.com", ""}) EXPECT_FALSE(DomainAllowed(domain, bilibili)) << domain;
	EXPECT_EQ(nullptr, FindSite("example"));

	CookieScope scope;
	auto kept = FilterCookies(cookies, bilibili, 2000, &scope);
	ASSERT_EQ(2u, kept.size());
	EXPECT_EQ("SESSDATA", kept[0].name);
	EXPECT_EQ("session", kept[1].name);
	EXPECT_EQ((std::vector<std::string>{"bilibili.com", "www.bilibili.com"}), scope.domains);
	EXPECT_EQ(2u, scope.kept);
	EXPECT_EQ(3u, scope.dropped);
	EXPECT_EQ(1u, scope.expired);
	EXPECT_EQ(1u, scope.session);
	EXPECT_TRUE(scope.login_cookie);
	EXPECT_EQ(4102444800, scope.login_expires);
	FilterCookies(cookies, bilibili, 4102444800, &scope);
	EXPECT_FALSE(scope.login_cookie);

	auto refused = [](std::string const& text, std::string const& says) {
		try { ParseCookieFile(text); ADD_FAILURE() << "accepted: " << text; }
		catch (CookieFormatError const& e) { EXPECT_NE(std::string::npos, std::string(e.what()).find(says)) << e.what(); }
	};
	std::string const head = "# Netscape HTTP Cookie File\n";
	refused("", "empty");
	refused(".a.com\tTRUE\t/\tFALSE\t0\tn\tv\n", "begins with");
	refused("[{\"domain\": \".bilibili.com\"}]", "JSON");
	refused(std::string("SQLite format 3") + '\0', "cookie database");
	refused("Cookie: SESSDATA=1", "request header");
	refused(head + ".a.com\tTRUE\t/\tFALSE\t0\tn\n", "Line 2 of the cookie file does not have the seven");
	refused(head + ".a.com\tyes\t/\tFALSE\t0\tn\tv\n", "TRUE or FALSE");
	refused(head + "a..com\tTRUE\t/\tFALSE\t0\tn\tv\n", "invalid domain");
	refused(head + "a/b.com\tTRUE\t/\tFALSE\t0\tn\tv\n", "invalid domain");
	refused(head + ".a.com\tTRUE\tx\tFALSE\t0\tn\tv\n", "path");
	refused(head + ".a.com\tTRUE\t/\tFALSE\t-1\tn\tv\n", "expiry");
	refused(head + ".a.com\tTRUE\t/\tFALSE\t1.5\tn\tv\n", "expiry");
	refused(head + ".a.com\tTRUE\t/\tFALSE\t0\t\tv\n", "without a name");
	refused(head + ".a.com\tTRUE\t/\tFALSE\t0\tn\tv\x01\n", "control character");
	refused(head + std::string(max_cookie_line + 1, 'x') + "\n", "longer than 16 KB");
	refused(head + std::string(max_cookie_file, '#'), "larger than 4 MB");
	EXPECT_TRUE(ParseCookieFile("# HTTP Cookie File\n").empty());
}

namespace {
// A keychain kept in a map, which can be told to fail.
struct FakeKeychain {
	std::map<std::string, std::string> items;
	bool saves = true, forgets = true, corrupts = false;
	SecretKeeper Keeper() {
		return {[this](std::string const& key, std::string const& value) {
			        if (!saves) return false;
			        items[key] = corrupts ? value.substr(1) : value;
			        return true;
		        },
		        [this](std::string const& key) -> std::optional<std::string> {
			        auto it = items.find(key);
			        return it == items.end() ? std::nullopt : std::optional(it->second);
		        },
		        [this](std::string const& key) { return forgets && items.erase(key) > 0; }};
	}
};
}

TEST_F(workbench_storage, account_credentials_are_kept_by_revision_and_never_used_elsewhere_or_after_clearing) {
	auto file = root / "workbench.sqlite";
	Index index(file);
	FakeKeychain keychain;
	auto keeper = keychain.Keeper();
	EXPECT_ANY_THROW(index.CreateAccount("example", "someone"));
	auto account = index.CreateAccount("bilibili", "主账号");
	EXPECT_FALSE(account.has_credential);
	EXPECT_EQ(AccountState::NeedsReauth, account.state);
	auto cookies = ParseCookieFile("# Netscape HTTP Cookie File\n"
		".bilibili.com\tTRUE\t/\tTRUE\t4102444800\tSESSDATA\tfirst\n"
		".youtube.com\tTRUE\t/\tTRUE\t4102444800\tSAPISID\tother-site\n");
	EXPECT_ANY_THROW(index.StoreCredential(account.id, {cookies[1]}, AuthSource::File, Persistence::Session, "", keeper));

	// A session credential stays in this process, holding only the site's cookies.
	account = index.StoreCredential(account.id, cookies, AuthSource::File, Persistence::Session, "", keeper);
	EXPECT_EQ(1, account.revision);
	EXPECT_EQ(AccountState::Unknown, account.state);
	EXPECT_EQ((std::vector<std::string>{"bilibili.com"}), account.scope.domains);
	EXPECT_TRUE(account.scope.login_cookie);
	EXPECT_TRUE(keychain.items.empty());
	auto text = index.LoadCredential(account.id, keeper);
	ASSERT_TRUE(text);
	EXPECT_EQ(std::string::npos, text->find("other-site"));
	EXPECT_EQ(1u, ParseCookieFile(*text).size());
	SqlFixture sql(file);
	EXPECT_EQ(std::string::npos, sql.Query("SELECT secret_ref FROM account_profiles").find("first"));
	index.SetAccountState(account.id, 1, AccountState::Validated);
	EXPECT_EQ(AccountState::Validated, index.GetAccount(account.id).state);

	// The keychain must give a remembered credential back intact, or nothing changes.
	cookies[0].value = "second";
	keychain.corrupts = true;
	EXPECT_ANY_THROW(index.StoreCredential(account.id, cookies, AuthSource::Browser, Persistence::Remembered, "firefox:main", keeper));
	EXPECT_TRUE(keychain.items.empty());
	keychain.corrupts = false;
	keychain.saves = false;
	EXPECT_ANY_THROW(index.StoreCredential(account.id, cookies, AuthSource::Browser, Persistence::Remembered, "firefox:main", keeper));
	EXPECT_EQ(1, index.GetAccount(account.id).revision);
	EXPECT_EQ(AccountState::Validated, index.GetAccount(account.id).state);
	keychain.saves = true;

	// An attempt still reading revision 1 keeps it until the attempt finishes.
	sql.Exec("INSERT INTO tasks(task_id,name,source_kind,auth_mode,account_id,state,created_at,updated_at)"
	         " VALUES('web-task','clip','web','account','" + account.id + "','running',1,1);"
	         "INSERT INTO attempts(attempt_id,task_id,account_id,credential_revision,state,started_at)"
	         " VALUES('attempt','web-task','" + account.id + "',1,'running',1)");
	account = index.StoreCredential(account.id, cookies, AuthSource::Browser, Persistence::Remembered, "firefox:main", keeper);
	EXPECT_EQ(2, account.revision);
	EXPECT_EQ(AccountState::Unknown, account.state);
	EXPECT_EQ("firefox:main", account.browser);
	EXPECT_TRUE(account.cleanup_pending);
	EXPECT_EQ(1u, keychain.items.size());
	EXPECT_NE(std::string::npos, index.LoadCredential(account.id, keeper)->find("second"));
	index.SetAccountState(account.id, 1, AccountState::Validated);
	EXPECT_EQ(AccountState::Unknown, index.GetAccount(account.id).state);
	EXPECT_EQ(1, index.RetryCredentialCleanup(keeper));
	sql.Exec("UPDATE attempts SET state='failed',finished_at=2");
	EXPECT_EQ(0, index.RetryCredentialCleanup(keeper));
	EXPECT_FALSE(index.GetAccount(account.id).cleanup_pending);
	EXPECT_EQ((std::vector<std::pair<std::string, std::string>>{{"web-task", "clip"}}), index.AccountTasks(account.id));

	// Another machine or user account gets no credential, even when the keychain could give it.
	sql.Exec("UPDATE account_profiles SET binding='elsewhere'");
	EXPECT_EQ(AccountState::NeedsReauth, index.GetAccount(account.id).state);
	EXPECT_FALSE(index.LoadCredential(account.id, keeper));
	EXPECT_EQ("needs_reauth", sql.Query("SELECT state FROM account_profiles"));
	account = index.StoreCredential(account.id, cookies, AuthSource::File, Persistence::Session, "", keeper);
	EXPECT_TRUE(keychain.items.empty());
	// A session credential is gone after a restart.
	DropSessionSecret("Aegisub/workbench/account/" + account.id + "/3");
	EXPECT_EQ(AccountState::NeedsReauth, index.GetAccount(account.id).state);
	EXPECT_FALSE(index.LoadCredential(account.id, keeper));

	// Clearing stops use at once; a keychain that will not let go is tried again later.
	account = index.StoreCredential(account.id, cookies, AuthSource::File, Persistence::Remembered, "", keeper);
	keychain.forgets = false;
	EXPECT_FALSE(index.ClearCredential(account.id, keeper));
	account = index.GetAccount(account.id);
	EXPECT_FALSE(account.has_credential);
	EXPECT_TRUE(account.cleanup_pending);
	EXPECT_EQ(AccountState::NeedsReauth, account.state);
	EXPECT_FALSE(index.LoadCredential(account.id, keeper));
	EXPECT_ANY_THROW(index.RemoveAccount(account.id, keeper));
	keychain.forgets = true;
	EXPECT_EQ(0, index.RetryCredentialCleanup(keeper));
	EXPECT_TRUE(keychain.items.empty());

	auto spare = index.CreateAccount("youtube", "spare");
	spare = index.StoreCredential(spare.id, cookies, AuthSource::File, Persistence::Remembered, "", keeper);
	EXPECT_EQ(2u, index.Accounts().size());
	EXPECT_EQ(1u, index.Accounts("youtube").size());
	index.RenameAccount(spare.id, "renamed");
	EXPECT_EQ("renamed", index.GetAccount(spare.id).name);
	index.RemoveAccount(spare.id, keeper);
	EXPECT_TRUE(keychain.items.empty());
	EXPECT_ANY_THROW(index.GetAccount(spare.id));

	index.MarkSensitiveFile(root / "dl/../cookies.txt");
	EXPECT_TRUE(index.SensitiveFile(root / "cookies.txt"));
	EXPECT_FALSE(index.SensitiveFile(root / "other.txt"));
}

TEST_F(workbench_storage, native_file_scans_and_paged_reads_cover_ten_thousand_paths) {
	using Clock = std::chrono::steady_clock;
	using Milliseconds = std::chrono::duration<double, std::milli>;
	std::vector<Manifest> projects;
	Index index(root / "workbench.sqlite");
	for (int p = 0; p < 40; ++p) {
		auto project = Create(root, "project-" + std::to_string(p), Kind::Project, folders);
		for (int f = 0; f < 250; ++f) Put(project.root / "subtitles" / (std::to_string(f) + ".srt"), "");
		index.Remember(project);
		projects.push_back(std::move(project));
	}
	auto start = Clock::now();
	for (auto const& project : projects) index.RebuildFiles(project);
	double scan_ms = Milliseconds(Clock::now() - start).count();
	std::vector<double> read_ms;
	for (int i = 0; i < 100; ++i) {
		auto const& project = projects[i % projects.size()];
		start = Clock::now();
		auto rows = index.Files(project.id, 0, 50);
		read_ms.push_back(Milliseconds(Clock::now() - start).count());
		ASSERT_EQ(50u, rows.size());
		ASSERT_EQ(250, index.Scan(project.id).files);
	}
	auto first = read_ms.front();
	std::sort(read_ms.begin(), read_ms.end());
	std::cout << "Native index: 40 projects, 10000 files, scan " << scan_ms << " ms; first page "
	          << first << " ms; 50-row page p95 " << read_ms[94] << " ms\n";
	EXPECT_EQ("10000", SqlFixture(root / "workbench.sqlite").Query("SELECT count(*) FROM file_entries"));
}

TEST_F(workbench_storage, a_changed_input_stays_unregistered_and_its_original_task_can_resume) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	auto path = project.root / "video/clip";
	Put(path, "good");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"video/clip", "video/clip"});
	auto output = index.Outputs(task).at(0);
	EXPECT_EQ(1u, index.Outputs(task).size());
	auto mtime = fs::last_write_time(path);
	Put(path, "evil"); fs::last_write_time(path, mtime);
	EXPECT_ANY_THROW(index.RunRegistration(task));
	EXPECT_EQ("needs_attention", index.Registrations().at(0).state);
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	Index reopen(file); reopen.RecoverInterrupted();
	EXPECT_EQ("needs_attention", reopen.Registrations().at(0).state);
	Put(path, "good");
	reopen.RunRegistration(task);
	EXPECT_EQ(0, reopen.UnfinishedRegistrations());
	EXPECT_EQ("succeeded", reopen.Registrations().at(0).state);
	auto registered = Open(project.root);
	auto json = Decode(registered.bytes);
	auto const& data = static_cast<json::Object const&>(json);
	auto const& rows = static_cast<json::Array const&>(data.at("assets"));
	ASSERT_EQ(1u, rows.size());
	auto const& asset = static_cast<json::Object const&>(rows[0]);
	EXPECT_EQ(output.asset_id, static_cast<json::String const&>(asset.at("asset_id")));
	EXPECT_EQ(output.id, static_cast<json::String const&>(asset.at("output_id")));
	EXPECT_EQ("video/clip", static_cast<json::String const&>(asset.at("path")));
	EXPECT_EQ("todo", static_cast<json::String const&>(data.at("status")));
	EXPECT_EQ(1u, static_cast<json::Array const&>(data.at("history")).size());
	EXPECT_EQ(std::string::npos, registered.bytes.find(project.root.string()));
	reopen.RunRegistration(task);
	EXPECT_EQ(registered.bytes, Open(project.root).bytes);
	EXPECT_EQ("good", Bytes(path));
}

TEST_F(workbench_storage, retry_after_manifest_commit_reconciles_each_output_without_repeating_history) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Put(project.root / "a", "first"); Put(project.root / "b", "second");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"b","a"});
	SqlFixture sql(file);
	sql.Exec("CREATE TRIGGER refuse_ack BEFORE UPDATE OF stage ON outputs WHEN NEW.path='b' AND NEW.stage='registered' "
	         "BEGIN SELECT RAISE(ABORT,'lost acknowledgement'); END");
	EXPECT_ANY_THROW(index.RunRegistration(task));
	EXPECT_EQ(1, index.Registrations().at(0).registered);
	EXPECT_EQ("1", sql.Query("SELECT count(*) FROM pending_steps"));
	auto published = Open(project.root);
	EXPECT_EQ(3, published.revision);
	index.RebuildFiles(project);
	EXPECT_EQ("1", sql.Query("SELECT count(*) FROM pending_steps"));
	sql.Exec("DROP TRIGGER refuse_ack");
	Index reboot(file);
	reboot.RecoverInterrupted();
	reboot.RunRegistration(task);
	reboot.RunRegistration(task);
	EXPECT_EQ("0", sql.Query("SELECT count(*) FROM pending_steps"));
	EXPECT_EQ("succeeded", reboot.Registrations().at(0).state);
	EXPECT_EQ(2, reboot.Registrations().at(0).registered);
	EXPECT_EQ(published.bytes, Open(project.root).bytes);
	EXPECT_EQ("2", sql.Query("SELECT count(*) FROM attempts"));
}

TEST_F(workbench_storage, cancellation_checks_a_pending_manifest_without_registering_the_missing_output) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Put(project.root / "a", "first"); Put(project.root / "b", "second");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"a","b"});
	Put(project.root / ".aeg/backups/config/project-r2.json", "other backup");
	EXPECT_ANY_THROW(index.RunRegistration(task));
	auto published = Open(project.root);
	EXPECT_EQ(2, published.revision);
	EXPECT_EQ(1, index.Registrations().at(0).registered);
	ASSERT_TRUE(fs::remove(project.root / "b"));
	index.CancelRegistration(task);
	Index reboot(file); reboot.RecoverInterrupted(); reboot.RunRegistration(task);
	auto cancelled = reboot.Registrations().at(0);
	EXPECT_EQ("cancelled", cancelled.state); EXPECT_EQ(1, cancelled.registered);
	EXPECT_EQ("0", SqlFixture(file).Query("SELECT count(*) FROM pending_steps"));
	EXPECT_EQ(published.bytes, Open(project.root).bytes);
	reboot.RunRegistration(task);
	EXPECT_FALSE(fs::exists(project.root / "b"));
}

TEST_F(workbench_storage, cancellation_after_the_only_output_was_published_preserves_the_completed_registration) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Put(project.root / "only", "verified");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"only"});
	SqlFixture sql(file);
	sql.Exec("CREATE TRIGGER wait_ack BEFORE UPDATE OF stage ON outputs WHEN NEW.stage='registered' "
	         "BEGIN SELECT RAISE(ABORT,'test acknowledgement failure'); END");
	EXPECT_ANY_THROW(index.RunRegistration(task));
	auto published = Open(project.root);
	index.CancelRegistration(task);
	sql.Exec("DROP TRIGGER wait_ack");
	Index restart(file); restart.RunRegistration(task);
	EXPECT_EQ("succeeded", restart.Registrations().at(0).state);
	EXPECT_EQ(1, restart.Registrations().at(0).registered);
	EXPECT_EQ("0", sql.Query("SELECT count(*) FROM pending_steps"));
	EXPECT_EQ(published.bytes, Open(project.root).bytes);
}

TEST_F(workbench_storage, startup_only_interrupts_abandoned_active_work_and_honours_a_saved_cancellation) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	Put(project.root / "a", "first"); Put(project.root / "b", "second");
	Index index(file); index.Remember(project);
	auto active = index.QueueRegistration(project, {"a"});
	auto queued = index.QueueRegistration(project, {"b"});
	SqlFixture sql(file);
	sql.Exec("UPDATE tasks SET state='registering' WHERE name='a'; INSERT INTO attempts(attempt_id,task_id,state,started_at)"
	         " SELECT 'fixture-active',task_id,'registering',1 FROM tasks WHERE name='a'");
	{
		workbench::detail::WriteLock owner(root / "registrations.lock");
		Index other(file); other.RecoverInterrupted();
		EXPECT_EQ("registering", sql.Query("SELECT state FROM tasks WHERE name='a'"));
		EXPECT_ANY_THROW(other.RunRegistration(active));
		other.CancelRegistration(queued);
		EXPECT_EQ("cancelled", sql.Query("SELECT state FROM tasks WHERE name='b'"));
		other.CancelRegistration(active);
		EXPECT_EQ("1", sql.Query("SELECT cancel_requested FROM tasks WHERE name='a'"));
	}
	Index restart(file); restart.RecoverInterrupted(); restart.RecoverInterrupted();
	EXPECT_EQ("interrupted", sql.Query("SELECT state FROM tasks WHERE name='a'"));
	EXPECT_EQ("interrupted", sql.Query("SELECT state FROM attempts WHERE attempt_id='fixture-active'"));
	restart.RunRegistration(active);
	EXPECT_EQ("cancelled", sql.Query("SELECT state FROM tasks WHERE name='a'"));
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
}

TEST_F(workbench_storage, registration_refuses_outside_metadata_nested_and_offline_project_paths) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	auto child = Create(project.root, "child", Kind::Project, folders);
	Put(root / "outside", "keep"); Put(child.root / "inside", "keep"); Put(project.root / "usable", "local");
	Index index(file); index.Remember(project);
	for (auto const& name : {"../outside", ".aeg/project.json", "child/inside", "video/../usable"})
		EXPECT_ANY_THROW(index.QueueRegistration(project, {name})) << name;
	std::error_code ec;
	fs::create_symlink(root / "outside", project.root / "alias", ec);
	if (!ec) { EXPECT_ANY_THROW(index.QueueRegistration(project, {"alias"})); }
	EXPECT_EQ(0, index.UnfinishedRegistrations());
	auto task = index.QueueRegistration(project, {"usable"});
	fs::rename(project.root, root / "moved");
	EXPECT_ANY_THROW(index.RunRegistration(task));
	EXPECT_ANY_THROW(index.RebuildFiles(project));
	EXPECT_FALSE(fs::exists(project.root));
	EXPECT_EQ("needs_attention", index.Registrations().at(0).state);
	fs::rename(root / "moved", project.root);
	index.RunRegistration(task);
	EXPECT_EQ(1, index.Registrations().at(0).registered);
}

TEST_F(workbench_storage, episodes_keep_relative_membership_sort_numbers_and_read_each_live_manual_status) {
	auto series_folders = DefaultFolders(Kind::Series);
	series_folders["episodes"] = "制作/各集";
	auto series = Create(root, "一季", Kind::Series, series_folders);
	auto ten = CreateEpisodeProject(series, "十", folders);
	auto two = CreateEpisodeProject(series, "二", folders);
	Index index(root / "workbench.sqlite");
	auto first = index.AddEpisode(series, ten, "10");
	auto both = index.AddEpisode(first, two, "02");
	EXPECT_EQ(both.bytes, index.AddEpisode(first, two, "02").bytes);
	EXPECT_EQ(3, both.revision);
	EXPECT_EQ(first.bytes, Bytes(series.root / ".aeg/backups/config/series-r2.json"));
	ASSERT_EQ(2u, both.episodes.size());
	EXPECT_EQ(two.id, both.episodes[0].project_id);
	EXPECT_EQ(Path("制作/各集/十"), both.episodes[1].relative);
	EXPECT_EQ(ten.bytes, Open(ten.root).bytes);
	auto metadata = two.metadata; metadata.status = "done";
	two = Rename(UpdateMetadata(two, metadata), "已校对");
	auto overview = InspectSeries(series);
	EXPECT_EQ("已校对", overview.states.at(0).name); EXPECT_EQ("done", overview.states[0].status);
	EXPECT_EQ("todo", overview.states.at(1).status);
	EXPECT_EQ(two.id, OpenEpisode(both, both.episodes[0]).id);
	EXPECT_EQ(ten.id, OpenEpisode(both, both.episodes[1]).id);
	fs::rename(ten.root, root / "temporarily-away");
	overview = InspectSeries(series);
	EXPECT_FALSE(overview.states[1].error.empty()); EXPECT_TRUE(overview.states[1].status.empty());
	EXPECT_EQ("10", overview.series.episodes[1].label);
	EXPECT_EQ("done", overview.states[0].status);
	EXPECT_ANY_THROW(OpenEpisode(both, both.episodes[1]));
	auto replacement = Create(ten.root.parent_path(), "十", Kind::Project, folders);
	EXPECT_NE(ten.id, replacement.id);
	EXPECT_ANY_THROW(OpenEpisode(both, both.episodes[1]));
	fs::rename(replacement.root, root / "unrelated");
	fs::rename(root / "temporarily-away", ten.root);
	fs::rename(series.root, root / "moved");
	auto moved = InspectSeries(Open(root / "moved"));
	EXPECT_EQ(both.bytes, moved.series.bytes);
	EXPECT_TRUE(moved.states[1].error.empty());
	EXPECT_EQ(ten.id, OpenEpisode(moved.series, moved.series.episodes[1]).id);
}

TEST_F(workbench_storage, a_project_survives_an_interruption_or_conflict_before_it_joins_a_series) {
	auto series = Create(root, "show", Kind::Series, DefaultFolders(Kind::Series));
	auto child = CreateEpisodeProject(series, "独立", folders);
	Put(child.root / "subtitles/input.srt", "keep original");
	auto changed = Rename(series, "updated");
	Index index(root / "workbench.sqlite"); index.Remember(changed);
	EXPECT_ANY_THROW(index.AddEpisode(series, child, "SP"));
	EXPECT_EQ(changed.bytes, Open(series.root).bytes); EXPECT_EQ(child.bytes, Open(child.root).bytes);
	EXPECT_EQ(1u, index.List().size());
	auto joined = index.AddEpisode(changed, Open(child.root), "SP");
	EXPECT_EQ(child.id, joined.episodes.at(0).project_id);
	EXPECT_ANY_THROW(index.AddEpisode(joined, child, "changed label"));
	EXPECT_EQ(joined.bytes, Open(series.root).bytes);
	EXPECT_EQ("keep original", Bytes(child.root / "subtitles/input.srt"));
}

TEST_F(workbench_storage, linking_checks_conflicting_claims_nested_projects_and_path_boundaries) {
	auto a = Create(root, "A", Kind::Series, DefaultFolders(Kind::Series));
	auto b = Create(root, "B", Kind::Series, DefaultFolders(Kind::Series));
	auto child = CreateEpisodeProject(a, "first", folders);
	Index index(root / "workbench.sqlite");
	a = index.AddEpisode(a, child, "1");
	EXPECT_ANY_THROW(index.AddEpisode(b, child, "1"));
	auto clone_root = b.root / "episodes/copied";
	fs::copy(child.root, clone_root, fs::copy_options::recursive);
	// Only the two series are known to this installation. Their actual manifests decide the conflict.
	Index separate(root / "second/workbench.sqlite"); separate.Remember(a); separate.Remember(b);
	EXPECT_ANY_THROW(separate.AddEpisode(b, Open(clone_root), "1"));
	EXPECT_EQ(b.bytes, Open(b.root).bytes); EXPECT_EQ(a.bytes, Open(a.root).bytes);
	auto inner = Create(b.root, "another series", Kind::Series, DefaultFolders(Kind::Series));
	auto inner_child = CreateEpisodeProject(inner, "inner", folders);
	EXPECT_ANY_THROW(index.AddEpisode(b, inner_child, "2"));
	std::error_code ec;
	fs::create_directory_symlink(a.root, b.root / "alias", ec);
	if (!ec) {
		auto unsafe = Decode(b.bytes);
		json::Object entry; entry["project_id"] = child.id; entry["label"] = "2"; entry["name"] = "linked"; entry["path"] = "alias/episodes/first";
		auto& entries = static_cast<json::Array&>(static_cast<json::Object&>(unsafe).at("episodes"));
		entries.emplace_back(std::move(entry)); WriteJson(b.root / ".aeg/series.json", unsafe);
		EXPECT_FALSE(InspectSeries(b).states.at(0).error.empty());
		static_cast<json::Object&>(entries[0])["path"] = "../A/episodes/first";
		WriteJson(b.root / ".aeg/series.json", unsafe);
		EXPECT_ANY_THROW(Open(b.root));
	}
}

TEST_F(workbench_storage, retry_after_series_publication_recovers_local_positions_without_a_second_membership) {
	auto series = Create(root, "series", Kind::Series, DefaultFolders(Kind::Series));
	auto unrelated = Create(root, "unrelated", Kind::Series, DefaultFolders(Kind::Series));
	auto child = CreateEpisodeProject(series, "clip", folders);
	auto file = root / "workbench.sqlite";
	Index index(file); index.Remember(series); index.Remember(unrelated);
	Put(unrelated.root / ".aeg/series.json", "{}");
	SqlFixture sql(file);
	sql.Exec("CREATE TRIGGER fail_position BEFORE UPDATE ON locations WHEN NEW.name='series' AND "
	         "EXISTS(SELECT 1 FROM locations WHERE kind='project') BEGIN SELECT RAISE(ABORT,'test interrupted positions'); END");
	EXPECT_ANY_THROW(index.AddEpisode(series, child, "1"));
	auto written = Open(series.root);
	ASSERT_EQ(2, written.revision);
	EXPECT_EQ(1u, written.episodes.size());
	EXPECT_EQ("0", sql.Query("SELECT count(*) FROM locations WHERE kind='project'"));
	sql.Exec("DROP TRIGGER fail_position");
	Index fresh(file);
	EXPECT_EQ(written.bytes, fresh.AddEpisode(series, child, "1").bytes);
	EXPECT_EQ("1", sql.Query("SELECT count(*) FROM locations WHERE kind='project'"));
	EXPECT_EQ("{}", Bytes(unrelated.root / ".aeg/series.json"));
}

TEST_F(workbench_storage, removing_an_offline_episode_preserves_its_files_registration_and_pending_task) {
	auto database = root / "workbench.sqlite";
	Index index(database);
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto ten = CreateEpisodeProject(series, "ten", folders);
	auto two = CreateEpisodeProject(series, "two", folders);
	series = index.AddEpisode(series, ten, "10");
	series = index.AddEpisode(series, two, "02");
	auto media = Path("subtitles/script.srt");
	Put(two.root / media, "existing source");
	auto task = index.QueueRegistration(two, {media});
	index.RebuildFiles(two);
	auto renamed = Rename(series, "Season A");
	EXPECT_ANY_THROW(RemoveEpisode(series, two.id));
	EXPECT_EQ(renamed.bytes, Open(series.root).bytes);
	fs::rename(two.root, root / "offline");
	auto updated = RemoveEpisode(renamed, two.id);
	EXPECT_EQ(renamed.revision + 1, updated.revision);
	EXPECT_EQ(renamed.bytes, Bytes(series.root / ".aeg/backups/config" / ("series-r" + std::to_string(renamed.revision) + ".json")));
	auto reopened = Open(series.root);
	ASSERT_EQ(1u, reopened.episodes.size());
	EXPECT_EQ(ten.id, reopened.episodes.front().project_id);
	EXPECT_EQ(updated.bytes, RemoveEpisode(renamed, two.id).bytes);
	EXPECT_FALSE(fs::exists(two.root));
	EXPECT_EQ(two.bytes, Open(root / "offline").bytes);
	EXPECT_EQ("existing source", Bytes(root / "offline" / media));
	Index fresh(database);
	EXPECT_EQ(3u, fresh.List().size());
	EXPECT_EQ(task, fresh.Registrations().at(0).id);
	EXPECT_EQ("queued", fresh.Registrations().at(0).state);
	EXPECT_EQ(media, fresh.Files(two.id).at(0).relative);
	fs::rename(root / "offline", two.root);
	fresh.RebuildFiles(two);
	EXPECT_EQ(1u, InspectSeries(reopened).states.size());
	auto added = fresh.AddEpisode(reopened, Open(two.root), "02");
	ASSERT_EQ(2u, added.episodes.size());
	EXPECT_ANY_THROW(RemoveEpisode(renamed, two.id));
	EXPECT_EQ(added.bytes, Open(series.root).bytes);
}

TEST_F(workbench_storage, trashing_a_project_preserves_its_identity_and_finished_and_pending_task_results) {
	auto database = root / "workbench.sqlite";
	auto project = Create(root, "project", Kind::Project, folders);
	auto other = Create(root, "other", Kind::Project, folders);
	Path finished_file = "subtitles/finished.srt", pending_file = "subtitles/pending.srt";
	Put(project.root / finished_file, "finished subtitle");
	Put(project.root / pending_file, "pending subtitle");
	Put(other.root / "keep.srt", "unrelated subtitle");
	Index index(database);
	index.Visit(project, "dashboard"); index.Visit(other, "dashboard");
	index.RebuildFiles(project); index.RebuildFiles(other);
	index.RecordFile(project, finished_file, FileEvent::Opened);
	auto finished = index.QueueRegistration(project, {finished_file});
	index.RunRegistration(finished);
	project = Open(project.root);
	auto pending = index.QueueRegistration(project, {pending_file});
	Put(project.root / "unindexed.txt", "also part of the folder");
	auto finished_output = index.Outputs(finished).at(0);
	auto pending_output = index.Outputs(pending).at(0);
	auto location = index.RegisteredLocation(project.id);
	auto preview = index.PreviewFolderRemoval(location);
	EXPECT_EQ(project.bytes, preview.project.bytes);
	EXPECT_FALSE(preview.series);
	EXPECT_GE(preview.files, 4);
	EXPECT_EQ(1, preview.tasks);

	auto trash = root / "trash";
	index.RemoveFolder(preview, FolderDisposition::Trash, [&](Path const& path) {
		EXPECT_EQ(project.root, path);
		fs::rename(path, trash);
	});
	EXPECT_FALSE(fs::exists(project.root));
	EXPECT_EQ(project.bytes, Open(trash).bytes);
	EXPECT_EQ("pending subtitle", Bytes(trash / pending_file));
	EXPECT_EQ("also part of the folder", Bytes(trash / "unindexed.txt"));
	Index reopened(database);
	EXPECT_ANY_THROW(reopened.RegisteredLocation(project.id));
	EXPECT_EQ(other.id, reopened.List().at(0).id);
	EXPECT_EQ(other.id, reopened.List(0, 50, LibraryView::Recent).at(0).id);
	EXPECT_TRUE(reopened.Files(project.id).empty());
	EXPECT_TRUE(reopened.Files(project.id, 0, 50, FileView::Recent).empty());
	EXPECT_EQ(0, reopened.Scan(project.id).generation);
	EXPECT_EQ(1u, reopened.Files(other.id).size());
	auto tasks = reopened.Tasks(TaskView::Registrations, 0, 50, project.id);
	ASSERT_EQ(2u, tasks.size());
	for (auto const& task : tasks) {
		EXPECT_EQ(project.id, task.project_id);
		if (task.id == finished) {
			EXPECT_EQ("succeeded", task.state);
			EXPECT_EQ(1, task.registered);
		}
		else {
			EXPECT_EQ(pending, task.id);
			EXPECT_EQ("paused_project", task.state);
			EXPECT_EQ(0, task.registered);
		}
	}
	EXPECT_EQ(finished_output.id, reopened.Outputs(finished).at(0).id);
	EXPECT_EQ("registered", reopened.Outputs(finished).at(0).stage);
	EXPECT_EQ(pending_output.id, reopened.Outputs(pending).at(0).id);
	EXPECT_EQ(pending_output.stage, reopened.Outputs(pending).at(0).stage);
	EXPECT_ANY_THROW(reopened.RunRegistration(pending));
}

TEST_F(workbench_storage, a_failed_trash_leaves_the_episode_intact_and_explicit_permanent_deletion_removes_only_that_episode) {
	auto database = root / "workbench.sqlite";
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto episode = CreateEpisodeProject(series, "episode", folders);
	auto sibling = CreateEpisodeProject(series, "sibling", folders);
	Index index(database);
	series = index.AddEpisode(series, episode, "01");
	series = index.AddEpisode(series, sibling, "02");
	Path subtitle = "subtitles/keep.srt";
	Put(episode.root / subtitle, "episode subtitle");
	Put(sibling.root / subtitle, "sibling subtitle");
	index.RebuildFiles(episode);
	auto task = index.QueueRegistration(episode, {subtitle});
	auto output = index.Outputs(task).at(0);
	auto location = index.RegisteredLocation(episode.id);
	auto preview = index.PreviewFolderRemoval(location);
	ASSERT_TRUE(preview.series);
	EXPECT_EQ(series.bytes, preview.series->bytes);
	EXPECT_EQ(1, preview.tasks);

	int disposal_attempts = 0;
	EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Trash, [&](Path const& path) {
		++disposal_attempts;
		EXPECT_EQ(episode.root, path);
		throw std::runtime_error("Trash is unavailable");
	}));
	EXPECT_EQ(1, disposal_attempts);
	Index reopened(database);
	EXPECT_EQ(location.generation, reopened.RegisteredLocation(episode.id).generation);
	EXPECT_EQ(subtitle, reopened.Files(episode.id).at(0).relative);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	EXPECT_EQ(episode.bytes, Open(episode.root).bytes);
	EXPECT_EQ("episode subtitle", Bytes(episode.root / subtitle));

	preview = reopened.PreviewFolderRemoval(reopened.RegisteredLocation(episode.id));
	EXPECT_ANY_THROW(reopened.RemoveFolder(preview, FolderDisposition::Permanent, [&](Path const& path) {
		EXPECT_FALSE(fs::exists(episode.root));
		EXPECT_EQ(episode.id, Open(path).id);
		throw std::runtime_error("Cannot delete the staged directory");
	}));
	EXPECT_EQ(episode.bytes, Open(episode.root).bytes);
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_TRUE(reopened.UncertainFolderRemovals().empty());

	preview = reopened.PreviewFolderRemoval(reopened.RegisteredLocation(episode.id));
	reopened.RemoveFolder(preview, FolderDisposition::Permanent, [&](Path const& path) {
		EXPECT_EQ(episode.id, Open(path).id);
		EXPECT_EQ("episode subtitle", Bytes(path / subtitle));
		EXPECT_GT(fs::remove_all(path), 0u);
	});
	EXPECT_FALSE(fs::exists(episode.root));
	EXPECT_EQ("sibling subtitle", Bytes(sibling.root / subtitle));
	EXPECT_EQ(sibling.bytes, Open(sibling.root).bytes);
	auto updated = Open(series.root);
	EXPECT_EQ(series.revision + 1, updated.revision);
	ASSERT_EQ(1u, updated.episodes.size());
	EXPECT_EQ(sibling.id, updated.episodes[0].project_id);
	EXPECT_EQ(series.bytes, Bytes(series.root / ".aeg/backups/config" / ("series-r" + std::to_string(series.revision) + ".json")));
	Index fresh(database);
	EXPECT_EQ(2u, fresh.List().size());
	EXPECT_ANY_THROW(fresh.RegisteredLocation(episode.id));
	EXPECT_EQ(series.root, fresh.RegisteredLocation(series.id).root);
	EXPECT_TRUE(fresh.Files(episode.id).empty());
	EXPECT_EQ("paused_project", fresh.Registrations().at(0).state);
	EXPECT_EQ(episode.id, fresh.Registrations().at(0).project_id);
	EXPECT_EQ(task, fresh.Registrations().at(0).id);
	EXPECT_EQ(output.id, fresh.Outputs(task).at(0).id);
}

TEST_F(workbench_storage, physical_removal_rejects_stale_series_project_inventory_and_folder_identity) {
	auto database = root / "workbench.sqlite";
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto project = CreateEpisodeProject(series, "episode", folders);
	Index index(database);
	series = index.AddEpisode(series, project, "01");
	auto location = index.RegisteredLocation(project.id);
	auto preview = index.PreviewFolderRemoval(location);
	auto unexpected = [](Path const&) { ADD_FAILURE() << "Disposer called for a stale preview"; };
	series = Rename(series, "new series revision");
	EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Trash, unexpected));

	preview = index.PreviewFolderRemoval(location);
	project = Rename(project, "new project revision");
	EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Permanent, unexpected));

	preview = index.PreviewFolderRemoval(location);
	Path added = "subtitles/new.srt";
	Put(project.root / added, "added after confirmation");
	EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Trash, unexpected));

	preview = index.PreviewFolderRemoval(location);
	auto original = root / "original";
	fs::rename(project.root, original);
	fs::copy(original, project.root, fs::copy_options::recursive);
	ASSERT_EQ(project.bytes, Open(project.root).bytes);
	EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Permanent, unexpected));

	EXPECT_EQ(project.bytes, Open(original).bytes);
	EXPECT_EQ("added after confirmation", Bytes(project.root / added));
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	EXPECT_EQ(location.generation, index.RegisteredLocation(project.id).generation);
}

TEST_F(workbench_storage, a_trash_move_with_a_lost_acknowledgement_can_be_confirmed_after_restart) {
	auto database = root / "workbench.sqlite";
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto episode = CreateEpisodeProject(series, "episode", folders);
	auto trash = root / "trash";
	Path subtitle = "subtitles/keep.srt";
	Put(episode.root / subtitle, "recoverable subtitle");
	std::string task;
	{
		Index index(database);
		series = index.AddEpisode(series, episode, "01");
		task = index.QueueRegistration(episode, {subtitle});
		auto preview = index.PreviewFolderRemoval(index.RegisteredLocation(episode.id));
		EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Trash, [&](Path const& path) {
			fs::rename(path, trash);
			throw std::runtime_error("Trash did not acknowledge the move");
		}));
	}
	ASSERT_FALSE(fs::exists(episode.root));
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	Index reopened(database);
	auto uncertain = reopened.UncertainFolderRemovals();
	ASSERT_EQ(1u, uncertain.size());
	EXPECT_EQ(episode.id, uncertain[0].id);
	EXPECT_EQ(episode.root, uncertain[0].root);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_ANY_THROW(reopened.RunRegistration(task));
	reopened.ConfirmFolderRemoval(uncertain[0]);
	EXPECT_TRUE(reopened.UncertainFolderRemovals().empty());
	EXPECT_TRUE(Open(series.root).episodes.empty());
	EXPECT_ANY_THROW(reopened.RegisteredLocation(episode.id));
	EXPECT_EQ(episode.id, reopened.Registrations().at(0).project_id);
	EXPECT_EQ("paused_project", reopened.Registrations().at(0).state);
	EXPECT_EQ(task, reopened.Registrations().at(0).id);
	EXPECT_EQ(episode.bytes, Open(trash).bytes);
	EXPECT_EQ("recoverable subtitle", Bytes(trash / subtitle));
}

TEST_F(workbench_storage, recovering_an_interrupted_removal_keeps_a_new_membership_at_the_same_episode_path) {
	auto database = root / "workbench.sqlite";
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto episode = CreateEpisodeProject(series, "episode", folders);
	auto trash = root / "trash";
	{
		Index index(database);
		series = index.AddEpisode(series, episode, "01");
		auto preview = index.PreviewFolderRemoval(index.RegisteredLocation(episode.id));
		EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Trash, [&](Path const& path) {
			fs::rename(path, trash);
			throw std::runtime_error("Trash did not acknowledge the move");
		}));
	}
	// Another installation can update the shared manifest before this one reconciles its journal.
	auto unlinked = RemoveEpisode(series, episode.id);
	fs::rename(trash, episode.root);
	Index other(root / "other/workbench.sqlite");
	auto rejoined = other.AddEpisode(unlinked, Open(episode.root), "01");
	auto offline = root / "offline";
	fs::rename(episode.root, offline);

	Index reopened(database);
	reopened.RecoverInterrupted();
	auto uncertain = reopened.UncertainFolderRemovals();
	ASSERT_EQ(1u, uncertain.size());
	reopened.ConfirmFolderRemoval(uncertain[0]);
	EXPECT_TRUE(reopened.UncertainFolderRemovals().empty());
	EXPECT_ANY_THROW(reopened.RegisteredLocation(episode.id));
	EXPECT_EQ(rejoined.bytes, Open(series.root).bytes);
	EXPECT_EQ(episode.id, Open(offline).id);
}

std::string AssetPath(Manifest const& project, size_t row = 0) {
	auto json = Decode(Open(project.root).bytes);
	auto const& assets = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("assets"));
	return static_cast<json::String const&>(static_cast<json::Object const&>(assets.at(row)).at("path"));
}

TEST_F(workbench_storage, folder_listing_shows_ordinary_entries_and_new_folders_never_replace_one) {
	auto project = Create(root, "list", Kind::Project, folders);
	Put(project.root / "video/a.mkv", "12345");
	Put(project.root / "video/.aegisub-import-x.tmp", "partial");
	fs::create_directories(project.root / "video/inner/.aeg");
	fs::create_directory(project.root / "video/plain");
	std::error_code no_link; // without the right to make links on Windows, the listing is the same
	fs::create_directory_symlink(root, project.root / "video/outside", no_link);
	auto rows = ListDirectory(project, "video");
	ASSERT_EQ(2u, rows.size());
	std::sort(rows.begin(), rows.end(), [](auto const& a, auto const& b) { return a.name < b.name; });
	EXPECT_EQ(Path("a.mkv"), rows[0].name); EXPECT_FALSE(rows[0].directory); EXPECT_EQ(5, rows[0].bytes);
	EXPECT_GT(rows[0].modified, 0);
	EXPECT_EQ(Path("plain"), rows[1].name); EXPECT_TRUE(rows[1].directory);
	auto top = ListDirectory(project, "");
	EXPECT_TRUE(std::none_of(top.begin(), top.end(), [](auto const& row) { return row.name == ".aeg"; }));
	EXPECT_EQ(5u, top.size());
	for (Path bad : {"video/outside", "video/inner", ".aeg", "../list", "video/missing"}) EXPECT_ANY_THROW(ListDirectory(project, bad)) << bad;

	EXPECT_EQ(Path("video/新しい"), CreateFolder(project, "video", "新しい"));
	EXPECT_TRUE(fs::is_directory(project.root / "video/新しい"));
	for (auto bad : {"plain", "a.mkv", ".aeg", "a/b", "CON", "x:y", "", "trailing."}) EXPECT_ANY_THROW(CreateFolder(project, "video", bad)) << bad;
	EXPECT_ANY_THROW(CreateFolder(project, "video/outside", "new"));
	EXPECT_FALSE(fs::exists(root / "new"));
	EXPECT_EQ("12345", Bytes(project.root / "video/a.mkv"));
}

TEST_F(workbench_storage, renaming_carries_registered_assets_template_folders_and_index_rows_along) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "rename", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "sub");
	Put(project.root / "subtitles/notes.txt", "other");
	Put(project.root / "subtitles-old.txt", "sibling");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"subtitles/a.srt"});
	index.RunRegistration(task);
	index.RebuildFiles(project);
	project = Open(project.root);
	ASSERT_TRUE(index.RecordFile(project, "subtitles/a.srt", FileEvent::Opened));

	project = index.RenameEntry(project, "subtitles/a.srt", "第1話.srt");
	EXPECT_FALSE(fs::exists(project.root / "subtitles/a.srt"));
	EXPECT_EQ("sub", Bytes(project.root / "subtitles/第1話.srt"));
	EXPECT_EQ("subtitles/第1話.srt", AssetPath(project));
	EXPECT_EQ(Path("subtitles/第1話.srt"), index.Files(project.id, 0, 1, FileView::Recent).at(0).relative);
	EXPECT_EQ(Path("subtitles/第1話.srt"), index.Outputs(task).at(0).relative);

	project = index.RenameEntry(project, "subtitles", "subs");
	EXPECT_EQ("subs/第1話.srt", AssetPath(project));
	EXPECT_EQ("subs", project.folders.at("subtitles"));
	EXPECT_EQ("video", project.folders.at("video"));
	auto listed = index.Files(project.id, 0, 10);
	std::vector<std::string> paths;
	for (auto const& row : listed) paths.push_back(row.relative.generic_string());
	EXPECT_EQ((std::vector<std::string>{"subs/notes.txt", "subs/第1話.srt", "subtitles-old.txt"}), paths);
	EXPECT_EQ(3, index.Scan(project.id).files);
	auto json = Decode(project.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	auto const& last = static_cast<json::Object const&>(history.back());
	EXPECT_EQ("rename_entry", static_cast<json::String const&>(last.at("operation")));
	EXPECT_EQ("subtitles", static_cast<json::String const&>(last.at("from")));
	EXPECT_EQ("subs", static_cast<json::String const&>(last.at("to")));
	EXPECT_EQ(project.bytes, Index(file).RenameEntry(project, "subs", "subs").bytes);
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	EXPECT_NO_THROW(index.RunRegistration(task));

	auto before = Open(project.root).bytes;
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs/notes.txt", "第1話.srt"));
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs", "video"));
	for (auto bad : {".aeg", "a/b", "../x", "NUL.txt", "", " "}) EXPECT_ANY_THROW(index.RenameEntry(project, "subs/notes.txt", bad)) << bad;
	for (Path bad : {".aeg", ".aeg/project.json", "missing.txt", "", "../rename"}) EXPECT_ANY_THROW(index.RenameEntry(project, bad, "x")) << bad;
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs/第1話.srt", "open.srt", [&](Path const& path) {
		return path == project.root / "subs/第1話.srt";
	}));
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs", "open", [&](Path const& path) { return path == project.root / "subs"; }));
	EXPECT_EQ(before, Open(project.root).bytes);
	EXPECT_EQ("sub", Bytes(project.root / "subs/第1話.srt"));
	EXPECT_EQ("other", Bytes(project.root / "subs/notes.txt"));

	auto pending = index.QueueRegistration(project, {"subs/notes.txt"});
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs/notes.txt", "moved.txt"));
	EXPECT_ANY_THROW(index.RenameEntry(project, "subs", "elsewhere"));
	EXPECT_TRUE(fs::exists(project.root / "subs/notes.txt"));
	index.CancelRegistration(pending);
	project = index.RenameEntry(project, "subs/notes.txt", "moved.txt");
	EXPECT_EQ("other", Bytes(project.root / "subs/moved.txt"));

	fs::create_directories(project.root / "video/nested/.aeg");
	EXPECT_ANY_THROW(index.RenameEntry(project, "video/nested", "other"));
	std::error_code no_link;
	fs::create_symlink(project.root / "subs/moved.txt", project.root / "video/link", no_link);
	if (!no_link) { EXPECT_ANY_THROW(index.RenameEntry(project, "video/link", "other")); }
	EXPECT_TRUE(fs::is_directory(project.root / "video/nested"));
}

TEST_F(workbench_storage, imports_copy_into_a_folder_and_skip_or_number_conflicts_without_replacing) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "import", Kind::Project, folders);
	auto outside = root / "outside";
	fs::create_directories(outside / "batch/deeper");
	Put(outside / "clip.mkv", "new clip");
	Put(outside / "batch/a.srt", "a");
	Put(outside / "batch/deeper/b.srt", "b");
	std::error_code no_link; // Windows lets only some accounts make links: then only the other refusals are checked
	fs::create_symlink(outside / "clip.mkv", outside / "batch/link.mkv", no_link);
	fs::create_directories(outside / "batch/other-project/.aeg");
	Put(project.root / "video/clip.mkv", "existing");
	Index index(file); index.Remember(project); index.RebuildFiles(project);

	auto skipped = ImportEntry(project, outside / "clip.mkv", "video", NameConflict::Skip);
	EXPECT_EQ(EntryResult::Skipped, skipped.outcome);
	EXPECT_EQ("existing", Bytes(project.root / "video/clip.mkv"));
	auto kept = ImportEntry(project, outside / "clip.mkv", "video", NameConflict::KeepBoth);
	ASSERT_EQ(EntryResult::Done, kept.outcome) << kept.error;
	EXPECT_EQ(Path("video/clip (2).mkv"), kept.relative);
	EXPECT_EQ("new clip", Bytes(project.root / "video/clip (2).mkv"));
	EXPECT_EQ("existing", Bytes(project.root / "video/clip.mkv"));
	EXPECT_EQ(Path("video/clip (3).mkv"), ImportEntry(project, outside / "clip.mkv", "video", NameConflict::KeepBoth).relative);
	index.RecordImported(project, kept.files);
	EXPECT_EQ(2, index.Scan(project.id).files);

	auto folder = ImportEntry(project, outside / "batch", "", NameConflict::Skip);
	ASSERT_EQ(EntryResult::Done, folder.outcome) << folder.error;
	EXPECT_EQ(Path("batch"), folder.relative);
	EXPECT_EQ("b", Bytes(project.root / "batch/deeper/b.srt"));
	EXPECT_FALSE(fs::exists(fs::symlink_status(project.root / "batch/link.mkv")));
	EXPECT_FALSE(fs::exists(project.root / "batch/other-project"));
	if (!no_link) { EXPECT_NE(std::string::npos, folder.error.find("link.mkv")); }
	EXPECT_EQ(2u, folder.files.size());
	EXPECT_EQ(Path("batch (2)"), ImportEntry(project, outside / "batch", "", NameConflict::KeepBoth).relative);

	std::stop_source halt; halt.request_stop();
	auto stopped = ImportEntry(project, outside / "batch", "video", NameConflict::Skip, halt.get_token());
	EXPECT_EQ(EntryResult::Failed, stopped.outcome);
	EXPECT_FALSE(fs::exists(project.root / "video/batch"));
	EXPECT_EQ(EntryResult::Failed, ImportEntry(project, project.root / "batch", "batch/deeper", NameConflict::KeepBoth).outcome);
	if (!no_link) { EXPECT_EQ(EntryResult::Failed, ImportEntry(project, outside / "batch/link.mkv", "video", NameConflict::KeepBoth).outcome); }
	EXPECT_EQ(EntryResult::Failed, ImportEntry(project, outside / "batch/other-project", "video", NameConflict::KeepBoth).outcome);
	EXPECT_EQ(EntryResult::Failed, ImportEntry(project, outside / "clip.mkv", ".aeg", NameConflict::KeepBoth).outcome);
	for (auto const& entry : fs::directory_iterator(project.root / "video"))
		EXPECT_FALSE(entry.path().filename().string().starts_with(".aegisub-")) << entry.path();
	EXPECT_EQ("new clip", Bytes(outside / "clip.mkv"));
}

TEST_F(workbench_storage, copies_and_moves_handle_each_conflict_and_carry_registered_assets) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "batch", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "registered");
	Put(project.root / "subtitles/b.srt", "new b");
	Put(project.root / "video/b.srt", "old b");
	Put(project.root / "video/a.srt", "old a");
	fs::create_directories(project.root / "subtitles/draft/inner");
	Put(project.root / "subtitles/draft/inner/c.txt", "c");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"subtitles/a.srt"});
	index.RunRegistration(task);
	index.RebuildFiles(project);
	project = Open(project.root);

	// Copies within the project follow the import rules, and Replace swaps in the new file.
	auto copied = index.CopyEntry(project, "subtitles/b.srt", "video", NameConflict::Skip);
	EXPECT_EQ(EntryResult::Skipped, copied.outcome);
	copied = index.CopyEntry(project, "subtitles/b.srt", "video", NameConflict::Replace);
	ASSERT_EQ(EntryResult::Done, copied.outcome) << copied.error;
	EXPECT_EQ(Path("video/b.srt"), copied.relative);
	EXPECT_EQ("new b", Bytes(project.root / "video/b.srt"));
	EXPECT_EQ("new b", Bytes(project.root / "subtitles/b.srt"));
	copied = index.CopyEntry(project, "subtitles/b.srt", "subtitles", NameConflict::KeepBoth);
	EXPECT_EQ(Path("subtitles/b (2).srt"), copied.relative);
	EXPECT_EQ(EntryResult::Failed, index.CopyEntry(project, "subtitles/b.srt", "subtitles", NameConflict::Replace).outcome);
	copied = index.CopyEntry(project, "subtitles/draft", "video", NameConflict::Skip);
	ASSERT_EQ(EntryResult::Done, copied.outcome) << copied.error;
	EXPECT_EQ("c", Bytes(project.root / "video/draft/inner/c.txt"));
	EXPECT_EQ(EntryResult::Failed, index.CopyEntry(project, "subtitles/draft", "subtitles/draft/inner", NameConflict::Skip).outcome);
	EXPECT_EQ(EntryResult::Failed, index.CopyEntry(project, "video/draft", "video", NameConflict::Replace).outcome);
	EXPECT_EQ(EntryResult::Failed, index.CopyEntry(project, ".aeg", "video", NameConflict::KeepBoth).outcome);
	auto listed = index.Files(project.id, 0, 20);
	auto has = [&](std::string const& path) {
		return std::any_of(listed.begin(), listed.end(), [&](FileEntry const& row) { return row.relative.generic_string() == path; });
	};
	EXPECT_TRUE(has("subtitles/b (2).srt"));
	EXPECT_TRUE(has("video/draft/inner/c.txt"));

	// A registered asset is never replaced, by a copy or by a move.
	auto before = Open(project.root).bytes;
	EXPECT_EQ(EntryResult::Failed, index.CopyEntry(project, "video/a.srt", "subtitles", NameConflict::Replace).outcome);
	EXPECT_ANY_THROW(index.MoveEntry(project, "video/a.srt", "subtitles", NameConflict::Replace));
	EXPECT_EQ("registered", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_EQ(before, Open(project.root).bytes);

	// Moving the registered asset carries its record, the index rows and the registered output along.
	auto skipped = index.MoveEntry(project, "subtitles/a.srt", "video", NameConflict::Skip);
	EXPECT_FALSE(skipped.moved);
	auto moved = index.MoveEntry(project, "subtitles/a.srt", "video", NameConflict::KeepBoth);
	ASSERT_TRUE(moved.moved);
	project = moved.project;
	EXPECT_EQ(Path("video/a (2).srt"), *moved.moved);
	EXPECT_EQ("registered", Bytes(project.root / "video/a (2).srt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/a.srt"));
	EXPECT_EQ("video/a (2).srt", AssetPath(project));
	EXPECT_EQ(Path("video/a (2).srt"), index.Outputs(task).at(0).relative);
	auto json = Decode(project.bytes);
	auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
	EXPECT_EQ("move_entry", static_cast<json::String const&>(static_cast<json::Object const&>(history.back()).at("operation")));

	// Replace by a move sets the old file aside and leaves no working files behind.
	moved = index.MoveEntry(project, "subtitles/b.srt", "video", NameConflict::Replace);
	project = moved.project;
	EXPECT_EQ("new b", Bytes(project.root / "video/b.srt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/b.srt"));
	EXPECT_EQ(project.root / "video/a (2).srt", ResolveProjectFile(project, "video/a (2).srt"));
	for (auto const& entry : fs::directory_iterator(project.root / "video"))
		EXPECT_FALSE(entry.path().filename().string().starts_with(".aegisub-")) << entry.path();

	// A folder moves with its template role, never into itself, and the same folder leaves it unchanged.
	moved = index.MoveEntry(project, "subtitles", "translations", NameConflict::Skip);
	project = moved.project;
	EXPECT_EQ("translations/subtitles", project.folders.at("subtitles"));
	EXPECT_EQ("c", Bytes(project.root / "translations/subtitles/draft/inner/c.txt"));
	EXPECT_ANY_THROW(index.MoveEntry(project, "translations", "translations/subtitles/draft", NameConflict::Skip));
	fs::create_directories(project.root / "translations/subtitles/draft/other/.aeg");
	EXPECT_ANY_THROW(index.MoveEntry(project, "translations/subtitles", "audio", NameConflict::Skip));
	EXPECT_ANY_THROW(index.RenameEntry(project, "translations/subtitles", "renamed"));
	EXPECT_ANY_THROW(index.RemoveEntry(project, "translations/subtitles", EntryRemoval::Permanent));
	EXPECT_TRUE(fs::is_directory(project.root / "translations/subtitles/draft/other/.aeg"));
	fs::remove_all(project.root / "translations/subtitles/draft/other");
	EXPECT_EQ(Path("translations/subtitles"), *index.MoveEntry(project, "translations/subtitles", "translations", NameConflict::Skip).moved);
	EXPECT_ANY_THROW(index.MoveEntry(project, "video/b.srt", "audio", NameConflict::Skip, [&](Path const& path) {
		return path == project.root / "video/b.srt";
	}));
	EXPECT_EQ("new b", Bytes(project.root / "video/b.srt"));
	auto pending = index.QueueRegistration(project, {"video/b.srt"});
	EXPECT_ANY_THROW(index.MoveEntry(project, "video/b.srt", "audio", NameConflict::Skip));
	index.CancelRegistration(pending);
	EXPECT_NO_THROW(index.MoveEntry(project, "video/b.srt", "audio", NameConflict::Skip));
}

TEST_F(workbench_storage, removing_files_unregisters_trashes_or_deletes_and_later_scans_do_not_register_them_again) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "remove", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "subtitles/b.srt", "b");
	Put(project.root / "video/clip.mkv", "clip");
	Put(project.root / "video/keep.mkv", "keep");
	{
		Index index(file); index.Remember(project);
		auto task = index.QueueRegistration(project, {"subtitles/a.srt", "subtitles/b.srt", "video/clip.mkv"});
		index.RunRegistration(task);
		index.RebuildFiles(project);
		project = Open(project.root);
		EXPECT_EQ(3u, CountAssets(project, ""));
		EXPECT_EQ(2u, CountAssets(project, "subtitles"));
		ASSERT_TRUE(index.RecordFile(project, "video/clip.mkv", FileEvent::Opened));

		// Unregistering a folder keeps every file and forgets only the asset records.
		auto outcome = index.RemoveEntry(project, "subtitles", EntryRemoval::Unregister);
		project = outcome.project;
		EXPECT_EQ(2u, outcome.assets.size());
		EXPECT_FALSE(outcome.removed);
		EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
		EXPECT_EQ(1u, CountAssets(project, ""));
		EXPECT_EQ(4, index.Scan(project.id).files);
		auto nothing = index.RemoveEntry(project, "video/keep.mkv", EntryRemoval::Unregister);
		EXPECT_TRUE(nothing.assets.empty());
		EXPECT_EQ(project.bytes, nothing.project.bytes);

		// A failed Trash leaves the file and its record; it is never turned into a permanent deletion.
		auto before = project.bytes;
		EXPECT_ANY_THROW(index.RemoveEntry(project, "video/clip.mkv", EntryRemoval::Trash, [](Path const&) {
			throw std::runtime_error("Trash is unavailable");
		}));
		EXPECT_ANY_THROW(index.RemoveEntry(project, "video/clip.mkv", EntryRemoval::Trash));
		EXPECT_EQ("clip", Bytes(project.root / "video/clip.mkv"));
		EXPECT_EQ(before, Open(project.root).bytes);
		EXPECT_ANY_THROW(index.RemoveEntry(project, "video/clip.mkv", EntryRemoval::Permanent, {}, [&](Path const& path) {
			return path == project.root / "video/clip.mkv";
		}));
		EXPECT_EQ("clip", Bytes(project.root / "video/clip.mkv"));

		// Trash hands the path over, then the record and the index rows of the removed file go.
		Path trashed;
		auto trash = index.RemoveEntry(project, "video/clip.mkv", EntryRemoval::Trash, [&](Path const& path) {
			trashed = path;
			fs::rename(path, root / "trashed.mkv");
		});
		project = trash.project;
		EXPECT_TRUE(trash.removed);
		EXPECT_EQ(project.root / "video/clip.mkv", trashed);
		EXPECT_EQ(0u, CountAssets(project, ""));
		EXPECT_TRUE(index.Files(project.id, 0, 10, FileView::Recent).empty());
		EXPECT_EQ(3, index.Scan(project.id).files);
		auto json = Decode(project.bytes);
		auto const& history = static_cast<json::Array const&>(static_cast<json::Object const&>(json).at("history"));
		EXPECT_EQ("trash_entry", static_cast<json::String const&>(static_cast<json::Object const&>(history.back()).at("operation")));

		project = index.RemoveEntry(project, "subtitles/b.srt", EntryRemoval::Permanent).project;
		EXPECT_FALSE(fs::exists(project.root / "subtitles/b.srt"));
		EXPECT_EQ(2, index.Scan(project.id).files);
		for (auto const& out : index.Outputs(task)) EXPECT_EQ("released", out.stage) << out.relative;
		EXPECT_EQ("succeeded", index.Registrations().at(0).state);
	}

	// Neither a rescan, a restart check nor running the old task again brings the records back.
	Index reopened(file);
	reopened.RecoverInterrupted();
	reopened.RebuildFiles(project);
	reopened.RunRegistration(reopened.Registrations().at(0).id);
	project = Open(project.root);
	EXPECT_EQ(0u, CountAssets(project, ""));
	EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
	auto listed = reopened.Files(project.id, 0, 10);
	ASSERT_EQ(2u, listed.size());
	EXPECT_EQ(Path("subtitles/a.srt"), listed.at(0).relative);
	// The user can still choose to register the file again.
	auto again = reopened.QueueRegistration(project, {"subtitles/a.srt"});
	reopened.RunRegistration(again);
	EXPECT_EQ(1u, CountAssets(Open(project.root), "subtitles/a.srt"));
}

// Clears the test hooks of file operations when a test ends.
TEST_F(workbench_storage, undo_reverses_renames_and_moves_only_while_the_entry_and_its_old_place_are_unchanged) {
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "undo", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "video/clip.mkv", "clip");
	Index index(file); index.Remember(project);
	index.RunRegistration(index.QueueRegistration(project, {"subtitles/a.srt"}));
	index.RebuildFiles(project);
	project = Open(project.root);

	project = index.RenameEntry(project, "subtitles/a.srt", "b.srt");
	auto history = FileHistory(project);
	ASSERT_FALSE(history.empty());
	auto renamed = history.front();
	EXPECT_EQ("rename_entry", renamed.operation);
	EXPECT_EQ(Path("subtitles/a.srt"), renamed.from);
	EXPECT_EQ(Path("subtitles/b.srt"), renamed.to);
	EXPECT_EQ("", renamed.blocked);

	// A file that later takes the old name blocks the undo and stays.
	Put(project.root / "subtitles/a.srt", "new");
	EXPECT_NE("", FileHistory(project).front().blocked);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, renamed.event_id));
	EXPECT_EQ("new", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_EQ("a", Bytes(project.root / "subtitles/b.srt"));
	fs::remove(project.root / "subtitles/a.srt");

	auto undone = index.UndoFileOperation(project, renamed.event_id);
	project = undone.project;
	EXPECT_FALSE(undone.restored);
	EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/b.srt"));
	EXPECT_EQ(1u, CountAssets(project, "subtitles/a.srt"));
	EXPECT_EQ(1u, index.Files(project.id, 0, 10, FileView::All, FileOrder::Default, false, "a.srt").size());
	history = FileHistory(project);
	EXPECT_EQ("undo_rename", history.at(0).operation);
	EXPECT_NE("", history.at(0).blocked);
	EXPECT_TRUE(history.at(1).undone);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, renamed.event_id));

	// A move is undone only while the moved file itself is still there.
	project = index.MoveEntry(project, "video/clip.mkv", "subtitles", NameConflict::Skip).project;
	auto moved = FileHistory(project).front();
	EXPECT_EQ("move_entry", moved.operation);
	fs::rename(project.root / "subtitles/clip.mkv", root / "kept.mkv");
	Put(project.root / "subtitles/clip.mkv", "other");
	EXPECT_NE("", FileHistory(project).front().blocked);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, moved.event_id));
	fs::remove(project.root / "subtitles/clip.mkv");
	fs::rename(root / "kept.mkv", project.root / "subtitles/clip.mkv");
	EXPECT_EQ("", FileHistory(project).front().blocked);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, moved.event_id, [&](Path const& path) {
		return path == project.root / "subtitles/clip.mkv";
	}));
	project = index.UndoFileOperation(project, moved.event_id).project;
	EXPECT_EQ("clip", Bytes(project.root / "video/clip.mkv"));
	EXPECT_EQ("undo_move", HistoryOperation(project));

	// Replacing moves, removed registrations and permanent deletion are not undone.
	Put(project.root / "video/r.txt", "new r");
	Put(project.root / "subtitles/r.txt", "old r");
	project = index.MoveEntry(project, "video/r.txt", "subtitles", NameConflict::Replace).project;
	EXPECT_NE("", FileHistory(project).front().blocked);
	project = index.RemoveEntry(project, "subtitles/a.srt", EntryRemoval::Unregister).project;
	EXPECT_EQ("Register the files again to bring the records back.", FileHistory(project).front().blocked);
	project = index.RemoveEntry(project, "subtitles/r.txt", EntryRemoval::Permanent).project;
	EXPECT_EQ("Permanent deletion cannot be undone.", FileHistory(project).front().blocked);
	EXPECT_EQ(5u, FileHistory(project, 5).size());
}

#if !defined(_WIN32) && !defined(__APPLE__)
// A freedesktop.org trash under XDG_DATA_HOME, filled the way the system fills it.
class FakeTrash {
	Path home;
	std::optional<std::string> previous;
public:
	explicit FakeTrash(Path const& directory) : home(directory) {
		fs::create_directories(home / "Trash/files");
		fs::create_directories(home / "Trash/info");
		if (auto value = std::getenv("XDG_DATA_HOME")) previous = value;
		setenv("XDG_DATA_HOME", home.c_str(), 1);
	}
	~FakeTrash() {
		if (previous) setenv("XDG_DATA_HOME", previous->c_str(), 1);
		else unsetenv("XDG_DATA_HOME");
	}
	Path Files() const { return home / "Trash/files"; }
	Path Info() const { return home / "Trash/info"; }
	void operator()(Path const& path) const {
		std::string encoded;
		for (unsigned char c : path.string()) {
			if (std::isalnum(c) || std::strchr("/-_.~", c)) encoded += static_cast<char>(c);
			else { char hex[4]; std::snprintf(hex, sizeof hex, "%%%02X", c); encoded += hex; }
		}
		auto name = path.filename().string();
		fs::rename(path, Files() / name);
		Put(Info() / (name + ".trashinfo"), "[Trash Info]\nPath=" + encoded + "\nDeletionDate=2026-11-30T10:00:00\n");
	}
};

TEST_F(workbench_storage, a_trashed_folder_comes_back_with_its_asset_records_while_it_is_still_in_the_trash) {
	auto file = root / "workbench.sqlite";
	FakeTrash trash(root / "data");
	auto project = Create(root, "restore", Kind::Project, folders);
	Put(project.root / "video/my clip.mkv", "clip");
	Index index(file); index.Remember(project);
	auto task = index.QueueRegistration(project, {"video/my clip.mkv"});
	index.RunRegistration(task);
	index.RebuildFiles(project);
	project = Open(project.root);

	project = index.RemoveEntry(project, "video", EntryRemoval::Trash, std::ref(trash)).project;
	EXPECT_EQ(0u, CountAssets(project, ""));
	EXPECT_EQ("released", index.Outputs(task).at(0).stage);
	auto trashed = FileHistory(project).front();
	EXPECT_EQ("trash_entry", trashed.operation);
	EXPECT_EQ(Path("video"), trashed.from);
	EXPECT_EQ(1u, trashed.assets);
	EXPECT_EQ("", trashed.blocked);

	// A new folder at the old place blocks the restore and is left alone.
	fs::create_directory(project.root / "video");
	EXPECT_NE("", FileHistory(project).front().blocked);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, trashed.event_id));
	fs::remove(project.root / "video");

	auto restored = index.UndoFileOperation(project, trashed.event_id);
	project = restored.project;
	EXPECT_TRUE(restored.restored);
	EXPECT_EQ("clip", Bytes(project.root / "video/my clip.mkv"));
	EXPECT_FALSE(fs::exists(trash.Info() / "video.trashinfo"));
	EXPECT_EQ(1u, CountAssets(project, "video/my clip.mkv"));
	EXPECT_EQ("registered", index.Outputs(task).at(0).stage);
	EXPECT_EQ(1u, index.Files(project.id, 0, 10, FileView::Video).size());
	EXPECT_EQ("restore_entry", HistoryOperation(project));
	EXPECT_TRUE(FileHistory(project).at(1).undone);
	// A later check keeps the record that came back.
	index.RunRegistration(task);
	EXPECT_EQ(1u, CountAssets(Open(project.root), ""));

	// Once the trash is emptied there is nothing to restore, and nothing else is touched.
	project = index.RemoveEntry(project, "video/my clip.mkv", EntryRemoval::Trash, std::ref(trash)).project;
	fs::remove_all(trash.Files() / "my clip.mkv");
	EXPECT_EQ("It is no longer in the system Trash.", FileHistory(project).front().blocked);
	EXPECT_ANY_THROW(index.UndoFileOperation(project, FileHistory(project).front().event_id));
}
#endif

TEST_F(workbench_storage, a_move_to_another_volume_verifies_the_copy_and_leaves_what_changed_at_the_old_place) {
	FileHooks hooks;
	hooks.hooks.same_volume = [](Path const&, Path const&) { return false; };
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "across", Kind::Project, folders);
	Put(project.root / "video/a.mkv", "a");
	fs::create_directory(project.root / "video/inner");
	Put(project.root / "video/inner/b.mkv", "b");
	Index index(file); index.Remember(project);
	index.RunRegistration(index.QueueRegistration(project, {"video/a.mkv"}));
	index.RebuildFiles(project);
	project = Open(project.root);

	auto outcome = index.MoveEntry(project, "video", "subtitles", NameConflict::Skip);
	project = outcome.project;
	ASSERT_TRUE(outcome.moved);
	EXPECT_EQ(Path("subtitles/video"), *outcome.moved);
	EXPECT_TRUE(outcome.left.empty());
	EXPECT_FALSE(fs::exists(project.root / "video"));
	EXPECT_EQ("b", Bytes(project.root / "subtitles/video/inner/b.mkv"));
	EXPECT_EQ(1u, CountAssets(project, "subtitles/video/a.mkv"));
	EXPECT_EQ(2u, index.Files(project.id, 0, 10, FileView::All, FileOrder::Default, false, "subtitles/video").size());
	EXPECT_EQ("A move between volumes cannot be undone. Move it back instead.", FileHistory(project).front().blocked);
	EXPECT_FALSE(fs::exists(project.root / ".aeg/pending") && !fs::is_empty(project.root / ".aeg/pending"));

	Put(project.root / "subtitles/x.txt", "new x");
	Put(project.root / "x.txt", "old x");
	EXPECT_ANY_THROW(index.MoveEntry(project, "subtitles/x.txt", "", NameConflict::Replace));
	EXPECT_EQ("old x", Bytes(project.root / "x.txt"));
	auto single = index.MoveEntry(project, "subtitles/x.txt", "", NameConflict::KeepBoth);
	project = single.project;
	ASSERT_TRUE(single.moved);
	EXPECT_EQ(Path("x (2).txt"), *single.moved);
	EXPECT_EQ("new x", Bytes(project.root / "x (2).txt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/x.txt"));

	// A file written after the copy and a file added during it stay where they were.
	hooks.hooks.step = [&](std::string_view step) {
		if (step == "across:copied") Put(project.root / "subtitles/video/added.txt", "added");
		if (step == "across:committed") Put(project.root / "subtitles/video/inner/b.mkv", "changed b");
	};
	outcome = index.MoveEntry(project, "subtitles/video", "", NameConflict::Skip);
	project = outcome.project;
	EXPECT_EQ((std::vector<Path>{"subtitles/video/added.txt", "subtitles/video/inner/b.mkv"}), [&] {
		auto left = outcome.left; std::sort(left.begin(), left.end()); return left;
	}());
	EXPECT_EQ("a", Bytes(project.root / "video/a.mkv"));
	EXPECT_EQ("b", Bytes(project.root / "video/inner/b.mkv"));
	EXPECT_EQ("changed b", Bytes(project.root / "subtitles/video/inner/b.mkv"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/video/a.mkv"));
	EXPECT_EQ(1u, CountAssets(project, "video/a.mkv"));
}

#ifndef _WIN32
// Runs a store operation in a child process that ends at the named step, as a crash would.
template<class Action> void InterruptAt(char const* step, Action action) {
	auto child = fork();
	ASSERT_GE(child, 0);
	if (!child) {
		detail::file_operation_hooks.step = [step](std::string_view current) { if (current == step) _exit(0); };
		try { action(); } catch (...) {}
		_exit(1);
	}
	int status = 0;
	ASSERT_EQ(child, waitpid(child, &status, 0));
	ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << step;
}

TEST_F(workbench_storage, interrupted_moves_finish_roll_back_or_wait_for_a_check_from_their_checkpoint) {
	FileHooks hooks;
	auto file = root / "workbench.sqlite";
	auto project = Create(root, "interrupted", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "video/clip.mkv", "clip");
	Index index(file); index.Remember(project);
	index.RunRegistration(index.QueueRegistration(project, {"subtitles/a.srt"}));
	index.RebuildFiles(project);
	project = Open(project.root);

	// Renamed on disk but not yet recorded: the record catches up and the rename can still be undone.
	InterruptAt("relocate:moved", [&] { RenameEntry(project, "subtitles/a.srt", "c.srt"); });
	EXPECT_TRUE(fs::exists(project.root / "subtitles/c.srt"));
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	auto steps = index.ResumeFileOperations(project);
	ASSERT_EQ(1u, steps.size());
	EXPECT_EQ(InterruptedOperation::Finished, steps[0].state);
	project = Open(project.root);
	EXPECT_EQ(1u, CountAssets(project, "subtitles/c.srt"));
	EXPECT_EQ("rename_entry", HistoryOperation(project));
	EXPECT_EQ("", FileHistory(project).front().blocked);
	EXPECT_EQ(1u, index.Files(project.id, 0, 10, FileView::All, FileOrder::Default, false, "c.srt").size());
	EXPECT_TRUE(index.ResumeFileOperations(project).empty());

	// Moved elsewhere by hand before the restart: nothing is guessed until the user has checked.
	InterruptAt("relocate:moved", [&] { RenameEntry(project, "subtitles/c.srt", "d.srt"); });
	fs::rename(project.root / "subtitles/d.srt", project.root / "subtitles/e.srt");
	steps = index.ResumeFileOperations(project);
	ASSERT_EQ(1u, steps.size());
	EXPECT_EQ(InterruptedOperation::NeedsCheck, steps[0].state);
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	EXPECT_EQ(1u, index.ResumeFileOperations(project).size());
	index.DismissFileOperation(project, steps[0].id);
	EXPECT_TRUE(index.ResumeFileOperations(project).empty());
	fs::rename(project.root / "subtitles/e.srt", project.root / "subtitles/c.srt");

	// Between volumes: a copy that was never recorded goes, and a recorded one finishes its cleanup.
	hooks.hooks.same_volume = [](Path const&, Path const&) { return false; };
	InterruptAt("across:copied", [&] { MoveEntry(project, "video", "subtitles", NameConflict::Skip); });
	EXPECT_FALSE(fs::is_empty(project.root / "subtitles"));
	steps = index.ResumeFileOperations(project);
	ASSERT_EQ(1u, steps.size());
	EXPECT_EQ(InterruptedOperation::RolledBack, steps[0].state);
	EXPECT_EQ("clip", Bytes(project.root / "video/clip.mkv"));
	EXPECT_EQ((std::vector<Path>{"c.srt"}), [&] {
		std::vector<Path> names;
		for (auto const& entry : fs::directory_iterator(project.root / "subtitles")) names.push_back(Path(entry.path()).filename());
		return names;
	}());
	EXPECT_EQ(project.bytes, Open(project.root).bytes);

	InterruptAt("across:committed", [&] { MoveEntry(project, "video", "subtitles", NameConflict::Skip); });
	EXPECT_TRUE(fs::exists(project.root / "video/clip.mkv"));
	EXPECT_TRUE(fs::exists(project.root / "subtitles/video/clip.mkv"));
	steps = index.ResumeFileOperations(project);
	ASSERT_EQ(1u, steps.size());
	EXPECT_EQ(InterruptedOperation::Finished, steps[0].state);
	EXPECT_TRUE(steps[0].left.empty());
	EXPECT_FALSE(fs::exists(project.root / "video"));
	EXPECT_EQ("clip", Bytes(project.root / "subtitles/video/clip.mkv"));
}
#endif

class workbench_home : public workbench_storage {
protected:
	agi::Path paths;
	agi::Path *old_path = nullptr;
	agi::Options *old_options = nullptr;
	bool workbench_was_enabled = false;
	std::unique_ptr<agi::Options> options;
	std::unique_ptr<Automation4::AutoloadScriptManager> scripts;
	std::vector<wxWeakRef<FrameMain>> frames;
	void SetUp() override {
		workbench_storage::SetUp();
		for (auto token : {"?user", "?cache", "?state", "?data"}) paths.SetToken(token, root);
		old_path = config::path;
		old_options = config::opt;
		workbench_was_enabled = OPT_GET("Workbench/Enabled")->GetBool();
		config::path = &paths;
		scripts = std::make_unique<Automation4::AutoloadScriptManager>("?user/no-scripts");
		config::global_scripts = scripts.get();
	}
	FrameMain *Launch() {
		OPT_SET("Workbench/Enabled")->SetBool(true);
		auto frame = wxGetApp().NewWorkbenchContext().frame;
		frames.emplace_back(frame);
		return frame;
	}
	void TearDown() override {
		// Downloads a failed test left running end before their windows go.
		WorkbenchDownloadQueue::ShutdownAll();
		for (auto& frame : frames) if (frame && !frame->IsClosing()) frame->Destroy();
		wxTheApp->ProcessPendingEvents();
		wxTheApp->ProcessIdle();
		old_options->Get("Workbench/Enabled")->SetBool(workbench_was_enabled);
		config::global_scripts = nullptr;
		scripts.reset();
		config::opt = old_options;
		options.reset();
		config::path = old_path;
	}
    void Click(wxWindow* owner, char const* name) {
        auto send=[](wxWindow* button) { wxCommandEvent e(wxEVT_BUTTON,button->GetId());e.SetEventObject(button);return button->ProcessWindowEvent(e); };
        std::string key(name);
        if(key=="workbench-files") {
            Click(owner,"workbench-dashboard");auto active=dynamic_cast<FrameMain*>(owner)?Activity(static_cast<FrameMain*>(owner)):owner;auto book=dynamic_cast<workbench::ui::Book*>(active->FindWindow("workbench-project-pages"));ASSERT_NE(nullptr,book);book->SetSelection(1);return;
        }
        if(key=="workbench-episodes") { Click(owner,"workbench-nav-series");return; }
        auto button=owner->FindWindow(name);
        std::map<std::string,wxString> project_actions{{"workbench-rename","Rename Project or Series"},{"workbench-edit-metadata","Project Details"},{"workbench-choose-cover","Choose Cover…"},{"workbench-move-folder","Move Folder…"},{"workbench-backup","Back Up…"},{"workbench-remove-project","Remove…"}};
        std::map<std::string,wxString> tool_actions{{"workbench-nav-accounts","Accounts"},{"workbench-template-library","Choose Template Library Folder"},{"workbench-nav-restore","Restore Backup…"},{"workbench-nav-library-backups","Library Backups"},{"workbench-register-folder","Register Existing Folder"}};
        wxString label;
        if(!button && project_actions.contains(key)) {label=project_actions.at(key);auto anchor=owner->FindWindow("workbench-project-management");ASSERT_NE(nullptr,anchor);send(anchor);}
        if(!button && tool_actions.contains(key)) {label=tool_actions.at(key);auto anchor=owner->FindWindow(key=="workbench-register-folder"?"workbench-create-project":"workbench-tools-section");ASSERT_NE(nullptr,anchor);send(anchor);}
        if(button && key=="workbench-create-project") {send(button);label="New Project";button=nullptr;}
        if(!label.empty()) {auto popup=wxWindow::FindWindowByName("workbench-flyout");ASSERT_NE(nullptr,popup);button=wxWindow::FindWindowByLabel(label,popup);}
        ASSERT_NE(nullptr,button)<<name;ASSERT_TRUE(button->IsEnabled())<<name;ASSERT_TRUE(send(button));wxTheApp->ProcessPendingEvents();
    }

	wxWindow* Activity(FrameMain* frame) {
        auto content=frame->FindWindow("workbench-content");for(auto child:content->GetChildren())if(child->GetName()=="workbench-activity"&&child->IsShown()&&!child->IsBeingDeleted())return child;return nullptr;
    }
    void SelectItem(workbench::ui::List* list,int row) {
        SelectRows(list,{row});wxCommandEvent event(wxEVT_LISTBOX,list->GetId());event.SetEventObject(list);event.SetInt(row);list->ProcessWindowEvent(event);
    }

	void SelectItem(wxListBox* list, int row) {
		list->SetSelection(row);
		wxCommandEvent event(wxEVT_LISTBOX, list->GetId());
		event.SetEventObject(list);
		event.SetInt(row);
		ASSERT_TRUE(list->ProcessWindowEvent(event));
	}
	template<class List> void SelectRows(List* list, std::vector<long> const& rows) {
		for (long i = list->GetFirstSelected(); i != -1; i = list->GetNextSelected(i)) list->Select(i, false);
		for (auto row : rows) {
			list->Select(row); list->Focus(row);
			wxListEvent event(wxEVT_LIST_ITEM_SELECTED, list->GetId());
			event.SetEventObject(list);
			event.m_itemIndex = row;
			list->ProcessWindowEvent(event);
		}
	}
	void SelectItem(wxListView* list, long row) { SelectRows(list, {row}); }
    void SelectItem(workbench::ui::List* list,long row) { SelectRows(list,{row}); }
	void ChooseView(wxWindow* page, int view) {
		auto choice = dynamic_cast<workbench::ui::Choice*>(page->FindWindow("workbench-file-view"));
		ASSERT_NE(nullptr, choice);
		choice->SetSelection(view);
		wxCommandEvent event(wxEVT_CHOICE, choice->GetId());
		event.SetEventObject(choice); event.SetInt(view);
		ASSERT_TRUE(choice->ProcessWindowEvent(event));
	}
	template<class List> std::vector<wxString> Names(List* list) {
		std::vector<wxString> names;
		for (long i = 0; i < list->GetItemCount(); ++i) names.push_back(list->GetItemText(i, 0));
		return names;
	}
	template<class Check> bool WaitFor(Check ready) {
		auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
		while (!ready() && std::chrono::steady_clock::now() < end) {
			wxYield();
			wxMilliSleep(10);
		}
		if (ready()) return true;
		// What the windows said when it timed out, to tell a failure shown in a status line from one that never ended.
		std::function<void(wxWindow*)> say = [&](wxWindow* window) {
			if (window->IsShown() && window->GetName().Contains("status"))
				if (auto text = dynamic_cast<wxStaticText*>(window); text && !text->GetLabelText().empty())
					std::cerr << "  " << window->GetName().utf8_string() << ": " << text->GetLabelText().utf8_string() << "\n";
			for (auto child : window->GetChildren()) say(child);
		};
		std::cerr << "Timed out; status lines:\n";
		for (auto window : wxTopLevelWindows) say(window);
		return false;
	}
};

struct InputDialogs : wxModalDialogHook {
	Path directory;
	Path file; // for file pickers, when it differs from the directory
	wxString name;
	int answer = wxID_OK;
	int directory_count = 0, name_count = 0;
	int conflict_answer = wxID_NO;
	std::vector<wxString> removal_dialogs, conflicts, reports;
	wxString removal_details;
	// The removal choice dialog: the option to pick (empty keeps the preselected one, "cancel" cancels), whether to
	// make it the default, and what each opening offered.
	std::string removal_choice;
	bool remember_choice = false;
	std::vector<std::string> preselected;
	std::vector<std::vector<std::string>> offered;
	// The file history dialog, driven by the test, and the answer to each Undo confirmation.
	std::function<int(wxDialog*)> history;
	// The search dialog, driven by the test.
	std::function<int(wxDialog*)> search;
	// The answer to the questions about a moved folder or a copy, and what each asked.
	int placement_answer = wxID_CANCEL;
	std::vector<wxString> placements;
	// The answer to the Move Folder confirmation, and what each said.
	int move_answer = wxID_CANCEL;
	std::vector<wxString> moves;
	int undo_answer = wxID_YES;
	std::vector<wxString> undo_questions;
	// The accounts page and the browser choice, driven by the test; the item picked in each single choice; the answer
	// to the Q07 question, whether to tick "do not ask again", and each question and failure shown.
	std::function<int(wxDialog*)> accounts, browser_source, download_new;
	std::vector<int> single_choices;
	int consent_answer = wxID_YES;
	bool consent_remember = false;
	std::vector<wxString> consents, browser_failures;
	std::function<void(wxArrayInt&)> multi_choice;
	// The backup options and library backups dialogs, driven by the test; the answers to the restore questions.
	std::function<int(wxDialog*)> backup_options, library_backups;
	int restore_answer = wxID_CANCEL, library_restore_answer = wxID_YES;
	std::vector<wxString> restores;
	InputDialogs() { Register(); }
	int Enter(wxDialog *dialog) override {
		if (dialog->GetName() == "workbench-backup" && backup_options) return backup_options(dialog);
		if (dialog->GetName() == "workbench-library-backups" && library_backups) return library_backups(dialog);
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog);
		    message && (message->GetCaption() == "Restore Backup" || message->GetCaption() == "Restore Library")) {
			restores.push_back(message->GetMessage() + "\n" + message->GetExtendedMessage());
			return message->GetCaption() == "Restore Library" ? library_restore_answer : restore_answer;
		}
		if (dialog->GetName() == "workbench-accounts" && accounts) return accounts(dialog);
		if (dialog->GetName() == "workbench-browser-source" && browser_source) return browser_source(dialog);
		if (dialog->GetName() == "workbench-download-new" && download_new) return download_new(dialog);
		if (auto ask = dynamic_cast<wxRichMessageDialog*>(dialog); ask && ask->GetCaption() == "Read Browser Cookies") {
			consents.push_back(ask->GetMessage() + "\n" + ask->GetExtendedMessage());
			ask->ShowCheckBox(ask->GetCheckBoxText(), consent_remember);
			return consent_answer;
		}
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog); message && message->GetCaption() == "Read Browser Cookies") {
			browser_failures.push_back(message->GetMessage() + "\n" + message->GetExtendedMessage());
			return wxID_OK;
		}
		if (auto choose = dynamic_cast<workbench::ui::SingleChoiceDialog*>(dialog); choose && !dynamic_cast<workbench::ui::MultiChoiceDialog*>(dialog)) {
			if (single_choices.empty()) return wxID_CANCEL;
			choose->SetSelection(single_choices.front());
			single_choices.erase(single_choices.begin());
			return wxID_OK;
		}
		if (auto choose = dynamic_cast<workbench::ui::MultiChoiceDialog*>(dialog)) {
			wxArrayInt picked;
			if (multi_choice) multi_choice(picked);
			choose->SetSelections(picked);
			choose->TransferDataFromWindow(); // what pressing OK does
			return wxID_OK;
		}
		if (dialog->GetName() == "workbench-file-history" && history) return history(dialog);
		if (dialog->GetName() == "workbench-search" && search) return search(dialog);
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog);
		    message && (message->GetCaption() == "Folder Moved" || message->GetCaption() == "Same ID in Two Folders")) {
			placements.push_back(message->GetCaption() + ": " + message->GetMessage());
			return placement_answer;
		}
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog); message && message->GetCaption() == "Move Folder") {
			moves.push_back(message->GetMessage() + "\n" + message->GetExtendedMessage());
			return move_answer;
		}
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog); message && message->GetCaption() == "Undo") {
			undo_questions.push_back(message->GetMessage());
			return undo_answer;
		}
		if (dialog->GetName() == "workbench-removal-choice") {
			std::vector<std::string> enabled;
			std::string initial;
			for (auto child : dialog->GetChildren()) {
				auto radio = dynamic_cast<workbench::ui::RadioButton*>(child);
				if (!radio) continue;
				auto value = from_wx(radio->GetName()).substr(strlen("workbench-removal-"));
				if (radio->IsEnabled()) enabled.push_back(value);
				if (radio->GetValue()) initial = value;
				if (value == removal_choice) radio->SetValue(true);
			}
			offered.push_back(enabled);
			preselected.push_back(initial);
			if (removal_choice == "cancel") return wxID_CANCEL;
			dynamic_cast<workbench::ui::CheckBox*>(dialog->FindWindow("workbench-removal-default"))->SetValue(remember_choice);
			return wxID_OK;
		}
		if (auto ask = dynamic_cast<wxRichMessageDialog*>(dialog); ask && ask->GetCaption().EndsWith(" Conflict")) {
			conflicts.push_back(ask->GetCaption() + ": " + ask->GetMessage());
			return conflict_answer;
		}
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog); message && message->GetCaption().EndsWith(" Results")) {
			reports.push_back(message->GetMessage() + "\n" + message->GetExtendedMessage());
			return wxID_OK;
		}
		if (auto message = dynamic_cast<wxMessageDialog*>(dialog); message &&
		    (message->GetCaption() == "Remove from Series" || message->GetCaption() == "Remove from Workbench"
		     || message->GetCaption() == "Move to Trash" || message->GetCaption() == "Permanently Delete"
		     || message->GetCaption() == "Restore Remaining Files" || message->GetCaption() == "Remove Registration")) {
			removal_dialogs.push_back(message->GetCaption());
			removal_details = message->GetExtendedMessage();
			return answer;
		}
		if (auto picker = dynamic_cast<wxFileDialog*>(dialog)) {
			picker->SetPath(to_wx(file.empty() ? directory : file));
			for (int i = 0; i < 250 && picker->GetPath().empty(); ++i) { wxYield(); wxMilliSleep(10); }
			return answer;
		}
		if (auto picker = dynamic_cast<wxDirDialog*>(dialog)) {
			++directory_count;
			picker->wxDirDialogBase::SetPath(to_wx(directory)); // Result normally stored when the native picker returns.
			return answer;
		}
		if (auto entry = dynamic_cast<workbench::ui::TextEntryDialog*>(dialog)) {
			++name_count;
			entry->SetValue(name);
			return answer;
		}
		ADD_FAILURE() << "Unexpected dialog " << dialog->GetTitle();
		return wxID_CANCEL;
	}
};

TEST_F(workbench_home, series_page_creates_adds_opens_and_rechecks_offline_episodes) {
	auto series = Create(root, "show", Kind::Series, DefaultFolders(Kind::Series));
	auto ten = CreateEpisodeProject(series, "ten", folders);
	auto done = ten.metadata; done.status = "done"; ten = UpdateMetadata(ten, done);
	auto frame = Launch();
	InputDialogs input; input.directory = series.root;
	Click(frame, "workbench-open-project");
	Click(frame, "workbench-episodes");
	auto page = [&]() -> wxWindow* {
		for (auto w : frame->FindWindow("workbench-content")->GetChildren())
			if (!w->IsBeingDeleted() && w->IsShown() && w->GetName() == "workbench-series") return w;
		return nullptr;
	};
	auto dialog = page();
	ASSERT_NE(nullptr, dialog);
	EXPECT_EQ(frame, wxGetTopLevelParent(dialog));
	auto node = [&](char const* name) { return dialog->FindWindow(name); };
	ASSERT_TRUE(WaitFor([&] { return node("series-add")->IsEnabled(); }));
	input.answer = wxID_CANCEL;
	Click(dialog, "series-create");
	EXPECT_TRUE(Open(series.root).episodes.empty());
	input.answer = wxID_OK; input.directory = ten.root; input.name = "10";
	Click(dialog, "series-add");
	auto list = dynamic_cast<workbench::ui::List*>(node("series-list"));
	auto summary = dynamic_cast<wxStaticText*>(node("series-progress"));
	ASSERT_NE(nullptr, list); ASSERT_NE(nullptr, summary);
	ASSERT_TRUE(WaitFor([&] { return list->GetCount() == 1; }));
	input.name = "02";
	Click(dialog, "series-create");
	ASSERT_TRUE(WaitFor([&] { return list->GetCount() == 2; }));
	EXPECT_TRUE(summary->GetLabelText().Contains("1 of 2"));
	EXPECT_TRUE(list->GetString(0).StartsWith("02"));
	SelectItem(list, 1);
	Click(dialog, "series-open");
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	ASSERT_NE(nullptr, details);
	EXPECT_TRUE(details->GetLabelText().Contains("ten"));
	wxTheApp->ProcessIdle();
	Click(frame, "workbench-back-series");
	dialog = page(); ASSERT_NE(nullptr, dialog);
	list = dynamic_cast<workbench::ui::List*>(node("series-list")); ASSERT_NE(nullptr, list);
	summary = dynamic_cast<wxStaticText*>(node("series-progress")); ASSERT_NE(nullptr, summary);
	ASSERT_TRUE(WaitFor([&] { return list->GetCount() == 2; }));
	fs::rename(ten.root, root / "offline");
	Click(dialog, "series-refresh");
	ASSERT_TRUE(WaitFor([&] { return summary->GetLabelText().Contains("0 of 2 episodes completed, 1 unknown"); }));
	SelectItem(list, 1);
	EXPECT_FALSE(node("series-open")->IsEnabled());
	auto before = Open(series.root);
	input.answer = wxID_NO;
	Click(dialog, "series-remove");
	EXPECT_EQ(before.bytes, Open(series.root).bytes);
	input.answer = wxID_YES;
	Click(dialog, "series-remove");
	ASSERT_TRUE(WaitFor([&] { return list->GetCount() == 1; }));
	EXPECT_TRUE(summary->GetLabelText().Contains("0 of 1 episodes completed, 0 unknown"));
	EXPECT_EQ(ten.bytes, Open(root / "offline").bytes);
	EXPECT_FALSE(node("series-remove")->IsEnabled());
	Click(dialog, "series-back");
	fs::rename(root / "offline", ten.root);
	input.answer = wxID_OK; input.directory = ten.root;
	Click(frame, "workbench-open-project");
	EXPECT_TRUE(details->GetLabelText().Contains("ten"));
	EXPECT_FALSE(frame->FindWindow("workbench-back-series")->IsShown());
	EXPECT_EQ("todo", Open(series.root).metadata.status);
}

TEST_F(workbench_home, create_from_home_then_reopen_and_rename_after_the_window_is_destroyed) {
	InputDialogs input;
	input.directory = root;
	input.name = "sample";
	auto first = Launch();
	ASSERT_TRUE(first->IsHome());
	input.answer = wxID_CANCEL;
	Click(first, "workbench-create-project");
	EXPECT_FALSE(fs::exists(root / "sample"));
	input.answer = wxID_OK;
	Click(first, "workbench-create-project");
	ASSERT_TRUE(fs::is_directory(root / "sample/.aeg"));
	auto made = Open(root / "sample");
	first->Destroy();
	wxTheApp->ProcessPendingEvents();
	wxTheApp->ProcessIdle();
	ASSERT_FALSE(frames.front());
	auto next = Launch();
	auto list = dynamic_cast<workbench::ui::List*>(next->FindWindow("workbench-projects"));
	ASSERT_NE(nullptr, list);
	ASSERT_EQ(1u, list->GetItemCount());
	EXPECT_TRUE(list->GetItemText(0).Contains("sample"));
	input.directory = made.root;
	Click(next, "workbench-open-project");
	input.name = "updated";
	Click(next, "workbench-rename");
	EXPECT_TRUE(list->GetItemText(0).Contains("updated"));
	EXPECT_EQ(0, list->GetFirstSelected());
	auto persisted = Open(made.root);
	EXPECT_EQ(made.id, persisted.id);
	EXPECT_EQ("updated", persisted.name);
	EXPECT_EQ(3, input.directory_count);
	EXPECT_EQ(2, input.name_count);
}

TEST_F(workbench_home, a_damaged_local_database_still_allows_inspection_and_opening_the_editor) {
	auto project = Create(root, "readable", Kind::Project, folders);
	auto db = Roots::Resolve(paths).database;
	fs::create_directories(db.parent_path());
	Put(db, "damaged database");
	auto frame = Launch();
	InputDialogs input;
	input.directory = project.root;
	Click(frame, "workbench-open-project");
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	auto status = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-status"));
	ASSERT_NE(nullptr, details);
	ASSERT_NE(nullptr, status);
	EXPECT_TRUE(details->GetLabelText().Contains("readable"));
	EXPECT_FALSE(status->GetLabelText().empty());
	EXPECT_FALSE(frame->FindWindow("workbench-dashboard")->IsEnabled());
	EXPECT_EQ("damaged database", Bytes(db));
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	frame->ShowEditor();
	EXPECT_FALSE(frame->IsHome());
}

TEST_F(workbench_home, an_unavailable_library_still_allows_reading_a_series_and_its_child) {
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto child = CreateEpisodeProject(series, "episode", folders);
	{ Index other(root / "other/workbench.sqlite"); other.AddEpisode(series, child, "1"); }
	auto local = Roots::Resolve(paths).database;
	fs::create_directories(local.parent_path()); Put(local, "damaged fixture");
	auto frame = Launch();
	InputDialogs input; input.directory = series.root;
	Click(frame, "workbench-open-project");
	Click(frame, "workbench-episodes");
	auto page = frame->FindWindow("workbench-series"); ASSERT_NE(nullptr, page);
	auto list = dynamic_cast<workbench::ui::List*>(page->FindWindow("series-list")); ASSERT_NE(nullptr, list);
	ASSERT_TRUE(WaitFor([&] { return list->GetCount() == 1; }));
	EXPECT_FALSE(page->FindWindow("series-create")->IsEnabled());
	EXPECT_FALSE(page->FindWindow("series-add")->IsEnabled());
	SelectItem(list, 0);
	EXPECT_FALSE(page->FindWindow("series-remove")->IsEnabled());
	Click(page, "series-open");
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	ASSERT_NE(nullptr, details); EXPECT_TRUE(details->GetLabelText().Contains("episode"));
	EXPECT_FALSE(frame->FindWindow("workbench-dashboard")->IsEnabled());
	EXPECT_EQ("damaged fixture", Bytes(local));
	EXPECT_EQ(child.bytes, Open(child.root).bytes);
}

TEST_F(workbench_home, choosing_a_local_cover_updates_the_preview_and_preserves_the_selected_file) {
	auto project = Create(root, "series", Kind::Series, DefaultFolders(Kind::Series));
	wxImage image(5, 3); image.SetRGB(wxRect(0, 0, 5, 3), 30, 80, 160);
	auto source = root / "chosen.png";
	auto type = wxBITMAP_TYPE_PNG;
	if (wxImage::FindHandler(wxBITMAP_TYPE_JPEG)) { source = root / "chosen.jpg"; type = wxBITMAP_TYPE_JPEG; }
	ASSERT_TRUE(image.SaveFile(to_wx(source), type));
	auto frame = Launch();
	InputDialogs dialogs; dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	dialogs.directory = source;
	dialogs.answer = wxID_CANCEL;
	Click(frame, "workbench-choose-cover");
	EXPECT_EQ(project.bytes, Open(project.root).bytes);
	dialogs.answer = wxID_OK;
	Click(frame, "workbench-choose-cover");
	auto updated = Open(project.root);
	ASSERT_EQ(2, updated.revision);
	EXPECT_EQ(Bytes(source), Bytes(CoverFile(updated)));
	auto preview = dynamic_cast<wxStaticBitmap*>(frame->FindWindow("workbench-cover"));
	ASSERT_NE(nullptr, preview);
	auto bitmap = preview->GetBitmap();
	EXPECT_EQ(wxSize(5, 3), bitmap.GetDIPSize());
	wxImage original(to_wx(source));
	auto shown = bitmap.ConvertToImage();
	EXPECT_EQ(original.GetBlue(2, 1), shown.GetBlue(shown.GetWidth() / 2, shown.GetHeight() / 2));
}

TEST_F(workbench_home, metadata_dialog_keeps_source_and_target_languages_and_manual_status_across_reopen) {
	auto project = Create(root, "episode", Kind::Project, folders);
	auto frame = Launch();
	{
		InputDialogs input; input.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	struct EditDialog : wxModalDialogHook {
		std::function<void(wxDialog*)> edit;
		int answer = wxID_CANCEL, visits = 0;
		EditDialog() { Register(); }
		int Enter(wxDialog* dialog) override {
			if (dialog->GetName() != "workbench-metadata") { ADD_FAILURE() << "Unexpected dialog"; return wxID_CANCEL; }
			++visits; edit(dialog); return answer;
		}
	};
	auto text = [](wxDialog* dialog, char const* name) { return dynamic_cast<workbench::ui::TextInput*>(dialog->FindWindow(name)); };
	{
		EditDialog hook;
		hook.edit = [&](wxDialog* dialog) {
			text(dialog, "metadata-source-language")->SetValue(to_wx("日语"));
			text(dialog, "metadata-target-language")->SetValue(to_wx("中文"));
			text(dialog, "metadata-tags")->SetValue(to_wx("采访,现场\n字幕"));
			static_cast<workbench::ui::Choice*>(dialog->FindWindow("metadata-status"))->SetSelection(2);
		};
		Click(frame, "workbench-edit-metadata");
		EXPECT_EQ(project.bytes, Open(project.root).bytes);
		hook.answer = wxID_OK;
		Click(frame, "workbench-edit-metadata");
		EXPECT_EQ(2, hook.visits);
	}
	EXPECT_EQ("review", Open(project.root).metadata.status);
	frame->Destroy(); wxTheApp->ProcessPendingEvents(); wxTheApp->ProcessIdle();
	auto next = Launch();
	auto list = dynamic_cast<workbench::ui::List*>(next->FindWindow("workbench-projects"));
	ASSERT_NE(nullptr, list); ASSERT_EQ(1u, list->GetItemCount()); SelectItem(list, 0);
	EditDialog read;
	read.edit = [&](wxDialog* dialog) {
		EXPECT_EQ(to_wx("日语"), text(dialog, "metadata-source-language")->GetValue());
		EXPECT_EQ(to_wx("中文"), text(dialog, "metadata-target-language")->GetValue());
		EXPECT_EQ(to_wx("采访,现场\n字幕"), text(dialog, "metadata-tags")->GetValue());
		EXPECT_EQ(2, static_cast<workbench::ui::Choice*>(dialog->FindWindow("metadata-status"))->GetSelection());
	};
	Click(next, "workbench-edit-metadata");
	EXPECT_EQ(1, read.visits);
}

TEST_F(workbench_home, index_and_queue_from_the_project_page_then_complete_from_the_reopened_workbench) {
	auto project = Create(root, "work", Kind::Project, folders);
	for (int i = 0; i < 50; ++i) Put(project.root / ("item-" + std::to_string(i)), "other");
	Put(project.root / "subtitles/字幕.srt", "local subtitle");
	auto first = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(first, "workbench-open-project");
	}
	Click(first, "workbench-files");
	auto file_page = Activity(first);
	ASSERT_NE(nullptr, file_page);
	EXPECT_EQ(first,wxGetTopLevelParent(file_page));
	auto list = dynamic_cast<workbench::ui::List*>(file_page->FindWindow("workbench-index-files"));
	ASSERT_NE(nullptr, list);
	ChooseView(file_page, 1);
	Click(file_page, "workbench-rebuild-files");
	first->ShowEditor();
	EXPECT_FALSE(first->IsHome());
	first->ShowHome();
	ASSERT_TRUE(WaitFor([&] { return list->GetItemCount() == 50; }));
	Click(file_page, "workbench-files-next");
	ASSERT_EQ(1, list->GetItemCount());
	EXPECT_EQ(to_wx("subtitles/字幕.srt"), list->GetItemText(0, 0));
	SelectItem(list, 0);
	Click(file_page, "workbench-queue-files");
	auto home_tasks = dynamic_cast<workbench::ui::Button*>(first->FindWindow("workbench-tasks"));
	ASSERT_NE(nullptr, home_tasks);
	ASSERT_TRUE(WaitFor([&] { return home_tasks->GetLabel().Contains("1"); }));
	auto pending = dynamic_cast<wxStaticText*>(first->FindWindow("workbench-unfinished"));
	ASSERT_NE(nullptr, pending); EXPECT_EQ("1 unfinished registration tasks", pending->GetLabelText());
	auto database = Roots::Resolve(paths).database;
	auto task = Index(database).Registrations().at(0);
	EXPECT_EQ("queued", task.state);
	first->Destroy();
	wxTheApp->ProcessPendingEvents();
	wxTheApp->ProcessIdle();
	ASSERT_FALSE(frames.front());
	auto next = Launch();
	ASSERT_FALSE(next->FindWindow("workbench-dashboard")->IsEnabled());
	Click(next, "workbench-tasks");
	auto task_page = Activity(next);
	ASSERT_NE(nullptr, task_page);
	auto tasks = dynamic_cast<workbench::ui::List*>(task_page->FindWindow("workbench-registration-list"));
	ASSERT_NE(nullptr, tasks);
	ASSERT_EQ(1u, tasks->GetCount());
	EXPECT_TRUE(tasks->GetString(0).Contains(to_wx("字幕.srt")));
	SelectItem(tasks, 0);
	Click(task_page, "workbench-run-task");
	ASSERT_TRUE(WaitFor([&] { return tasks->GetCount() == 1 && tasks->GetString(0).Contains("1/1"); }));
	EXPECT_EQ("succeeded", Index(database).Registrations().at(0).state);
	EXPECT_EQ("registered", Index(database).Outputs(task.id).at(0).stage);
	EXPECT_EQ(project.revision + 1, Open(project.root).revision);
	EXPECT_EQ("local subtitle", Bytes(project.root / "subtitles/字幕.srt"));
}

TEST_F(workbench_home, folder_view_browses_sorts_filters_creates_renames_and_imports_dropped_files) {
	auto project = Create(root, "browse", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "1\n00:00:01,000 --> 00:00:02,000\nTest\n\n");
	Put(project.root / "subtitles/b.txt", "x");
	auto outside = root / "outside";
	fs::create_directories(outside);
	Put(outside / "clip.mkv", "clip");
	auto frame = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	Click(frame, "workbench-files");
	auto page = Activity(frame);
	ASSERT_NE(nullptr, page);
	auto list = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	ASSERT_NE(nullptr, list);
	EXPECT_EQ((std::vector<wxString>{"audio/", "exports/", "subtitles/", "translations/", "video/"}), Names(list));
	EXPECT_FALSE(page->FindWindow("workbench-file-up")->IsEnabled());
	auto send = [&](wxEventType type, long row, int column = -1) {
		wxListEvent event(type, list->GetId());
		event.SetEventObject(list);
		event.m_itemIndex = row; event.m_col = column;
		list->ProcessWindowEvent(event);
	};
	send(wxEVT_LIST_ITEM_ACTIVATED, 2);
	EXPECT_EQ((std::vector<wxString>{"a.srt", "b.txt"}), Names(list));
	EXPECT_TRUE(dynamic_cast<wxStaticText*>(page->FindWindow("workbench-file-location"))->GetLabelText().EndsWith("subtitles"));
	send(wxEVT_LIST_COL_CLICK, -1, 1);
	EXPECT_EQ((std::vector<wxString>{"b.txt", "a.srt"}), Names(list));
	send(wxEVT_LIST_COL_CLICK, -1, 1);
	EXPECT_EQ((std::vector<wxString>{"a.srt", "b.txt"}), Names(list));
	send(wxEVT_LIST_COL_CLICK, -1, 0);
	auto filter = dynamic_cast<workbench::ui::SearchInput*>(page->FindWindow("workbench-file-filter"));
	ASSERT_NE(nullptr, filter);
	filter->SetValue("B.");
	EXPECT_EQ((std::vector<wxString>{"b.txt"}), Names(list));
	filter->SetValue({});

	InputDialogs dialogs;
	dialogs.name = to_wx("草稿");
	Click(page, "workbench-new-folder");
	EXPECT_TRUE(fs::is_directory(project.root / "subtitles/草稿"));
	EXPECT_EQ((std::vector<wxString>{to_wx("草稿/"), "a.srt", "b.txt"}), Names(list));
	EXPECT_EQ(0, list->GetFirstSelected());
	SelectItem(list, 1);
	dialogs.name = to_wx("第1話.srt");
	Click(page, "workbench-rename-file");
	EXPECT_FALSE(fs::exists(project.root / "subtitles/a.srt"));
	EXPECT_TRUE(fs::exists(project.root / "subtitles/第1話.srt"));
	ASSERT_EQ(to_wx("第1話.srt"), list->GetItemText(list->GetFirstSelected(), 0));
	Click(page, "workbench-open-file");
	ASSERT_EQ(project.root / "subtitles/第1話.srt", wxGetApp().NewWorkbenchContext().subsController->Filename());
	dialogs.name = "renamed.srt";
	Click(page, "workbench-rename-file");
	EXPECT_TRUE(fs::exists(project.root / "subtitles/第1話.srt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/renamed.srt"));
	EXPECT_FALSE(dynamic_cast<wxStaticText*>(page->FindWindow("workbench-activity-status"))->GetLabelText().empty());

	auto drop = dynamic_cast<wxFileDropTarget*>(list->GetDropTarget());
	ASSERT_NE(nullptr, drop);
	Put(outside / "第1話.srt", "dropped");
	wxArrayString names;
	names.push_back(to_wx(outside / "clip.mkv")); names.push_back(to_wx(outside / "第1話.srt"));
	dialogs.conflict_answer = wxID_YES;
	ChooseView(page, 1);
	ASSERT_TRUE(drop->OnDropFiles(0, 0, names));
	auto status = dynamic_cast<wxStaticText*>(page->FindWindow("workbench-activity-status"));
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Imported"); }));
	EXPECT_EQ(1u, dialogs.conflicts.size());
	ASSERT_EQ(1u, dialogs.reports.size());
	EXPECT_TRUE(dialogs.reports[0].Contains(to_wx("第1話 (2).srt")));
	EXPECT_EQ("clip", Bytes(project.root / "subtitles/clip.mkv"));
	EXPECT_EQ("dropped", Bytes(project.root / "subtitles/第1話 (2).srt"));
	EXPECT_NE("dropped", Bytes(project.root / "subtitles/第1話.srt"));
	EXPECT_EQ(0, dynamic_cast<workbench::ui::Choice*>(page->FindWindow("workbench-file-view"))->GetSelection());
	EXPECT_EQ(2, list->GetSelectedItemCount());

	dialogs.conflict_answer = wxID_CANCEL;
	ASSERT_TRUE(drop->OnDropFiles(0, 0, names));
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().Contains("cancelled"); }));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/clip (2).mkv"));
	Click(page, "workbench-file-up");
	EXPECT_EQ(5, list->GetItemCount());
}

TEST_F(workbench_storage, library_status_filters_are_applied_before_pagination) {
	Index index(root / "machine/workbench.sqlite3");
	for (auto name : {"alpha", "bravo", "charlie"}) {
		auto project = Create(root, name, Kind::Project, folders);
		auto metadata = project.metadata;
		metadata.status = std::string(name) == "alpha" ? "todo" : "review";
		index.Visit(UpdateMetadata(project, metadata), "home");
	}
	auto first = index.List(0, 1, LibraryView::All, "", "review");
	ASSERT_EQ(1u, first.size()); EXPECT_EQ("bravo", first[0].name);
	auto second = index.List(1, 1, LibraryView::All, "", "review");
	ASSERT_EQ(1u, second.size()); EXPECT_EQ("charlie", second[0].name);
	EXPECT_TRUE(index.List(0, 50, LibraryView::All, "alpha", "review").empty());
	EXPECT_EQ(3u, index.List().size());
}

TEST_F(workbench_home, overview_keeps_suggestions_contextual_and_library_statuses_in_columns) {
	auto project = Create(root, "focused", Kind::Project, folders);
	auto database = Roots::Resolve(paths).database;
	Index index(database); index.Visit(project, "dashboard");
	Put(project.root / "subtitles/draft.srt", "1\n00:00:01,000 --> 00:00:02,000\nTest\n\n");
	auto frame = Launch();
	Click(frame, "workbench-resume-project");
	auto dashboard = Activity(frame); ASSERT_NE(nullptr, dashboard);
	auto pages = dynamic_cast<workbench::ui::Book*>(dashboard->FindWindow("workbench-project-pages"));
	ASSERT_NE(nullptr, pages);
	EXPECT_EQ(0, pages->GetSelection()); EXPECT_EQ("Project Overview", pages->GetPageText(0));
	EXPECT_EQ("Project Files", pages->GetPageText(1));
	EXPECT_EQ("Registration Tasks", pages->GetPageText(2));
	EXPECT_TRUE(dashboard->FindWindow("workbench-production-stages")->IsShownOnScreen());
	EXPECT_FALSE(dashboard->FindWindow("workbench-next-step")->IsShown());
	EXPECT_FALSE(dashboard->FindWindow("workbench-stop-operation")->IsShown());
	auto information = dynamic_cast<workbench::ui::Card*>(dashboard->FindWindow("workbench-dashboard-information"));
	ASSERT_NE(nullptr, information); EXPECT_TRUE(!information->IsShown());
	ASSERT_TRUE(index.RecordFile(project, "subtitles/draft.srt", FileEvent::Saved));
	Click(frame, "workbench-dashboard");
	EXPECT_TRUE(dashboard->FindWindow("workbench-next-step")->IsShown());
	auto recent = dynamic_cast<workbench::ui::List*>(dashboard->FindWindow("workbench-recent-subtitles"));
	ASSERT_NE(nullptr, recent); ASSERT_EQ(1, recent->GetItemCount()); EXPECT_EQ("draft.srt", recent->GetItemText(0));
	Click(dashboard, "workbench-dismiss-suggestion");
	EXPECT_FALSE(dashboard->FindWindow("workbench-next-step")->IsShown());
	EXPECT_EQ("todo", Open(project.root).metadata.status);
	auto state = dynamic_cast<workbench::ui::Choice*>(dashboard->FindWindow("workbench-dashboard-status"));
	ASSERT_NE(nullptr, state); state->SetSelection(2);
	wxCommandEvent change(wxEVT_CHOICE, state->GetId()); change.SetEventObject(state); state->ProcessWindowEvent(change);
	EXPECT_EQ("review", Open(project.root).metadata.status);
	Click(frame,"workbench-filter-3");
	auto list = dynamic_cast<workbench::ui::List*>(frame->FindWindow("workbench-projects"));
	ASSERT_NE(nullptr, list); ASSERT_EQ(1, list->GetItemCount());
	EXPECT_EQ("focused", list->GetItemText(0, 0)); EXPECT_EQ("Ready for review", list->GetItemText(0, 1));
	Click(dashboard, "dashboard-continue");
	EXPECT_EQ(project.root / "subtitles/draft.srt", wxGetApp().NewWorkbenchContext().subsController->Filename());
}

TEST_F(workbench_home, resume_dashboard_routes_subtitles_to_the_selected_window_and_records_saves) {
	auto project = Create(root, "editing", Kind::Project, folders);
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto database = Roots::Resolve(paths).database;
	Index index(database); index.Visit(series, "series"); index.Visit(project, "dashboard");
	Path first = project.root / "subtitles/a.srt", second = project.root / "subtitles/b.srt";
	for (auto const& file : {first, second}) Put(file, "1\n00:00:01,000 --> 00:00:02,000\nTest\n\n");
	index.RebuildFiles(project);
	auto frame = Launch();
	Click(frame, "workbench-nav-series");
	auto projects = dynamic_cast<workbench::ui::List*>(frame->FindWindow("workbench-projects"));
	ASSERT_EQ(1u, projects->GetItemCount()); EXPECT_TRUE(projects->GetItemText(0).Contains("season"));
	Click(frame, "workbench-nav-recent");
	ASSERT_EQ(2u, projects->GetItemCount()); EXPECT_TRUE(projects->GetItemText(0).Contains("editing"));
	auto search = dynamic_cast<workbench::ui::TextInput*>(frame->FindWindow("workbench-project-search"));
	search->SetValue("not in this library");
	EXPECT_EQ(0u, projects->GetItemCount());
	Click(frame, "workbench-nav-home");
	Click(frame, "workbench-resume-project");
	auto dashboard = Activity(frame); ASSERT_NE(nullptr, dashboard);
	EXPECT_TRUE(dashboard->FindWindow("workbench-dashboard-details")->IsShownOnScreen());
	Click(dashboard, "dashboard-downloads");
	EXPECT_EQ(1, dynamic_cast<workbench::ui::Choice*>(dashboard->FindWindow("workbench-task-view"))->GetSelection());
	Click(frame, "workbench-files");
	auto files = dynamic_cast<workbench::ui::List*>(dashboard->FindWindow("workbench-index-files"));
	ChooseView(dashboard, 1);
	ASSERT_EQ(2, files->GetItemCount()); SelectItem(files, 0);
	Click(dashboard, "workbench-open-file");
	auto& primary = wxGetApp().NewWorkbenchContext();
	ASSERT_EQ(first, primary.subsController->Filename());
	primary.subsController->Save(first);
	primary.frame->ShowHome(); Click(frame, "workbench-dashboard");
	ASSERT_TRUE(dashboard->FindWindow("workbench-accept-suggestion")->IsEnabled());
	Click(dashboard, "workbench-dismiss-suggestion");
	EXPECT_EQ("todo", Open(project.root).metadata.status);
	Click(frame, "workbench-files"); SelectItem(files, 1);
	Click(dashboard, "workbench-open-separate");
	auto other = wxGetApp().ActivateOpenSubtitle(second);
	ASSERT_NE(nullptr, other); ASSERT_NE(primary.frame, other->frame); frames.emplace_back(other->frame);
	EXPECT_FALSE(other->frame->HasWorkbench()); EXPECT_EQ(first, primary.subsController->Filename());
	other->subsController->Save(second);
	Click(frame, "workbench-dashboard"); Click(dashboard, "workbench-accept-suggestion");
	EXPECT_EQ("doing", Open(project.root).metadata.status);
	EXPECT_EQ("subtitles/b.srt", index.Files(project.id, 0, 1, FileView::Recent).at(0).relative.generic_string());
	AssExporter exporter(other);
	EXPECT_ANY_THROW(exporter.Export(project.root / "exports/invalid.unknown", "UTF-8"));
	EXPECT_FALSE(index.SuggestedStatus(Open(project.root)));
	exporter.Export(project.root / "exports/check.srt", "UTF-8");
	EXPECT_TRUE(fs::is_regular_file(project.root / "exports/check.srt"));
	Click(dashboard, "workbench-activity-refresh");
	EXPECT_EQ("review", index.SuggestedStatus(Open(project.root)).value().status);
	Click(dashboard, "workbench-accept-suggestion");
	EXPECT_EQ("review", Open(project.root).metadata.status);
}

TEST_F(workbench_home, removing_a_project_pauses_its_bound_task_until_the_same_project_is_registered) {
	auto series = Create(root, "show", Kind::Series, DefaultFolders(Kind::Series));
	auto ep = CreateEpisodeProject(series, "episode", folders);
	auto db = Roots::Resolve(paths).database;
	Index index(db); series = index.AddEpisode(series, ep, "01");
	Path sub = "subtitles/a.srt"; Put(ep.root / sub, "keep");
	auto task = index.QueueRegistration(ep, {sub}); index.RebuildFiles(ep);
	auto frame = Launch();
	InputDialogs dialogs; dialogs.directory = ep.root;
	Click(frame, "workbench-open-project");
	auto before = index.RegisteredLocation(ep.id);
	dialogs.removal_choice = "unmanage";
	dialogs.answer = wxID_NO; Click(frame, "workbench-remove-project");
	EXPECT_EQ("queued", index.Registrations().at(0).state);
	dialogs.answer = wxID_YES; Click(frame, "workbench-remove-project");
	Index reopened(db);
	ASSERT_EQ(1u, reopened.List().size()); EXPECT_EQ(series.id, reopened.List().at(0).id);
	EXPECT_TRUE(reopened.Files(ep.id).empty());
	EXPECT_EQ("paused_project", reopened.Registrations().at(0).state);
	EXPECT_EQ(ep.id, reopened.Registrations().at(0).project_id);
	EXPECT_ANY_THROW(reopened.RunRegistration(task));
	EXPECT_ANY_THROW(reopened.Visit(ep, "home"));
	EXPECT_EQ(ep.bytes, Open(ep.root).bytes); EXPECT_EQ("keep", Bytes(ep.root / sub));
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	fs::rename(ep.root, root / "moved");
	auto other = Create(ep.root.parent_path(), ep.root.filename().string(), Kind::Project, folders);
	reopened.RegisterExisting(other);
	EXPECT_EQ("paused_project", reopened.Registrations().at(0).state);
	dialogs.answer = wxID_OK; dialogs.directory = root / "moved";
	Click(frame, "workbench-register-folder");
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_EQ(ep.id, reopened.Registrations().at(0).project_id);
	EXPECT_ANY_THROW(reopened.Unmanage(before));
	reopened.RunRegistration(task);
	EXPECT_EQ("succeeded", Index(db).Registrations().at(0).state);
	EXPECT_EQ("keep", Bytes(root / "moved" / sub)); EXPECT_EQ(other.bytes, Open(other.root).bytes);
}

TEST_F(workbench_home, cancelling_either_physical_removal_keeps_the_episode_selected_and_unchanged) {
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto episode = CreateEpisodeProject(series, "episode", folders);
	auto db = Roots::Resolve(paths).database;
	Index index(db);
	series = index.AddEpisode(series, episode, "01");
	Path subtitle = "subtitles/keep.srt";
	Put(episode.root / subtitle, "keep");
	auto task = index.QueueRegistration(episode, {subtitle});
	index.RebuildFiles(episode);
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = episode.root;
	Click(frame, "workbench-open-project");
	auto location = index.RegisteredLocation(episode.id);
	dialogs.answer = wxID_NO;
	dialogs.removal_choice = "permanent";
	Click(frame, "workbench-remove-project");
	dialogs.removal_choice = "trash";
	Click(frame, "workbench-remove-project");
	dialogs.removal_choice = "cancel";
	Click(frame, "workbench-remove-project");
	EXPECT_EQ((std::vector<wxString>{"Permanently Delete", "Move to Trash"}), dialogs.removal_dialogs);
	EXPECT_EQ((std::vector<std::string>{"unmanage", "trash", "permanent"}), dialogs.offered.at(0));
	Index reopened(db);
	EXPECT_EQ(location.generation, reopened.RegisteredLocation(episode.id).generation);
	EXPECT_EQ(subtitle, reopened.Files(episode.id).at(0).relative);
	EXPECT_EQ(task, reopened.Registrations().at(0).id);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_EQ(episode.bytes, Open(episode.root).bytes);
	EXPECT_EQ("keep", Bytes(episode.root / subtitle));
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
}

TEST_F(workbench_home, partial_permanent_deletion_keeps_the_staged_remainder_available_after_restart) {
	auto database = Roots::Resolve(paths).database;
	auto series = Create(root, "season", Kind::Series, DefaultFolders(Kind::Series));
	auto episode = CreateEpisodeProject(series, "episode", folders);
	Path removed = "subtitles/removed.srt", retained = "subtitles/retained.srt";
	Put(episode.root / removed, "removed subtitle");
	Put(episode.root / retained, "surviving subtitle");
	Path staged;
	Location location;
	std::string task;
	{
		Index index(database);
		series = index.AddEpisode(series, episode, "01");
		task = index.QueueRegistration(episode, {retained});
		location = index.RegisteredLocation(episode.id);
		auto preview = index.PreviewFolderRemoval(location);
		EXPECT_ANY_THROW(index.RemoveFolder(preview, FolderDisposition::Permanent, [&](Path const& path) {
			staged = path;
			EXPECT_TRUE(fs::remove(path / removed));
			throw std::runtime_error("Could not delete the remaining files");
		}));
	}
	ASSERT_FALSE(staged.empty());
	EXPECT_FALSE(fs::exists(episode.root));
	Index reopened(database);
	reopened.RecoverInterrupted();
	EXPECT_EQ(location.root, reopened.RegisteredLocation(episode.id).root);
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
	EXPECT_ANY_THROW(reopened.RunRegistration(task));
	auto recovery = reopened.FolderRecovery(location);
	ASSERT_TRUE(recovery);
	EXPECT_FALSE(recovery->can_confirm);
	EXPECT_TRUE(recovery->can_restore);
	EXPECT_EQ(staged, recovery->staged);
	EXPECT_EQ("surviving subtitle", Bytes(recovery->staged / retained));

	auto frame = Launch();
	auto review = frame->FindWindow("workbench-confirm-folder-removal");
	ASSERT_NE(nullptr, review);
	EXPECT_TRUE(review->IsShownOnScreen());
	InputDialogs dialogs;
	dialogs.answer = wxID_NO;
	Click(frame, "workbench-confirm-folder-removal");
	EXPECT_EQ((std::vector<wxString>{"Restore Remaining Files"}), dialogs.removal_dialogs);
	EXPECT_TRUE(dialogs.removal_details.Contains(to_wx(episode.root)));
	EXPECT_TRUE(dialogs.removal_details.Contains(to_wx(staged)));
	EXPECT_FALSE(fs::exists(episode.root));
	EXPECT_EQ("surviving subtitle", Bytes(staged / retained));

	dialogs.answer = wxID_YES;
	Click(frame, "workbench-confirm-folder-removal");
	EXPECT_FALSE(reopened.FolderRecovery(location));
	EXPECT_FALSE(fs::exists(staged));
	EXPECT_FALSE(fs::exists(episode.root / removed));
	EXPECT_EQ("surviving subtitle", Bytes(episode.root / retained));
	EXPECT_EQ(episode.id, Open(episode.root).id);
	EXPECT_EQ(series.bytes, Open(series.root).bytes);
	EXPECT_EQ("queued", reopened.Registrations().at(0).state);
}

TEST_F(workbench_home, a_subtitle_open_in_another_editor_window_blocks_both_physical_removal_actions) {
	auto project = Create(root, "project", Kind::Project, folders);
	auto path = project.root / "subtitles/open.srt";
	std::string contents = "1\n00:00:01,000 --> 00:00:02,000\nOriginal subtitle\n";
	Put(path, contents);
	auto db = Roots::Resolve(paths).database;
	Index index(db); index.Remember(project);
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	auto& editor = wxGetApp().NewProjectContext();
	frames.emplace_back(editor.frame);
	editor.project->LoadSubtitles(path, "UTF-8");
	ASSERT_EQ(path, editor.subsController->Filename());
	auto status = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-status"));
	ASSERT_NE(nullptr, status);
	dialogs.answer = wxID_NO;
	for (auto choice : {"permanent", "trash"}) {
		dialogs.removal_choice = choice;
		Click(frame, "workbench-remove-project");
		EXPECT_TRUE(status->GetLabelText().Contains("Close the open subtitles"));
	}
	EXPECT_TRUE(dialogs.removal_dialogs.empty());
	EXPECT_EQ(contents, Bytes(path));
	EXPECT_EQ(project.root, index.RegisteredLocation(project.id).root);
}

TEST_F(workbench_home, selecting_a_template_library_persists_its_location_and_applies_it_to_new_projects) {
	auto config_file = root / "config.json";
	options = std::make_unique<agi::Options>(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
	options->Get("App/Auto/Save")->SetBool(false);
	config::opt = options.get();
	auto templates = root / "custom library";
	auto custom = folders;
	custom["audio"] = "配音";
	SaveTemplate(templates, Kind::Project, custom, LoadTemplate(templates, Kind::Project));
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = templates;
	Click(frame, "workbench-template-library");
	agi::Options reloaded(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
	reloaded.ConfigUser();
	EXPECT_EQ(templates, paths.Decode(reloaded.Get("Path/Workbench Templates")->GetString()));
	dialogs.directory = root;
	dialogs.name = "custom project";
	Click(frame, "workbench-create-project");
	auto made = Open(root / "custom project");
	EXPECT_EQ(custom, made.folders);
	EXPECT_TRUE(fs::is_directory(made.root / "配音"));
	EXPECT_FALSE(fs::exists(made.root / "audio"));
}

TEST_F(workbench_home, removal_defaults_for_projects_and_files_persist_separately_and_batch_actions_report_each_item) {
	auto config_file = root / "config.json";
	auto load_options = [&] {
		config::opt = nullptr;
		options = std::make_unique<agi::Options>(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
		options->ConfigUser();
		options->Get("App/Auto/Save")->SetBool(false);
		config::opt = options.get();
	};
	load_options();
	auto project = Create(root, "batch", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "subtitles/b.srt", "new b");
	Put(project.root / "video/b.srt", "old b");
	Put(project.root / "video/keep.mkv", "keep");
	auto db = Roots::Resolve(paths).database;
	{
		Index index(db); index.Remember(project);
		auto task = index.QueueRegistration(project, {"subtitles/a.srt", "video/keep.mkv"});
		index.RunRegistration(task);
	}
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	Click(frame, "workbench-files");
	auto page = Activity(frame);
	ASSERT_NE(nullptr, page);
	auto list = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	ASSERT_NE(nullptr, list);
	auto status = dynamic_cast<wxStaticText*>(page->FindWindow("workbench-activity-status"));
	auto enter = [&](long row) {
		wxListEvent event(wxEVT_LIST_ITEM_ACTIVATED, list->GetId());
		event.SetEventObject(list);
		event.m_itemIndex = row;
		list->ProcessWindowEvent(event);
	};
	enter(2);
	ASSERT_EQ((std::vector<wxString>{"a.srt", "b.srt"}), Names(list));
	EXPECT_FALSE(page->FindWindow("workbench-remove-files")->IsEnabled());

	// Files start from Trash, and cancelling the choice changes nothing.
	SelectRows(list, {0, 1});
	dialogs.removal_choice = "cancel";
	Click(page, "workbench-remove-files");
	EXPECT_EQ("trash", dialogs.preselected.back());
	EXPECT_EQ((std::vector<std::string>{"unregister", "trash", "permanent"}), dialogs.offered.back());
	// Cancelling the confirmation keeps the files and the default.
	dialogs.removal_choice = "permanent"; dialogs.remember_choice = true; dialogs.answer = wxID_NO;
	Click(page, "workbench-remove-files");
	EXPECT_EQ("Permanently Delete", dialogs.removal_dialogs.back());
	EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_EQ("trash", OPT_GET("Workbench/Remove Files")->GetString());
	// Removing only the registration reports the unregistered file as skipped and becomes the file default.
	dialogs.removal_choice = "unregister"; dialogs.answer = wxID_YES;
	Click(page, "workbench-remove-files");
	EXPECT_EQ("Remove Registration", dialogs.removal_dialogs.back());
	ASSERT_EQ(1u, dialogs.reports.size());
	EXPECT_TRUE(dialogs.reports[0].Contains("Removed 1, skipped 1, failed 0."));
	EXPECT_TRUE(dialogs.reports[0].Contains("subtitles/b.srt"));
	EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_EQ(1u, CountAssets(Open(project.root), ""));
	EXPECT_EQ("unregister", OPT_GET("Workbench/Remove Files")->GetString());
	EXPECT_EQ("unmanage", OPT_GET("Workbench/Remove Project")->GetString());

	// Moving both into video replaces b.srt there when asked; copying back skips the taken name.
	SelectRows(list, {0, 1});
	dialogs.directory = project.root / "video";
	dialogs.answer = wxID_OK;
	dialogs.conflict_answer = wxID_HELP;
	Click(page, "workbench-move-files");
	ASSERT_EQ(1u, dialogs.conflicts.size()) << status->GetLabelText();
	EXPECT_TRUE(dialogs.conflicts[0].StartsWith("Move Conflict"));
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Moved"); })) << status->GetLabelText();
	EXPECT_TRUE(Names(list).empty());
	EXPECT_EQ("new b", Bytes(project.root / "video/b.srt"));
	EXPECT_EQ("a", Bytes(project.root / "video/a.srt"));
	Click(page, "workbench-file-up");
	enter(4);
	ASSERT_EQ((std::vector<wxString>{"a.srt", "b.srt", "keep.mkv"}), Names(list));
	Put(project.root / "subtitles/a.srt", "taken");
	SelectRows(list, {0, 1});
	dialogs.directory = project.root / "subtitles";
	dialogs.conflict_answer = wxID_NO;
	Click(page, "workbench-copy-files");
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Copied"); }));
	EXPECT_EQ("Copied 1, skipped 1, failed 0.", status->GetLabelText());
	EXPECT_EQ("taken", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_EQ("new b", Bytes(project.root / "subtitles/b.srt"));
	EXPECT_EQ(2u, dialogs.reports.size());

	// The project default is separate, and cancelling a permanent deletion keeps it.
	page->Hide();
	dialogs.removal_choice = "cancel";
	Click(frame, "workbench-remove-project");
	EXPECT_EQ("unmanage", dialogs.preselected.back());
	dialogs.removal_choice = "permanent"; dialogs.answer = wxID_NO;
	Click(frame, "workbench-remove-project");
	dialogs.answer = wxID_OK;
	EXPECT_EQ("Permanently Delete", dialogs.removal_dialogs.back());
	EXPECT_TRUE(fs::exists(project.root / "video/keep.mkv"));
	EXPECT_EQ("unmanage", OPT_GET("Workbench/Remove Project")->GetString());

	// After a restart both defaults apply independently.
	frame->Destroy();
	wxTheApp->ProcessPendingEvents();
	wxTheApp->ProcessIdle();
	load_options();
	EXPECT_EQ("unregister", OPT_GET("Workbench/Remove Files")->GetString());
	EXPECT_EQ("unmanage", OPT_GET("Workbench/Remove Project")->GetString());
	frame = Launch();
	dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	dialogs.removal_choice = "cancel";
	Click(frame, "workbench-remove-project");
	EXPECT_EQ("unmanage", dialogs.preselected.back());
	Click(frame, "workbench-files");
	page = Activity(frame);
	list = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	enter(4);
	ASSERT_EQ((std::vector<wxString>{"a.srt", "b.srt", "keep.mkv"}), Names(list));
	SelectRows(list, {2});
	Click(page, "workbench-remove-files");
	EXPECT_EQ("unregister", dialogs.preselected.back());
	// Swap them: permanent deletion for files, while the project keeps Remove from Workbench.
	dialogs.removal_choice = "permanent"; dialogs.answer = wxID_YES;
	Click(page, "workbench-remove-files");
	EXPECT_FALSE(fs::exists(project.root / "video/keep.mkv"));
	EXPECT_EQ(0u, CountAssets(Open(project.root), ""));
	page->Hide();
	dialogs.removal_choice = "unmanage";
	Click(frame, "workbench-remove-project");
	EXPECT_TRUE(Index(db).List().empty());
	EXPECT_TRUE(fs::exists(project.root / "video/b.srt"));
	agi::Options reloaded(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
	reloaded.ConfigUser();
	EXPECT_EQ("permanent", reloaded.Get("Workbench/Remove Files")->GetString());
	EXPECT_EQ("unmanage", reloaded.Get("Workbench/Remove Project")->GetString());
}

TEST_F(workbench_home, the_file_page_follows_files_added_renamed_and_removed_outside_the_application) {
	// The folder watch registers with the event loop that runs when it starts.
	wxEventLoop loop;
	wxEventLoopActivator activate(&loop);
	auto project = Create(root, "watched", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	auto frame = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	Click(frame, "workbench-files");
	auto page = Activity(frame);
	ASSERT_NE(nullptr, page);
	auto list = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	auto status = dynamic_cast<wxStaticText*>(page->FindWindow("workbench-scan-status"));
	ASSERT_NE(nullptr, list); ASSERT_NE(nullptr, status);
	auto shows = [&](std::vector<wxString> const& names) { return [&, names] { return Names(list) == names; }; };
	Put(project.root / "notes.txt", "n");
	ASSERT_TRUE(WaitFor(shows({"audio/", "exports/", "subtitles/", "translations/", "video/", "notes.txt"}))) << Names(list).size();
	ChooseView(page, 1);
	ASSERT_TRUE(WaitFor(shows({"notes.txt", "subtitles/a.srt"})));
	fs::rename(project.root / "subtitles/a.srt", project.root / "subtitles/b.srt");
	ASSERT_TRUE(WaitFor(shows({"notes.txt", "subtitles/b.srt"})));
	fs::create_directories(project.root / "video/new");
	Put(project.root / "video/new/clip.mkv", "clip");
	ASSERT_TRUE(WaitFor(shows({"notes.txt", "subtitles/b.srt", "video/new/clip.mkv"})));
	ASSERT_TRUE(fs::remove(project.root / "notes.txt"));
	ASSERT_TRUE(WaitFor(shows({"subtitles/b.srt", "video/new/clip.mkv"})));
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText() == "2 indexed files"; })) << status->GetLabelText();
	EXPECT_EQ("a", Bytes(project.root / "subtitles/b.srt"));
	page->Close(true);
}

TEST_F(workbench_home, search_opens_a_found_file_in_its_folder_and_a_found_project_on_the_home_page) {
	auto project = Create(root, "Alpha", Kind::Project, folders);
	auto other = Create(root, "Bravo 字幕", Kind::Project, folders);
	Put(project.root / "subtitles/第1話.ass", "a");
	Put(project.root / "subtitles/100%_x.txt", "b");
	auto frame = Launch();
	for (auto const& m : {other, project}) {
		InputDialogs dialogs;
		dialogs.directory = m.root;
		Click(frame, "workbench-open-project");
	}
    auto unvisited=Create(root,"Unvisited",Kind::Project,folders);Index(Roots::Resolve(paths).database).Remember(unvisited);
	Click(frame, "workbench-files");
	auto page = Activity(frame);
	ASSERT_NE(nullptr, page);
	ChooseView(page, 1);
	auto list = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	ASSERT_TRUE(WaitFor([&] { return list->GetItemCount() == 2; }));
	ChooseView(page, 0);

	InputDialogs dialogs;
	std::vector<wxString> rows;
	wxString scope;
	auto type = [&](wxDialog* dialog, wxString const& text, int kind) {
		auto query = dynamic_cast<workbench::ui::SearchInput*>(dialog->FindWindow("workbench-search-text"));
		auto results = dynamic_cast<workbench::ui::List*>(dialog->FindWindow("workbench-search-results"));
		EXPECT_TRUE(query && results);
		if (!query || !results) return results;
		if (kind) {
			auto choice = dynamic_cast<workbench::ui::Choice*>(dialog->FindWindow("workbench-search-kind"));
			choice->SetSelection(kind);
			wxCommandEvent event(wxEVT_CHOICE, choice->GetId());
			event.SetEventObject(choice); event.SetInt(kind);
			choice->ProcessWindowEvent(event);
		}
		query->SetValue(text);
		WaitFor([&] { return !dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-search-scope"))->GetLabelText().empty()
		                     && dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-search-scope"))->GetLabelText() != "Searching…"; });
		rows.clear();
		for (long i = 0; i < results->GetItemCount(); ++i)
			rows.push_back(results->GetItemText(i, 0) + " | " + results->GetItemText(i, 1) + " | " + results->GetItemText(i, 2));
		scope = dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-search-scope"))->GetLabelText();
		return results;
	};
	dialogs.search = [&](wxDialog* dialog) {
		EXPECT_FALSE(dialog->FindWindow("workbench-search-open")->IsEnabled());
		auto results = type(dialog, "%_", 0);
		EXPECT_EQ((std::vector<wxString>{"File | 100%_x.txt | Alpha / subtitles"}), rows);
		results = type(dialog, "話", 0);
		EXPECT_EQ((std::vector<wxString>{"File | 第1話.ass | Alpha / subtitles"}), rows);
		EXPECT_TRUE(scope.Contains("Files of 1 projects are not searched")) << scope;
		if (!results || !results->GetItemCount()) return wxID_CLOSE;
		SelectItem(results, 0);
		Click(dialog, "workbench-search-open");
		return wxID_OK;
	};
	Click(frame, "workbench-nav-search");
	auto files = dynamic_cast<workbench::ui::List*>(page->FindWindow("workbench-index-files"));
	ASSERT_TRUE(page->IsShown());
	auto selected = files->GetFirstSelected();
	ASSERT_GE(selected, 0);
	EXPECT_EQ(to_wx("第1話.ass"), files->GetItemText(selected, 0));
	EXPECT_EQ(0, dynamic_cast<workbench::ui::Choice*>(page->FindWindow("workbench-file-view"))->GetSelection());

	dialogs.search = [&](wxDialog* dialog) {
		auto results = type(dialog, "BRAVO", 1);
		EXPECT_EQ(1u, rows.size());
		if (!results || !results->GetItemCount()) return wxID_CLOSE;
		EXPECT_TRUE(rows[0].StartsWith(to_wx("Project | Bravo 字幕 | "))) << rows[0];
		SelectItem(results, 0);
		Click(dialog, "workbench-search-open");
		return wxID_OK;
	};
	Click(frame, "workbench-nav-search");
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	ASSERT_NE(nullptr, details);
	EXPECT_TRUE(details->GetLabelText().Contains(to_wx(other.root))) << details->GetLabelText();
}

TEST_F(workbench_home, a_moved_project_is_located_again_and_a_copy_becomes_a_separate_project_by_choice) {
	auto project = Create(root, "Alpha", Kind::Project, folders);
	auto frame = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	auto moved = root / "moved-alpha";
	fs::rename(project.root, moved);
	auto list = dynamic_cast<workbench::ui::List*>(frame->FindWindow("workbench-projects"));
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	auto locate = frame->FindWindow("workbench-locate-folder");
	ASSERT_TRUE(list && details && locate);
	ASSERT_EQ(1u, list->GetItemCount());
	SelectItem(list, 0);
	ASSERT_TRUE(locate->IsShown());
	EXPECT_TRUE(details->GetLabelText().Contains("not available")) << details->GetLabelText();
	{
		InputDialogs dialogs;
		dialogs.directory = moved;
		Click(frame, "workbench-locate-folder");
		// The user chose the folder for this project; nothing more is asked.
		EXPECT_TRUE(dialogs.placements.empty());
	}
	EXPECT_FALSE(locate->IsShown());
	EXPECT_TRUE(details->GetLabelText().Contains(to_wx(moved))) << details->GetLabelText();

	auto copy = root / "copy-alpha";
	fs::copy(moved, copy, fs::copy_options::recursive);
	{
		InputDialogs dialogs;
		dialogs.directory = copy;
		dialogs.placement_answer = wxID_CANCEL;
		Click(frame, "workbench-open-project");
		ASSERT_EQ(1u, dialogs.placements.size());
		EXPECT_TRUE(dialogs.placements[0].StartsWith("Same ID in Two Folders: Alpha is also registered")) << dialogs.placements[0];
		EXPECT_EQ(1u, list->GetItemCount());
		dialogs.placement_answer = wxID_NO;
		Click(frame, "workbench-open-project");
	}
	EXPECT_EQ(2u, list->GetItemCount());
	EXPECT_NE(project.id, Open(copy).id);
	EXPECT_EQ(project.id, Open(moved).id);
	EXPECT_TRUE(details->GetLabelText().Contains(to_wx(copy))) << details->GetLabelText();
}

TEST_F(workbench_home, move_folder_lists_outside_media_and_moves_the_project_after_confirmation) {
	fs::create_directories(root / "work");
	fs::create_directories(root / "dest");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/ep.ass", "[Aegisub Project Garbage]\nVideo File: ../../../clip.mkv\n");
	auto frame = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	InputDialogs dialogs;
	dialogs.directory = root / "dest";
	Click(frame, "workbench-move-folder");
	ASSERT_EQ(1u, dialogs.moves.size());
	EXPECT_TRUE(dialogs.moves[0].StartsWith("Move Alpha to ")) << dialogs.moves[0];
	EXPECT_TRUE(dialogs.moves[0].Contains("subtitles/ep.ass → ../../../clip.mkv")) << dialogs.moves[0];
	EXPECT_TRUE(fs::exists(project.root));
	dialogs.move_answer = wxID_YES;
	Click(frame, "workbench-move-folder");
	auto status = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-status"));
	// The move runs in the background; the window stays usable and the move can be cancelled meanwhile.
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Moved to"); })) << status->GetLabelText();
	EXPECT_FALSE(fs::exists(project.root));
	EXPECT_EQ(project.id, Open(root / "dest/Alpha").id);
	EXPECT_TRUE(details->GetLabelText().Contains(to_wx(root / "dest" / "Alpha"))) << details->GetLabelText();
	EXPECT_FALSE(frame->FindWindow("workbench-cancel-background")->IsShown());
	EXPECT_TRUE(frame->FindWindow("workbench-dashboard")->IsEnabled());
}

TEST_F(workbench_home, file_history_lists_operations_and_undoes_a_rename_after_confirmation) {
	auto project = Create(root, "history", Kind::Project, folders);
	Put(project.root / "subtitles/a.srt", "a");
	Put(project.root / "video/gone.mkv", "gone");
	project = RenameEntry(project, "subtitles/a.srt", "b.srt");
	project = RemoveEntry(project, "video/gone.mkv", EntryRemoval::Permanent).project;
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	Click(frame, "workbench-files");
	auto page = Activity(frame);
	ASSERT_NE(nullptr, page);
	std::vector<wxString> rows;
	wxString status;
	bool undo_enabled_before_selection = true;
	dialogs.history = [&](wxDialog* dialog) {
		auto list = dynamic_cast<workbench::ui::List*>(dialog->FindWindow("workbench-history-list"));
		EXPECT_NE(nullptr, list);
		if (!list) return wxID_CLOSE;
		rows.clear();
		for (long i = 0; i < list->GetItemCount(); ++i)
			rows.push_back(list->GetItemText(i, 1) + " | " + list->GetItemText(i, 2) + " | " + list->GetItemText(i, 3));
		undo_enabled_before_selection = dialog->FindWindow("workbench-history-undo")->IsEnabled();
		SelectItem(list, 1);
		if (dialog->FindWindow("workbench-history-undo")->IsEnabled()) Click(dialog, "workbench-history-undo");
		status = dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-history-status"))->GetLabelText();
		return wxID_CLOSE;
	};
	dialogs.undo_answer = wxID_NO;
	Click(page, "workbench-file-history");
	EXPECT_FALSE(undo_enabled_before_selection);
	ASSERT_EQ(2u, rows.size());
	EXPECT_EQ("Permanently delete | video/gone.mkv | Permanent deletion cannot be undone.", rows[0]);
	EXPECT_EQ("Rename | subtitles/a.srt  →  subtitles/b.srt | Can be undone", rows[1]);
	ASSERT_EQ(1u, dialogs.undo_questions.size());
	EXPECT_EQ("Rename \"b.srt\" back to \"a.srt\"?", dialogs.undo_questions[0]);
	EXPECT_TRUE(fs::exists(project.root / "subtitles/b.srt"));

	dialogs.undo_answer = wxID_YES;
	Click(page, "workbench-file-history");
	EXPECT_EQ("a", Bytes(project.root / "subtitles/a.srt"));
	EXPECT_FALSE(fs::exists(project.root / "subtitles/b.srt"));
	EXPECT_EQ("Moved back to subtitles/a.srt.", status);

	// The undo is in the history and the rename now shows as undone.
	dialogs.history = [&](wxDialog* dialog) {
		auto list = dynamic_cast<workbench::ui::List*>(dialog->FindWindow("workbench-history-list"));
		rows.clear();
		for (long i = 0; list && i < list->GetItemCount(); ++i) rows.push_back(list->GetItemText(i, 1) + " | " + list->GetItemText(i, 3));
		return wxID_CLOSE;
	};
	Click(page, "workbench-file-history");
	EXPECT_EQ((std::vector<wxString>{"Undo rename | This undid an earlier operation.", "Permanently delete | Permanent deletion cannot be undone.",
	                                 "Rename | Undone"}), rows);
}
}

TEST_F(workbench_home, accounts_are_authorized_from_a_cookie_file_or_a_browser_profile_after_asking) {
	auto config_file = root / "config.json";
	options = std::make_unique<agi::Options>(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
	options->Get("App/Auto/Save")->SetBool(false);
	config::opt = options.get();
	// A cookie file with the site's sign-in cookie and another site's.
	auto file = root / "exported cookies.txt";
	Put(file, "# Netscape HTTP Cookie File\n.bilibili.com\tTRUE\t/\tTRUE\t4102444800\tSESSDATA\tsecret\n"
	          ".example.org\tTRUE\t/\tFALSE\t4102444800\tother\tsite\n");
	// A stand-in yt-dlp that reports its version and exports the same two sites.
	auto bin = root / "bin";
	auto yt = FakeReader(bin, "[ \"$1\" = --version ] && { echo 2026.08.19; exit 0; }\n" + two_sites);
	options->Get("Workbench/Tools/yt-dlp")->SetString(yt.path.string());
	auto profile = root / "browser profile";
	fs::create_directories(profile);
	auto database = Roots::Resolve(paths).database;

	auto frame = Launch();
	InputDialogs dialogs;
	std::vector<wxString> rows;
	wxString status;
	auto read_rows = [&](wxDialog* dialog) {
		auto list = dynamic_cast<workbench::ui::List*>(dialog->FindWindow("workbench-account-list"));
		rows.clear();
		for (long i = 0; list && i < list->GetItemCount(); ++i) {
			wxString row;
			for (int column = 0; column < 7; ++column) row += (column ? " | " : "") + list->GetItemText(i, column);
			rows.push_back(row);
		}
		status = dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-account-status"))->GetLabelText();
		return list;
	};

	// New Bilibili account, then a cookie file kept for this session only.
	dialogs.accounts = [&](wxDialog* dialog) {
		dialogs.single_choices = {0};
		dialogs.name = "main";
		Click(dialog, "workbench-account-new");
		auto list = read_rows(dialog);
		EXPECT_EQ(1, list->GetItemCount());
		SelectItem(list, 0);
		dialogs.directory = file;
		dialogs.single_choices = {1};
		Click(dialog, "workbench-account-import-file");
		read_rows(dialog);
		return wxID_CANCEL;
	};
	Click(frame, "workbench-nav-accounts");
	ASSERT_EQ(1u, rows.size());
	EXPECT_EQ("Bilibili | main | Cookie file | This session | Not checked |  | 1 cookies: bilibili.com", rows[0]);
	EXPECT_TRUE(status.StartsWith("Authorization saved.")) << status;
	for (auto const& row : rows) EXPECT_FALSE(row.Contains("secret"));
	{
		Index index(database);
		EXPECT_TRUE(index.SensitiveFile(file));
	}
	EXPECT_TRUE(Bytes(file).find("example.org") != std::string::npos) << "the imported file is never changed";

	// Reading the browser asks first; declining reads nothing.
	auto read_browser = [&](wxDialog* dialog) {
		auto list = read_rows(dialog);
		SelectItem(list, 0);
		dialogs.single_choices = {1};
		Click(dialog, "workbench-account-read-browser");
		for (int i = 0; i < 200 && dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-account-status"))->GetLabelText()
		     == "Reading the browser profile…"; ++i) { wxYield(); wxMilliSleep(10); }
		read_rows(dialog);
		return wxID_CANCEL;
	};
	dialogs.browser_source = [&](wxDialog* dialog) {
		dialogs.directory = profile;
		Click(dialog, "workbench-browser-profile-folder");
		return wxID_OK;
	};
	dialogs.accounts = read_browser;
	dialogs.consent_answer = wxID_CANCEL;
	fs::remove(bin / "runs.log");
	Click(frame, "workbench-nav-accounts");
	ASSERT_EQ(1u, dialogs.consents.size());
	EXPECT_TRUE(dialogs.consents[0].StartsWith("yt-dlp will read the cookies of every site in the profile Firefox · browser profile."))
		<< dialogs.consents[0];
	EXPECT_TRUE(dialogs.consents[0].Contains("Only the cookies of Bilibili are kept.")) << dialogs.consents[0];
	EXPECT_FALSE(fs::exists(bin / "runs.log")) << "yt-dlp is not even started";

#ifdef _WIN32
	GTEST_SKIP() << "reading the profile uses a POSIX shell stand-in for yt-dlp";
#endif
	// Agreeing with "do not ask again" reads, keeps only the site's cookies and remembers the profile.
	dialogs.consent_answer = wxID_YES;
	dialogs.consent_remember = true;
	Click(frame, "workbench-nav-accounts");
	EXPECT_EQ(2u, dialogs.consents.size());
	EXPECT_TRUE(dialogs.browser_failures.empty()) << (dialogs.browser_failures.empty() ? wxString() : dialogs.browser_failures[0]);
	ASSERT_EQ(1u, rows.size());
	EXPECT_EQ("Bilibili | main | Firefox · browser profile | This session | Not checked |  | 1 cookies: bilibili.com", rows[0]);
	EXPECT_NE(std::string::npos, detail::ReadBytes(bin / "runs.log").find("--cookies-from-browser firefox:" + profile.string()));
	EXPECT_TRUE(fs::is_empty(PrivateArea(database)));
	{
		Index index(database);
		EXPECT_TRUE(index.BrowserConsent("firefox", profile, ""));
	}

	// The next read does not ask; a failed one says why and keeps the earlier authorization.
	Put(yt.path, "#!/bin/sh\n[ \"$1\" = --version ] && { echo 2026.08.19; exit 0; }\n"
	             "echo 'ERROR: could not find firefox cookies database in /x' >&2; exit 1\n");
	fs::permissions(yt.path, fs::perms::owner_all);
	Click(frame, "workbench-nav-accounts");
	EXPECT_EQ(2u, dialogs.consents.size());
	ASSERT_EQ(1u, dialogs.browser_failures.size());
	EXPECT_TRUE(dialogs.browser_failures[0].StartsWith("No cookies were found in this browser profile")) << dialogs.browser_failures[0];
	EXPECT_TRUE(rows[0].Contains("Firefox · browser profile")) << rows[0];

	// Browser Permissions takes the choice back, so the profile asks again.
	dialogs.multi_choice = [](wxArrayInt& picked) { picked.Add(0); };
	dialogs.accounts = [&](wxDialog* dialog) {
		Click(dialog, "workbench-browser-permissions-button");
		read_rows(dialog);
		return wxID_CANCEL;
	};
	Click(frame, "workbench-nav-accounts");
	EXPECT_EQ("1 browser profile will ask again.", status);
	Index index(database);
	EXPECT_FALSE(index.BrowserConsent("firefox", profile, ""));
}

TEST(workbench_downloads, progress_details_and_errors_are_read_from_yt_dlp_output) {
	auto p = ParseDownloadLine("[wb-progress] 1048576 4194304 NA 524288.5 6");
	ASSERT_TRUE(p.progress);
	EXPECT_EQ(1048576, p.progress->downloaded);
	EXPECT_EQ(4194304, p.progress->total);
	EXPECT_FALSE(p.progress->estimated);
	EXPECT_DOUBLE_EQ(524288.5, p.progress->speed);
	EXPECT_EQ(6, p.progress->eta);
	auto estimate = ParseDownloadLine("[wb-progress] 10 NA 2000.0 NA NA");
	EXPECT_EQ(2000, estimate.progress->total);
	EXPECT_TRUE(estimate.progress->estimated);
	EXPECT_EQ(-1, estimate.progress->eta);
	auto post = ParseDownloadLine("[wb-process] started FFmpegMerger");
	EXPECT_EQ(DownloadProgress::Processing, post.progress->phase);
	EXPECT_EQ("FFmpegMerger", post.progress->processor);
	auto info = ParseDownloadLine("[wb-info] BiliBili\tBV1xx411c7mD\tmp4\t标题 with\ttab");
	ASSERT_TRUE(info.info);
	EXPECT_EQ("BV1xx411c7mD", info.info->id);
	EXPECT_EQ("标题 with\ttab", info.info->title);
	EXPECT_EQ("/s/media.mp4", *ParseDownloadLine("[wb-file] /s/media.mp4").file);
	EXPECT_FALSE(ParseDownloadLine("[download] 10% of 1MiB").progress);

	using P = DownloadProblem;
	auto classify = [](std::string line) { return ClassifyDownloadErrors({"WARNING: x", line}); };
	EXPECT_EQ(P::None, ClassifyDownloadErrors({"WARNING: only a warning"}));
	EXPECT_EQ(P::Network, classify("ERROR: [youtube] abc: Unable to download webpage: <urlopen error timed out>"));
	EXPECT_EQ(P::Network, classify("ERROR: unable to download video data: HTTP Error 503: Service Unavailable"));
	EXPECT_EQ(P::SignIn, classify("ERROR: [youtube] abc: Sign in to confirm you're not a bot. Use --cookies-from-browser"));
	EXPECT_EQ(P::SignIn, classify("ERROR: [BiliBili] 1: This video is for members only"));
	EXPECT_EQ(P::Unavailable, classify("ERROR: [youtube] abc: Private video"));
	EXPECT_EQ(P::Unsupported, classify("ERROR: Unsupported URL: https://example.org/"));
	EXPECT_EQ(P::Space, classify("ERROR: unable to write data: [Errno 28] No space left on device"));
	EXPECT_EQ(P::Tool, classify("ERROR: Postprocessing: ffprobe and ffmpeg not found"));
	EXPECT_EQ(P::Failed, classify("ERROR: something new"));
	EXPECT_EQ(P::SignIn, ClassifyDownloadErrors({"ERROR: timed out", "ERROR: Sign in to confirm your age"}));
	EXPECT_EQ("network", DownloadProblemId(P::Network));
	EXPECT_EQ(P::SignIn, ParseDownloadProblem("sign_in"));
	EXPECT_EQ("ERROR: https://example.org/a?… failed", RedactLine("ERROR: https://example.org/a?token=SECRET failed"));
}

TEST(workbench_downloads, addresses_archive_names_and_folders_are_checked) {
	EXPECT_EQ("bilibili", CheckAddress(" https://www.bilibili.com/video/BV1xx?p=2 ").site);
	EXPECT_EQ("youtube", CheckAddress("https://youtu.be/abc").site);
	EXPECT_EQ("niconico", CheckAddress("https://www.nicovideo.jp/watch/sm9").site);
	EXPECT_EQ("", CheckAddress("http://example.org/v").site);
	EXPECT_EQ("", CheckAddress("https://evilbilibili.com/v").site);
	for (auto bad : {"", "ftp://x/y", "file:///etc/passwd", "https://a b/", "https://x/\nhttps://y/", "https://user:pw@bilibili.com/",
	                 "javascript:alert(1)", "https:///nohost"})
		EXPECT_THROW(CheckAddress(bad), std::runtime_error) << bad;

	ArchiveFields f{"02", "片名: 第二话?", "Bilibili", "BV1xx", "系列甲"};
	auto const pattern = std::string("E{episode} - {title} [{site}-{id}]");
	EXPECT_EQ("E02 - 片名_ 第二话_ [Bilibili-BV1xx].mp4", ArchiveName(pattern, f, "mp4"));
	auto single = f; single.episode.clear(); single.series.clear();
	EXPECT_EQ("片名_ 第二话_ [Bilibili-BV1xx].mkv", ArchiveName(pattern, single, "mkv"));
	auto bare = single; bare.title.clear();
	EXPECT_EQ("[Bilibili-BV1xx].webm", ArchiveName(pattern, bare, "webm"));
	EXPECT_EQ("_CON.mp4", ArchiveName("{title}", {"", "CON", "", "", ""}, "mp4"));
	auto long_name = ArchiveName("{title}", {"", std::string(100, 'x') + std::string(100, '\xE5') , "", "", ""}, "mp4");
	EXPECT_LE(long_name.size(), 184u);
	EXPECT_EQ(Path("video/Bilibili"), ArchiveFolder(Path("video"), ArchiveRule::Platform, f));
	EXPECT_EQ(Path("video/系列甲"), ArchiveFolder(Path("video"), ArchiveRule::Series, f));
	EXPECT_EQ(Path("video/系列甲/02"), ArchiveFolder(Path("video"), ArchiveRule::Episode, f));
	EXPECT_THROW(ArchiveFolder(Path("video"), ArchiveRule::Episode, single), std::runtime_error);

	auto cookies = ParseCookieFile("# Netscape HTTP Cookie File\n"
		".bilibili.com\tTRUE\t/\tTRUE\t0\tSESSDATA\ts1\n"
		"www.bilibili.com\tFALSE\t/\tFALSE\t0\thostonly\th\n"
		".bilibili.com\tTRUE\t/x/\tFALSE\t0\tpathed\tp\n");
	EXPECT_EQ("SESSDATA=s1; pathed=p", CookieHeader(cookies, "https://api.bilibili.com/x/web-interface/nav"));
	EXPECT_EQ("hostonly=h", CookieHeader(cookies, "http://www.bilibili.com/"));
	EXPECT_EQ("", CookieHeader(cookies, "https://bilibili.com.example/"));
}

TEST(workbench_downloads, each_site_is_checked_for_a_sign_in_without_following_redirects) {
	auto bili = *FindSite("bilibili"), yt = *FindSite("youtube"), nico = *FindSite("niconico");
	auto cookies = ParseCookieFile("# Netscape HTTP Cookie File\n.bilibili.com\tTRUE\t/\tTRUE\t0\tSESSDATA\ts1\n");
	std::vector<WebRequest> sent;
	auto answer = [&](WebResponse response) {
		return [&, response](WebRequest const& r, std::stop_token) { sent.push_back(r); return response; };
	};
	EXPECT_EQ(SignIn::SignedIn, CheckSignIn(bili, cookies, answer({200, "{\"code\":0,\"data\":{\"isLogin\":true}}", "", ""})).result);
	ASSERT_EQ(1u, sent.size());
	EXPECT_EQ("https://api.bilibili.com/x/web-interface/nav", sent[0].url);
	EXPECT_EQ("SESSDATA=s1", sent[0].cookie_header);
	EXPECT_EQ(SignIn::SignedOut, CheckSignIn(bili, cookies, answer({200, "{\"code\":-101,\"data\":{\"isLogin\":false}}", "", ""})).result);
	auto offline = CheckSignIn(bili, cookies, answer({0, "", "", "Could not resolve host"}));
	EXPECT_EQ(SignIn::Unknown, offline.result);
	EXPECT_FALSE(offline.answered);
	EXPECT_EQ(SignIn::Unknown, CheckSignIn(bili, cookies, answer({412, "blocked", "", ""})).result);
	// Cookies of another site are never sent: the check does not even ask.
	auto before = sent.size();
	EXPECT_EQ(SignIn::SignedOut, CheckSignIn(yt, cookies, answer({200, "", "", ""})).result);
	EXPECT_EQ(before, sent.size());

	EXPECT_EQ(SignIn::SignedOut, ReadSignIn(yt, {303, "", "https://accounts.google.com/ServiceLogin?continue=x", ""}).result);
	EXPECT_EQ(SignIn::SignedIn, ReadSignIn(yt, {200, "ytcfg.set({\"LOGGED_IN\":true})", "", ""}).result);
	EXPECT_EQ(SignIn::SignedIn, ReadSignIn(nico, {200, "{\"meta\":{\"status\":200},\"data\":{\"user\":{\"id\":1}}}", "", ""}).result);
	EXPECT_EQ(SignIn::SignedOut, ReadSignIn(nico, {401, "{\"meta\":{\"status\":401}}", "", ""}).result);
	EXPECT_EQ("6", SignInRequest(nico, {}).headers.at(0).second);
}

namespace {
// A stand-in yt-dlp for downloads: it records its arguments, input and cookie file, then behaves as told. The
// staging folder is the first --paths value; the file it writes there is media.<ext>.
ToolSet FakeDownloader(Path const& folder, std::string const& behaviour) {
	fs::create_directories(folder);
	auto path = folder / "yt-dlp";
	Put(path, "#!/bin/sh\n"
		"[ \"$1\" = --version ] && { echo 2026.08.19; exit 0; }\n"
		"log=\"" + (folder / "runs.log").string() + "\"\n"
		"echo \"ARGS $*\" >> \"$log\"\n"
		"read url; echo \"URL $url\" >> \"$log\"\n"
		"stage=''; cookies=''; prev=''\n"
		"for a in \"$@\"; do\n"
		"  [ \"$prev\" = --paths ] && [ -z \"$stage\" ] && stage=$a\n"
		"  [ \"$prev\" = --cookies ] && cookies=$a\n"
		"  prev=$a\n"
		"done\n"
		"[ -n \"$cookies\" ] && { echo \"COOKIES $(cut -f6 \"$cookies\" | grep -v '^#' | tr '\\n' ' ')\" >> \"$log\"; echo \"COOKIEFILE $cookies\" >> \"$log\"; }\n"
		+ behaviour + "\n");
	fs::permissions(path, fs::perms::owner_all);
	ToolSet tools;
	tools.yt_dlp.tool = Tool::YtDlp;
	tools.yt_dlp.path = path;
	tools.yt_dlp.version = "2026.08.19";
	return tools;
}
std::string const downloads_ok =
	"printf '[wb-info] BiliBili\\tBV1ab\\tmp4\\t第二话\\n'\n"
	"printf '[wb-progress] 512 1024 NA 100.0 5\\n'\n"
	"printf '[wb-process] started FFmpegMerger\\n'\n"
	"printf 'video bytes' > \"$stage/media.mp4\"\n"
	"echo \"[wb-file] $stage/media.mp4\"\n";
}

TEST_F(workbench_storage, a_download_is_run_archived_by_its_rule_and_registered_in_its_project) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	auto series = Create(root, "系列甲", Kind::Series, DefaultFolders(Kind::Series));
	auto project = CreateEpisodeProject(series, "第二集", folders);
	Index index(root / "machine" / "workbench.sqlite");
	index.Remember(series);
	index.Remember(project);
	series = index.AddEpisode(series, project, "02");
	DownloadEnvironment env;
	env.tools = FakeDownloader(root / "bin", downloads_ok);
	env.private_area = PrivateArea(root / "machine" / "workbench.sqlite");
	DownloadRequest request;
	request.project_id = project.id;
	request.url = "https://www.bilibili.com/video/BV1ab?token=SECRET";
	request.rule = "episode";
	auto id = index.QueueDownload(request);
	EXPECT_EQ((std::vector<std::string>{id}), index.ReadyDownloads(0));
	auto claim = index.ClaimDownload(id, 0);
	ASSERT_TRUE(claim);
	EXPECT_FALSE(index.ClaimDownload(id, 0)) << "an attempt is claimed once";
	std::vector<DownloadProgress> seen;
	auto ended = RunDownload(index, *claim, env, [&](std::string const&, DownloadProgress const& p) { seen.push_back(p); });
	EXPECT_EQ("archiving", ended.state) << ended.reason;
	EXPECT_EQ("downloaded", ended.stage);
	EXPECT_EQ("第二话", ended.title);
	EXPECT_EQ("BV1ab", ended.source_id);
	ASSERT_EQ(2u, seen.size());
	EXPECT_EQ(512, seen[0].downloaded);
	EXPECT_EQ(DownloadProgress::Processing, seen[1].phase);
	auto log = detail::ReadBytes(root / "bin" / "runs.log");
	EXPECT_NE(std::string::npos, log.find("URL https://www.bilibili.com/video/BV1ab?token=SECRET")) << "the address goes by stdin";
	EXPECT_EQ(std::string::npos, log.substr(0, log.find('\n')).find("SECRET")) << "and never in the arguments";
	EXPECT_NE(std::string::npos, log.find("--ignore-config --no-plugin-dirs --no-cache-dir --batch-file -"));
	EXPECT_EQ(std::string::npos, log.find("COOKIES")) << "an anonymous download has no cookies";

	EXPECT_EQ((std::vector<std::string>{id}), index.ReadyDownloads(0));
	auto done = index.ArchiveDownload(id);
	EXPECT_EQ("succeeded", done.state) << done.reason;
	EXPECT_EQ("registered", done.stage);
	EXPECT_EQ(Path("video/系列甲/02/E02 - 第二话 [Bilibili-BV1ab].mp4"), done.archived);
	EXPECT_EQ("video bytes", Bytes(project.root / done.archived));
	EXPECT_FALSE(fs::exists(index.DownloadFolder(id)));
	auto outputs = index.Outputs(id);
	ASSERT_EQ(1u, outputs.size());
	EXPECT_EQ("registered", outputs[0].stage);
	EXPECT_TRUE(detail::RegisteredPath(Open(project.root), done.archived));
	EXPECT_TRUE(index.ReadyDownloads(0).empty());

	// A second download of the same item keeps both files.
	auto again = index.QueueDownload(request);
	RunDownload(index, *index.ClaimDownload(again, 0), env);
	EXPECT_EQ(Path("video/系列甲/02/E02 - 第二话 [Bilibili-BV1ab] (2).mp4"), index.ArchiveDownload(again).archived);

	// Rules a project without a series cannot use stop at archiving and say why; the file stays downloaded.
	auto single = Create(root, "单独项目", Kind::Project, folders);
	index.Remember(single);
	request.project_id = single.id;
	auto lone = index.QueueDownload(request);
	RunDownload(index, *index.ClaimDownload(lone, 0), env);
	EXPECT_THROW(index.ArchiveDownload(lone), std::runtime_error);
	auto waiting = index.GetDownload(lone);
	EXPECT_EQ("needs_attention", waiting.state);
	EXPECT_NE(std::string::npos, waiting.reason.find("not an episode")) << waiting.reason;
	EXPECT_TRUE(fs::exists(waiting.staged));
}

TEST_F(workbench_storage, a_download_without_a_project_waits_in_the_inbox_until_one_is_chosen) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	Index index(root / "machine" / "workbench.sqlite");
	DownloadEnvironment env;
	env.tools = FakeDownloader(root / "bin", downloads_ok);
	env.private_area = PrivateArea(root / "machine" / "workbench.sqlite");
	auto id = index.QueueDownload({"", "https://www.bilibili.com/video/BV1ab"});
	auto ended = RunDownload(index, *index.ClaimDownload(id, 0), env);
	EXPECT_EQ("awaiting_assignment", ended.state);
	EXPECT_TRUE(detail::ContainsPath(index.InboxFolder(id), ended.staged)) << ended.staged;
	EXPECT_FALSE(fs::exists(index.DownloadFolder(id)));
	EXPECT_TRUE(index.ReadyDownloads(0).empty()) << "nothing to do until a project is chosen";
	auto project = Create(root, "项目", Kind::Project, folders);
	index.Remember(project);
	EXPECT_THROW(index.AssignDownload(id, project.id, "nonsense"), std::runtime_error);
	index.AssignDownload(id, project.id, "platform");
	auto done = index.ArchiveDownload(id);
	EXPECT_EQ("succeeded", done.state) << done.reason;
	EXPECT_EQ(Path("video/Bilibili/第二话 [Bilibili-BV1ab].mp4"), done.archived);
	EXPECT_FALSE(fs::exists(index.InboxFolder(id)));
	EXPECT_EQ(project.id, done.project_id);
}

TEST_F(workbench_storage, cancelling_at_download_completion_reclaims_only_that_tasks_files) {
	auto database = root / "machine" / "workbench.sqlite";
	Index index(database);
	auto other = index.QueueDownload({"", "https://example.org/other.mp4"});
	auto other_inbox = index.InboxFolder(other);
	fs::create_directories(other_inbox);
	Put(other_inbox / "other.mp4", "other video");
	auto id = index.QueueDownload({"", "https://example.org/movie.mp4"});
	auto staging = index.DownloadFolder(id);
	auto inbox = index.InboxFolder(id);
	auto file = staging / "media.mp4";
	auto prepare = [&] {
		fs::create_directories(staging);
		Put(file, "video");
		auto claim = index.ClaimDownload(id, 0);
		if (claim) index.SetDownloadPhase(*claim, "verifying");
		return claim;
	};
	DownloadEnd end;
	end.file = file;
	auto claim = prepare();
	ASSERT_TRUE(claim);
	Index cancel(database);
	EXPECT_EQ("verifying", cancel.CancelDownload(id).state);
	auto cancelled = index.FinishDownload(*claim, end);
	EXPECT_EQ("cancelled", cancelled.state);
	EXPECT_EQ("none", cancelled.stage);
	EXPECT_TRUE(cancelled.staged.empty());
	EXPECT_FALSE(fs::exists(staging));
	EXPECT_FALSE(fs::exists(inbox));

	cancel.RetryDownload(id);
	EXPECT_EQ("queued", index.GetDownload(id).state);
	claim = prepare();
	ASSERT_TRUE(claim);
	auto complete = index.FinishDownload(*claim, end);
	EXPECT_EQ("awaiting_assignment", complete.state);
	EXPECT_EQ(inbox / "media.mp4", complete.staged);
	EXPECT_EQ("video", Bytes(complete.staged));
	EXPECT_EQ("cancelled", cancel.CancelDownload(id).state);
	EXPECT_FALSE(fs::exists(inbox));

	cancel.RetryDownload(id);
	claim = prepare();
	ASSERT_TRUE(claim);
	Put(staging / "sidecar", "partial data");
	fs::create_directories(inbox);
	fs::rename(file, inbox / "media.mp4");
	index.RecoverDownloads();
	EXPECT_EQ("interrupted", index.GetDownload(id).state);
	EXPECT_FALSE(fs::exists(inbox));
	EXPECT_EQ("partial data", Bytes(staging / "sidecar"));
	cancel.RetryDownload(id);
	claim = prepare();
	ASSERT_TRUE(claim);
	auto retried = index.FinishDownload(*claim, end);
	EXPECT_EQ("awaiting_assignment", retried.state);
	EXPECT_FALSE(fs::exists(staging));
	EXPECT_EQ("video", Bytes(retried.staged));
	EXPECT_EQ("cancelled", cancel.CancelDownload(id).state);

	cancel.RetryDownload(id);
	claim = prepare();
	ASSERT_TRUE(claim);
	EXPECT_EQ("verifying", cancel.CancelDownload(id).state);
	index.RecoverDownloads();
	EXPECT_EQ("cancelled", index.GetDownload(id).state);
	EXPECT_FALSE(fs::exists(staging));
	EXPECT_FALSE(fs::exists(inbox));
	EXPECT_EQ("other video", Bytes(other_inbox / "other.mp4"));
}

TEST_F(workbench_storage, a_download_with_an_account_is_checked_with_the_site_first_and_never_falls_back) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	auto file = root / "machine" / "workbench.sqlite";
	Index index(file);
	FakeKeychain keychain;
	auto account = index.CreateAccount("bilibili", "主账号");
	auto cookies = ParseCookieFile("# Netscape HTTP Cookie File\n.bilibili.com\tTRUE\t/\tTRUE\t4102444800\tSESSDATA\tsecret-value\n");
	index.StoreCredential(account.id, cookies, AuthSource::File, Persistence::Session, "", keychain.Keeper());
	DownloadEnvironment env;
	env.tools = FakeDownloader(root / "bin", downloads_ok);
	env.private_area = PrivateArea(file);
	env.keeper = keychain.Keeper();
	bool signed_in = false;
	std::vector<std::string> headers;
	env.fetch = [&](WebRequest const& r, std::stop_token) {
		headers.push_back(r.cookie_header);
		return WebResponse{200, signed_in ? "{\"isLogin\":true}" : "{\"isLogin\":false}", "", ""};
	};
	// An account's cookies only go to its own site.
	EXPECT_THROW(index.QueueDownload({"", "https://www.youtube.com/watch?v=x", account.id}), std::runtime_error);
	auto id = index.QueueDownload({"", "https://www.bilibili.com/video/BV1ab", account.id});

	auto ended = RunDownload(index, *index.ClaimDownload(id, 0), env);
	EXPECT_EQ("needs_attention", ended.state);
	EXPECT_EQ("sign_in", ended.problem);
	EXPECT_NE(std::string::npos, ended.reason.find("not signed in")) << ended.reason;
	EXPECT_FALSE(fs::exists(root / "bin" / "runs.log")) << "nothing is downloaded, with or without the account";
	EXPECT_EQ(AccountState::Expired, index.GetAccount(account.id).state);
	EXPECT_EQ((std::vector<std::string>{"SESSDATA=secret-value"}), headers);

	signed_in = true;
	index.RetryDownload(id);
	ended = RunDownload(index, *index.ClaimDownload(id, 0), env);
	EXPECT_EQ("awaiting_assignment", ended.state) << ended.reason;
	EXPECT_EQ(AccountState::Validated, index.GetAccount(account.id).state);
	auto log = detail::ReadBytes(root / "bin" / "runs.log");
	EXPECT_NE(std::string::npos, log.find("COOKIES SESSDATA ")) << log;
	auto at = log.find("COOKIEFILE ") + 11;
	auto copy = Path(log.substr(at, log.find('\n', at) - at));
	EXPECT_TRUE(detail::ContainsPath(env.private_area, copy));
	EXPECT_FALSE(fs::exists(copy)) << "the private copy is gone once the attempt ends";
	EXPECT_TRUE(fs::is_empty(env.private_area));
	EXPECT_EQ(std::string::npos, log.find("secret-value"));

	// Unreachable site: a network problem, retried later rather than run without the account.
	auto second = index.QueueDownload({"", "https://www.bilibili.com/video/BV2", account.id});
	env.fetch = [](WebRequest const&, std::stop_token) { return WebResponse{0, "", "", "Could not resolve host"}; };
	ended = RunDownload(index, *index.ClaimDownload(second, 0), env);
	EXPECT_EQ("queued", ended.state);
	EXPECT_EQ("network", ended.problem);
	EXPECT_EQ(1, ended.retries);

	// A cleared account stops its downloads before anything runs.
	index.ClearCredential(account.id, keychain.Keeper());
	auto third = index.QueueDownload({"", "https://www.bilibili.com/video/BV3", account.id});
	ended = RunDownload(index, *index.ClaimDownload(third, 0), env);
	EXPECT_EQ("needs_attention", ended.state);
	EXPECT_EQ("sign_in", ended.problem);
}

TEST_F(workbench_storage, download_failures_are_retried_only_for_the_network_and_cancelling_ends_the_tool) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	auto file = root / "machine" / "workbench.sqlite";
	Index index(file);
	DownloadEnvironment env;
	env.private_area = PrivateArea(file);
	auto run = [&](std::string const& name, std::string const& behaviour, std::string const& id) {
		env.tools = FakeDownloader(root / name, behaviour);
		auto claim = index.ClaimDownload(id, 1LL << 40);
		EXPECT_TRUE(claim) << name;
		return claim ? RunDownload(index, *claim, env) : DownloadTask{};
	};
	auto id = index.QueueDownload({"", "https://www.youtube.com/watch?v=abc"});
	std::string const offline = "echo 'ERROR: [youtube] abc: Unable to download webpage: timed out' >&2; exit 1";
	for (int i = 1; i <= 3; ++i) {
		auto ended = run("net" + std::to_string(i), offline, id);
		EXPECT_EQ("queued", ended.state);
		EXPECT_EQ(i, ended.retries);
		EXPECT_GT(ended.retry_at, detail::Now());
		EXPECT_TRUE(index.ReadyDownloads(detail::Now()).empty()) << "it waits before trying again";
	}
	auto ended = run("net4", offline, id);
	EXPECT_EQ("failed", ended.state);
	EXPECT_EQ("network", ended.problem);
	EXPECT_EQ("ERROR: [youtube] abc: Unable to download webpage: timed out", ended.reason);
	EXPECT_EQ(4, ended.attempts);
	index.RetryDownload(id);
	EXPECT_EQ("queued", index.GetDownload(id).state);
	EXPECT_EQ(0, index.GetDownload(id).retries);

	ended = run("bot", "echo \"ERROR: [youtube] abc: Sign in to confirm you're not a bot\" >&2; exit 1", id);
	EXPECT_EQ("needs_attention", ended.state);
	EXPECT_EQ("sign_in", ended.problem);
	index.RetryDownload(id);
	ended = run("gone", "echo 'ERROR: [youtube] abc: Private video' >&2; exit 1", id);
	EXPECT_EQ("failed", ended.state);
	EXPECT_EQ("unavailable", ended.problem);
	index.RetryDownload(id);
	ended = run("nofile", "exit 0", id);
	EXPECT_EQ("failed", ended.state);
	EXPECT_NE(std::string::npos, ended.reason.find("did not name")) << ended.reason;
	index.RetryDownload(id);
	ended = run("outside", "printf x > " + (root / "elsewhere.mp4").string() + "; echo '[wb-file] " + (root / "elsewhere.mp4").string() + "'", id);
	EXPECT_EQ("failed", ended.state) << "a file outside the download folder is not taken";

	// Cancelling a running download ends the tool and removes its partial files; it is not retried.
	index.RetryDownload(id);
	env.tools = FakeDownloader(root / "slow", "printf '[wb-progress] 1 100 NA 1 1\\n'; printf part > \"$stage/media.mp4.part\"; sleep 30");
	auto claim = index.ClaimDownload(id, 0);
	std::stop_source stop;
	std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(500)); index.CancelDownload(id); stop.request_stop(); });
	auto started = std::chrono::steady_clock::now();
	ended = RunDownload(index, *claim, env, {}, stop.get_token());
	later.join();
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));
	EXPECT_EQ("cancelled", ended.state);
	EXPECT_FALSE(fs::exists(index.DownloadFolder(id)));
	EXPECT_TRUE(index.ReadyDownloads(0).empty());

	// A queued one is cancelled at once; a crash leaves running attempts interrupted, to be started again.
	auto queued = index.QueueDownload({"", "https://www.youtube.com/watch?v=q"});
	EXPECT_EQ("cancelled", index.CancelDownload(queued).state);
	auto crashed = index.QueueDownload({"", "https://www.youtube.com/watch?v=c"});
	auto lost = index.ClaimDownload(crashed, 0);
	index.SetDownloadPhase(*lost, "running");
	index.RecoverDownloads();
	EXPECT_EQ("interrupted", index.GetDownload(crashed).state);
	index.RetryDownload(crashed);
	EXPECT_EQ("queued", index.GetDownload(crashed).state);
}

TEST_F(workbench_home, the_download_center_downloads_into_a_project_or_the_inbox_and_offers_the_editor) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	auto config_file = root / "config.json";
	options = std::make_unique<agi::Options>(config_file, GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP);
	options->Get("App/Auto/Save")->SetBool(false);
	config::opt = options.get();
	auto tools = FakeDownloader(root / "bin", downloads_ok);
	options->Get("Workbench/Tools/yt-dlp")->SetString(tools.yt_dlp.path.string());
	auto project = Create(root, "下载项目", Kind::Project, folders);
	auto database = Roots::Resolve(paths).database;
	auto frame = Launch();
	InputDialogs dialogs;
	dialogs.directory = project.root;
	Click(frame, "workbench-open-project");
	Click(frame, "workbench-nav-downloads");
	auto center = dynamic_cast<wxDialog*>(wxWindow::FindWindowByName("workbench-downloads"));
	ASSERT_NE(nullptr, center);
	auto list = dynamic_cast<workbench::ui::List*>(center->FindWindow("workbench-download-list"));
	auto add = [&](wxString const& urls, wxString const& target) {
		dialogs.download_new = [&, urls, target](wxDialog* dialog) {
			dynamic_cast<workbench::ui::TextInput*>(dialog->FindWindow("workbench-download-urls"))->SetValue(urls);
			auto choice = dynamic_cast<workbench::ui::Choice*>(dialog->FindWindow("workbench-download-target"));
			EXPECT_NE(wxNOT_FOUND, choice->FindString(target)) << target;
			choice->SetSelection(choice->FindString(target));
			return wxID_OK;
		};
		Click(center, "workbench-download-add");
	};
	auto state = [&](long row) { return list->GetItemText(row, 2); };

	add("https://www.bilibili.com/video/BV1ab\nnot an address", "下载项目");
	EXPECT_TRUE(dynamic_cast<wxStaticText*>(center->FindWindow("workbench-download-status"))->GetLabelText().StartsWith("1 download added."));
	auto all = [&] { return Index(database).Downloads(); };
	ASSERT_EQ(1u, all().size());
	auto first = all()[0].id;
	ASSERT_TRUE(WaitFor([&] { return Index(database).GetDownload(first).state == "succeeded"; })) << Index(database).GetDownload(first).reason;
	auto done = Index(database).GetDownload(first);
	EXPECT_EQ(Path("video/Bilibili/第二话 [Bilibili-BV1ab].mp4"), done.archived);
	EXPECT_TRUE(fs::exists(project.root / done.archived));
	ASSERT_TRUE(WaitFor([&] { return list->GetItemCount() == 1 && state(0) == "Completed"; }));
	EXPECT_EQ("第二话", list->GetItemText(0, 0));
	EXPECT_EQ("下载项目", list->GetItemText(0, 1));
	auto info = dynamic_cast<wxInfoBar*>(center->FindWindow("workbench-download-info"));
	ASSERT_TRUE(WaitFor([&] { return info->IsShown(); }));
	SelectItem(list, 0);
	EXPECT_TRUE(center->FindWindow("workbench-download-editor")->IsEnabled());
	EXPECT_FALSE(center->FindWindow("workbench-download-cancel")->IsEnabled());

	// Without a project the file waits in the Inbox until one is chosen.
	add("https://www.bilibili.com/video/BV2cd", "Inbox (choose a project later)");
	std::string second;
	for (auto const& t : all()) if (t.id != first) second = t.id;
	ASSERT_TRUE(WaitFor([&] { return Index(database).GetDownload(second).state == "awaiting_assignment"; }));
	ASSERT_TRUE(WaitFor([&] { return list->GetItemCount() == 2 && state(0) == "Downloaded, waiting for a project"; }));
	EXPECT_EQ("Inbox", list->GetItemText(0, 1));
	SelectItem(list, 0);
	EXPECT_TRUE(center->FindWindow("workbench-download-assign")->IsEnabled());
	dialogs.single_choices = {0, 0};
	Click(center, "workbench-download-assign");
	ASSERT_TRUE(WaitFor([&] { return Index(database).GetDownload(second).state == "succeeded"; })) << Index(database).GetDownload(second).reason;
	EXPECT_EQ(Path("video/Bilibili/第二话 [Bilibili-BV1ab] (2).mp4"), Index(database).GetDownload(second).archived);
	EXPECT_EQ(project.id, Index(database).GetDownload(second).project_id);
	center->Close();
	WorkbenchDownloadQueue::ShutdownAll();
}

TEST_F(workbench_storage, an_interrupted_archive_takes_up_the_file_it_moved_and_a_restart_cleans_what_finished) {
#ifdef _WIN32
	GTEST_SKIP() << "the stand-in for yt-dlp is a POSIX shell script";
#endif
	auto project = Create(root, "项目", Kind::Project, folders);
	auto file = root / "machine" / "workbench.sqlite";
	Index index(file);
	index.Remember(project);
	DownloadEnvironment env;
	env.tools = FakeDownloader(root / "bin", downloads_ok);
	env.private_area = PrivateArea(file);
	auto id = index.QueueDownload({project.id, "https://www.bilibili.com/video/BV1ab"});
	RunDownload(index, *index.ClaimDownload(id, 0), env);
	// The file reaches the project, then the run stops before the library records it.
	{
		FileHooks hooks;
		hooks.hooks.step = [](std::string_view step) { if (step == "download_moved") throw std::runtime_error("power cut"); };
		EXPECT_THROW(index.ArchiveDownload(id), std::runtime_error);
	}
	auto moved = Path("video/Bilibili/第二话 [Bilibili-BV1ab].mp4");
	EXPECT_TRUE(fs::exists(project.root / moved));
	EXPECT_EQ("needs_attention", index.GetDownload(id).state);
	index.RetryDownload(id);
	EXPECT_EQ("archiving", index.GetDownload(id).state) << "the downloaded file is not fetched again";
	auto done = index.ArchiveDownload(id);
	EXPECT_EQ("succeeded", done.state) << done.reason;
	EXPECT_EQ(moved, done.archived) << "the file already there is taken, not copied a second time";
	size_t files = 0;
	for (auto const& entry : fs::recursive_directory_iterator(project.root / "video")) files += entry.is_regular_file();
	EXPECT_EQ(1u, files);

	// Folders of finished downloads go at the next start; those of a download that can go on stay.
	fs::create_directories(index.DownloadFolder(id) / "parts");
	auto waiting = index.QueueDownload({project.id, "https://www.bilibili.com/video/BV2"});
	fs::create_directories(index.DownloadFolder(waiting));
	Put(index.DownloadFolder(waiting) / "media.mp4.part", "half");
	fs::create_directories(root / "machine" / "downloads" / detail::NewId());
	EXPECT_EQ(2, index.CleanDownloadFolders());
	EXPECT_FALSE(fs::exists(index.DownloadFolder(id)));
	EXPECT_TRUE(fs::exists(index.DownloadFolder(waiting) / "media.mp4.part"));
}

TEST_F(workbench_storage, moves_between_drives_report_progress_and_a_cancelled_one_leaves_everything_in_place) {
	FileHooks hooks;
	hooks.hooks.same_volume = [](Path const&, Path const&) { return false; };
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "video/a.mkv", "a");
	Put(project.root / "video/b.mkv", "b");
	fs::create_directories(root / "dest");
	Index index(root / "workbench.sqlite");
	index.Remember(project);
	auto preview = PreviewFolderMove(project, root / "dest");
	ASSERT_TRUE(preview.across_volumes);
	std::stop_source stop;
	std::vector<std::pair<int64_t, int64_t>> seen;
	// Stopped after the first file: nothing moves, and no copy is left behind.
	EXPECT_THROW(index.MoveFolder(preview, stop.get_token(), [&](int64_t done, int64_t total) {
		seen.emplace_back(done, total);
		if (done == 1) stop.request_stop();
	}), agi::UserCancelException);
	EXPECT_TRUE(fs::exists(project.root / "video/a.mkv"));
	EXPECT_TRUE(fs::is_empty(root / "dest"));
	EXPECT_EQ(project.root, index.RegisteredLocation(project.id).root);
	ASSERT_FALSE(seen.empty());
	EXPECT_EQ(0, seen.front().first);
	EXPECT_LE(3, seen.front().second);

	seen.clear();
	auto moved = index.MoveFolder(preview, {}, [&](int64_t done, int64_t total) { seen.emplace_back(done, total); });
	EXPECT_EQ(Path(root / "dest/Alpha"), moved.moved.root);
	EXPECT_EQ(seen.back().second, static_cast<int64_t>(seen.size()));

	// A move of files inside a project between drives stops the same way.
	auto current = Open(moved.moved.root);
	std::stop_source halt;
	halt.request_stop();
	EXPECT_THROW(index.MoveEntry(current, "video", "audio", NameConflict::Skip, {}, halt.get_token()), agi::UserCancelException);
	EXPECT_TRUE(fs::exists(current.root / "video/b.mkv"));
	EXPECT_FALSE(fs::exists(current.root / "audio/video"));
}

namespace {
std::set<std::string> ExcludedPaths(BackupPlan const& plan, std::string const& reason) {
	std::set<std::string> paths;
	for (auto const& item : plan.excluded) if (item.reason == reason) paths.insert(item.path);
	return paths;
}
std::set<std::string> PlannedPaths(BackupPlan const& plan) {
	std::set<std::string> paths;
	for (auto const& file : plan.files) paths.insert(file.path);
	return paths;
}
}

TEST_F(workbench_storage, a_full_backup_leaves_video_out_unless_asked_and_restores_as_a_separate_registered_copy) {
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/ep.ass", "[Script Info]\n");
	Put(project.root / "video/ep.mkv", std::string(1000, 'v'));
	Put(project.root / "audio/ep.flac", "flac");
	Put(project.root / "video/.aegisub-1234.tmp", "half");
	Put(project.root / "video/clip.mp4.part", "half");
	project = Rename(project, "Alpha 2");
	fs::create_directories(project.root / "elsewhere/.aeg");
	Put(project.root / "elsewhere/.aeg/project.json", "{}");
	fs::create_directories(root / "out");
	Index index(root / "machine/workbench.sqlite");
	index.Remember(project);

	auto plan = PlanBackup(project, {});
	EXPECT_EQ((std::set<std::string>{".aeg/project.json", "audio/ep.flac", "subtitles/ep.ass"}), PlannedPaths(plan));
	EXPECT_EQ((std::set<std::string>{"video/ep.mkv"}), ExcludedPaths(plan, "video"));
	EXPECT_EQ((std::set<std::string>{"video/.aegisub-1234.tmp", "video/clip.mp4.part"}), ExcludedPaths(plan, "unfinished"));
	EXPECT_EQ((std::set<std::string>{".aeg/backups"}), ExcludedPaths(plan, "snapshots"));
	EXPECT_EQ((std::set<std::string>{"elsewhere"}), ExcludedPaths(plan, "other_project"));
	EXPECT_EQ(1000 + 4 + 4, plan.excluded_bytes - static_cast<int64_t>(fs::file_size(project.root / ".aeg/backups/config/project-r1.json")) - 2);
	auto light = PlanBackup(project, {true, false});
	EXPECT_EQ((std::set<std::string>{".aeg/project.json", "subtitles/ep.ass"}), PlannedPaths(light));
	auto with_video = PlanBackup(project, {false, true});
	EXPECT_TRUE(PlannedPaths(with_video).count("video/ep.mkv"));

	// Inside the project is not a place for its backup.
	EXPECT_ANY_THROW(WriteBackup(project, {}, project.root / "subtitles"));
	std::vector<std::pair<int64_t, int64_t>> seen;
	auto written = WriteBackup(project, {}, root / "out", {}, [&](int64_t done, int64_t total) { seen.emplace_back(done, total); });
	EXPECT_EQ(root / "out", written.package.parent_path());
	EXPECT_TRUE(written.package.filename().string().starts_with("Alpha-")) << written.package;
	EXPECT_EQ(3, written.files);
	ASSERT_FALSE(seen.empty());
	EXPECT_EQ(seen.back().first, seen.back().second);
	auto info = InspectBackup(written.package);
	EXPECT_EQ(project.id, info.id);
	EXPECT_EQ("Alpha 2", info.name);
	EXPECT_EQ(project.revision, info.revision);
	EXPECT_FALSE(info.video);
	EXPECT_EQ(3, info.files);
	EXPECT_EQ(5u, info.excluded.size());

	// Restoring beside the original makes a separate copy: new ID, registered, same files, the source untouched.
	EXPECT_NE("", index.OriginalIdentityBlocker(info));
	EXPECT_ANY_THROW(index.RestoreBackup(written.package, root / "work", "Alpha copy", RestoreIdentity::Original));
	EXPECT_ANY_THROW(index.RestoreBackup(written.package, root / "work", "Alpha", RestoreIdentity::NewCopy));
	auto copy = index.RestoreBackup(written.package, root / "work", "Alpha copy", RestoreIdentity::NewCopy);
	EXPECT_NE(project.id, copy.id);
	EXPECT_EQ("Alpha 2", copy.name);
	EXPECT_EQ(copy.root, index.RegisteredLocation(copy.id).root);
	EXPECT_EQ(project.root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ("[Script Info]\n", Bytes(copy.root / "subtitles/ep.ass"));
	EXPECT_EQ("flac", Bytes(copy.root / "audio/ep.flac"));
	EXPECT_FALSE(fs::exists(copy.root / "video/ep.mkv"));
	EXPECT_TRUE(fs::is_directory(copy.root / "video"));
	EXPECT_TRUE(fs::is_directory(copy.root / "exports"));
	EXPECT_TRUE(fs::is_directory(copy.root / ".aeg/backups/config"));
	EXPECT_EQ("restore_backup", HistoryOperation(copy));
	for (auto const& item : fs::directory_iterator(root / "work"))
		EXPECT_FALSE(item.path().filename().string().starts_with(".aegisub-")) << item.path();
}

TEST_F(workbench_storage, a_backup_with_its_own_ids_only_comes_back_for_a_folder_that_is_gone) {
	fs::create_directories(root / "work");
	fs::create_directories(root / "restored");
	auto series = Create(root / "work", "Show", Kind::Series, DefaultFolders(Kind::Series));
	auto one = CreateEpisodeProject(series, "一", folders);
	auto two = CreateEpisodeProject(series, "二", folders);
	Put(one.root / "subtitles/1.ass", "one");
	Put(two.root / "subtitles/2.ass", "two");
	Index index(root / "machine/workbench.sqlite");
	index.Remember(series);
	series = index.AddEpisode(series, one, "01");
	series = index.AddEpisode(series, two, "02");
	fs::create_directories(root / "out");
	auto written = WriteBackup(series, {}, root / "out");
	auto info = InspectBackup(written.package);
	EXPECT_EQ(Kind::Series, info.kind);
	EXPECT_EQ(2u, info.episode_ids.size());

	// A separate copy of the series gives it and both episodes new IDs that still belong together.
	auto copy = index.RestoreBackup(written.package, root / "work", "Show copy", RestoreIdentity::NewCopy);
	EXPECT_NE(series.id, copy.id);
	ASSERT_EQ(2u, copy.episodes.size());
	for (auto const& episode : copy.episodes) {
		EXPECT_NE(one.id, episode.project_id);
		EXPECT_NE(two.id, episode.project_id);
		auto child = Open(copy.root / episode.relative);
		EXPECT_EQ(episode.project_id, child.id);
		EXPECT_EQ(child.root, index.RegisteredLocation(child.id).root);
	}
	EXPECT_EQ(one.root, index.RegisteredLocation(one.id).root);

	// Once the original folder is gone, its own IDs come back with it at the new place.
	fs::remove_all(series.root);
	EXPECT_EQ("", index.OriginalIdentityBlocker(info));
	auto back = index.RestoreBackup(written.package, root / "restored", "Show", RestoreIdentity::Original);
	EXPECT_EQ(series.id, back.id);
	EXPECT_EQ(back.root, index.RegisteredLocation(series.id).root);
	EXPECT_EQ(back.root / one.root.lexically_relative(series.root), index.RegisteredLocation(one.id).root);
	EXPECT_EQ("two", Bytes(index.RegisteredLocation(two.id).root / "subtitles/2.ass"));
}

TEST_F(workbench_storage, a_backup_restores_a_user_file_named_aegisub_backup_json) {
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	auto filename = "aegisub-backup.json";
	Put(project.root / filename, "user data");
	fs::create_directories(root / "out");

	auto written = WriteBackup(project, {}, root / "out");
	auto copy = RestoreBackup(written.package, root / "work", "Alpha copy", RestoreIdentity::NewCopy);
	EXPECT_EQ("user data", Bytes(copy.root / filename));
	EXPECT_FALSE(fs::exists(copy.root / ".aeg" / filename));
}

TEST_F(workbench_storage, cancelling_at_final_progress_leaves_no_backup_or_restore) {
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/a.ass", "subtitle");
	auto out = root / "out";
	auto to = root / "to";
	fs::create_directories(out);
	fs::create_directories(to);

	std::stop_source writing;
	EXPECT_THROW(WriteBackup(project, {}, out, writing.get_token(), [&](int64_t done, int64_t total) {
		if (done == total) writing.request_stop();
	}), agi::UserCancelException);
	EXPECT_TRUE(fs::is_empty(out));

	auto written = WriteBackup(project, {}, out);
	std::stop_source restoring;
	EXPECT_THROW(RestoreBackup(written.package, to, "Alpha copy", RestoreIdentity::NewCopy,
		                        restoring.get_token(), [&](int64_t done, int64_t total) {
		if (done == total) restoring.request_stop();
	}), agi::UserCancelException);
	EXPECT_TRUE(fs::is_empty(to));
}

TEST_F(workbench_storage, damaged_or_escaping_backups_are_refused_and_leave_nothing_behind) {
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/ab.ass", "subtitle");
	fs::create_directories(root / "out");
	fs::create_directories(root / "to");
	auto written = WriteBackup(project, {}, root / "out");
	auto bytes = Bytes(written.package);
	auto variant = [&](std::string const& name, auto change) {
		auto copy = bytes;
		change(copy);
		auto path = root / "out" / name;
		std::ofstream(path.string(), std::ios::binary) << copy;
		return path;
	};
	// The file's contents changed after the backup was made.
	auto damaged = variant("damaged.zip", [](std::string& b) { b[b.find("subtitlePK")] = 'S'; });
	// Its name changed in the entry's own header only.
	auto renamed = variant("renamed.zip", [](std::string& b) { b[b.find("subtitles/ab.ass")] = 'S'; });
	EXPECT_ANY_THROW(InspectBackup(renamed));
	EXPECT_ANY_THROW(RestoreBackup(damaged, root / "to", "x", RestoreIdentity::NewCopy));
	// An entry renamed to climb out of the folder, in both its headers.
	auto escaping = variant("escaping.zip", [](std::string& b) {
		for (size_t at = 0; (at = b.find("subtitles/ab.ass", at)) != std::string::npos; ++at) b.replace(at, 16, "../../../ab.ass_");
	});
	EXPECT_ANY_THROW(InspectBackup(escaping));
	auto truncated = variant("truncated.zip", [](std::string& b) { b.resize(b.size() / 2); });
	EXPECT_ANY_THROW(InspectBackup(truncated));
	auto other = variant("other.zip", [](std::string& b) { b = "PK\x03\x04 not a backup"; });
	EXPECT_ANY_THROW(InspectBackup(other));
	EXPECT_TRUE(fs::is_empty(root / "to"));
	EXPECT_FALSE(fs::exists(root / "ab.ass_"));
}

TEST_F(workbench_storage, a_backup_starts_over_once_when_a_file_changes_and_keeps_nothing_when_it_changes_again) {
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/a.ass", "a");
	Put(project.root / "subtitles/b.ass", "b");
	fs::create_directories(root / "out");
	int calls = 0, changes = 1;
	auto touch = [&](int64_t done, int64_t) {
		if (done == 0 && calls++ < changes * 10 && changes-- > 0) Put(project.root / "subtitles/b.ass", "changed " + std::to_string(calls));
	};
	auto written = WriteBackup(project, {}, root / "out", {}, touch);
	EXPECT_TRUE(fs::exists(written.package));
	EXPECT_EQ(1u, std::distance(fs::directory_iterator(root / "out"), fs::directory_iterator{}));

	// Changing on every attempt: nothing is kept, the earlier package stays.
	// Vary the size as well: consecutive writes can share a filesystem timestamp on Windows.
	auto always = [&](int64_t done, int64_t) { if (done == 0) Put(project.root / "subtitles/b.ass", "again " + std::string(++calls, 'x')); };
	EXPECT_ANY_THROW(WriteBackup(project, {}, root / "out", {}, always));
	EXPECT_EQ(1u, std::distance(fs::directory_iterator(root / "out"), fs::directory_iterator{}));
	std::stop_source stop;
	stop.request_stop();
	EXPECT_THROW(WriteBackup(project, {}, root / "out", stop.get_token()), agi::UserCancelException);
	EXPECT_EQ(1u, std::distance(fs::directory_iterator(root / "out"), fs::directory_iterator{}));
}

TEST_F(workbench_storage, configuration_snapshots_keep_the_newest_twenty_and_one_a_day_for_thirty_days) {
	auto project = Create(root, "Alpha", Kind::Project, folders);
	auto snapshots = project.root / ".aeg/backups/config";
	for (int i = 0; i < 25; ++i) project = Rename(project, "Alpha " + std::to_string(i));
	// Those beyond the newest twenty, all of today, are gone already; older ones are put back with older times.
	EXPECT_FALSE(fs::exists(snapshots / "project-r5.json"));
	auto now = std::chrono::file_clock::now();
	auto age = [&](int revision, std::chrono::hours ago) {
		auto path = snapshots / ("project-r" + std::to_string(revision) + ".json");
		Put(path, "{}");
		fs::last_write_time(path, now - ago);
	};
	age(1, std::chrono::hours(24 * 40)); // older than thirty days
	age(2, std::chrono::hours(24 * 10)); // two on one day: the newer stays
	age(3, std::chrono::hours(24 * 10));
	age(4, std::chrono::hours(24 * 5));  // alone on its day
	project = Rename(project, "Alpha last");
	std::set<int> kept;
	for (auto const& item : fs::directory_iterator(snapshots)) {
		auto name = item.path().filename().string();
		kept.insert(std::stoi(name.substr(9, name.size() - 14)));
	}
	// r7..r26 are the newest twenty; r5 and r6 are from today, which those already cover.
	std::set<int> expected{3, 4};
	for (int r = 7; r <= 26; ++r) expected.insert(r);
	EXPECT_EQ(expected, kept);
}

TEST_F(workbench_storage, library_backups_are_daily_kept_seven_redact_addresses_and_restore_with_accounts_to_check) {
	auto file = root / "machine/workbench.sqlite";
	Index index(file);
	fs::create_directories(root / "work");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	index.Remember(project);
	DownloadRequest request;
	request.project_id = project.id;
	request.url = "https://www.bilibili.com/video/BV1ab?p=2&token=SECRET&sig=abc";
	request.rule = "platform";
	auto task = index.QueueDownload(request);
	FakeKeychain keychain;
	auto keeper = keychain.Keeper();
	auto account = index.CreateAccount("bilibili", "主账号");
	account = index.StoreCredential(account.id, ParseCookieFile("# Netscape HTTP Cookie File\n.bilibili.com\tTRUE\t/\tTRUE\t4102444800\tSESSDATA\tv\n"),
	                                AuthSource::File, Persistence::Remembered, "", keeper);
	index.SetAccountState(account.id, account.revision, AccountState::Validated);

	auto manual = index.BackupLibrary();
	EXPECT_EQ("manual", manual.kind);
	EXPECT_EQ(file.parent_path() / "backups", manual.file.parent_path().parent_path());
	auto raw = Bytes(manual.file);
	EXPECT_EQ(std::string::npos, raw.find("SECRET"));
	EXPECT_NE(std::string::npos, raw.find("p=2&token=&sig="));

	// The first start of a day makes one; later starts that day do not.
	ASSERT_TRUE(index.DailyBackup());
	EXPECT_FALSE(index.DailyBackup());
	// Of eight daily backups the oldest goes.
	auto backups = file.parent_path() / "backups";
	for (int day = 1; day <= 7; ++day) {
		auto folder = backups / ("daily-2026010" + std::to_string(day) + "-000000-x");
		fs::create_directories(folder);
		fs::copy_file(manual.file, folder / "workbench.sqlite3");
		fs::last_write_time(folder / "workbench.sqlite3", std::chrono::file_clock::now() - std::chrono::hours(24 * (day + 1)));
	}
	for (auto const& backup : index.LibraryBackups())
		if (backup.kind == "daily" && backup.created_at > detail::Now() - 3600) fs::remove_all(backup.file.parent_path()); // today's

	ASSERT_TRUE(index.DailyBackup());
	int daily = 0;
	for (auto const& backup : index.LibraryBackups()) daily += backup.kind == "daily";
	EXPECT_EQ(7, daily);
	EXPECT_FALSE(fs::exists(backups / "daily-20260107-000000-x"));

	// Restoring brings back what the backup held; accounts must be checked again.
	auto later = Create(root / "work", "Beta", Kind::Project, folders);
	index.Remember(later);
	index.RestoreLibrary(manual.file);
	EXPECT_ANY_THROW(index.RegisteredLocation(later.id));
	EXPECT_EQ(project.root, index.RegisteredLocation(project.id).root);
	EXPECT_EQ(AccountState::NeedsReauth, index.GetAccount(account.id).state);
	EXPECT_EQ(task, index.GetDownload(task).id);
	bool before_restore = false;
	for (auto const& backup : index.LibraryBackups()) before_restore |= backup.kind == "before-restore";
	EXPECT_TRUE(before_restore);
	Put(root / "not-a-library", "text");
	EXPECT_ANY_THROW(index.RestoreLibrary(root / "not-a-library"));
}

TEST(workbench_backup, sensitive_query_values_are_removed_and_the_rest_kept) {
	EXPECT_EQ("https://a.example/v?id=1", detail::RedactSensitiveQuery("https://a.example/v?id=1"));
	EXPECT_EQ("https://a.example/v?id=1&Token=&x=2#t=3", detail::RedactSensitiveQuery("https://a.example/v?id=1&Token=abc&x=2#t=3"));
	EXPECT_EQ("https://a.example/v", detail::RedactSensitiveQuery("https://a.example/v"));
	EXPECT_EQ("https://a.example/v?sig", detail::RedactSensitiveQuery("https://a.example/v?sig"));
}

TEST_F(workbench_home, a_project_is_backed_up_in_the_background_restored_as_a_copy_and_the_library_backed_up_daily) {
	fs::create_directories(root / "work");
	fs::create_directories(root / "out");
	auto project = Create(root / "work", "Alpha", Kind::Project, folders);
	Put(project.root / "subtitles/ep.ass", "[Script Info]\n");
	Put(project.root / "video/ep.mkv", std::string(2048, 'v'));
	auto frame = Launch();
	{
		InputDialogs dialogs;
		dialogs.directory = project.root;
		Click(frame, "workbench-open-project");
	}
	auto status = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-status"));
	InputDialogs dialogs;
	wxString summary, light_summary;
	dialogs.backup_options = [&](wxDialog* dialog) {
		summary = dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-backup-summary"))->GetLabelText();
		auto light = dynamic_cast<workbench::ui::RadioButton*>(dialog->FindWindow("workbench-backup-light"));
		light->SetValue(true);
		wxCommandEvent event(wxEVT_RADIOBUTTON, light->GetId());
		event.SetEventObject(light);
		light->ProcessWindowEvent(event);
		light_summary = dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-backup-summary"))->GetLabelText();
		EXPECT_FALSE(dialog->FindWindow("workbench-backup-video")->IsEnabled());
		dynamic_cast<workbench::ui::RadioButton*>(dialog->FindWindow("workbench-backup-full"))->SetValue(true);
		return wxID_OK;
	};
	dialogs.directory = root / "out";
	Click(frame, "workbench-backup");
	EXPECT_TRUE(status->IsShownOnScreen());
	EXPECT_TRUE(summary.StartsWith("2 files")) << summary;
	EXPECT_TRUE(summary.Contains("video files: 1")) << summary;
	EXPECT_TRUE(light_summary.StartsWith("2 files")) << light_summary;
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Backed up"); })) << status->GetLabelText();
	EXPECT_TRUE(status->GetLabelText().StartsWith("Backed up 2 files")) << status->GetLabelText();
	Path package;
	for (auto const& item : fs::directory_iterator(root / "out")) package = Path(item.path());
	ASSERT_FALSE(package.empty());
	EXPECT_FALSE(frame->FindWindow("workbench-cancel-background")->IsShown());

	// A library backup from before the copy, made a minute earlier so it is the oldest.
	auto database = Roots::Resolve(paths).database;
	auto before_copy = Index(database).BackupLibrary();
	fs::last_write_time(before_copy.file, std::chrono::file_clock::now() - std::chrono::minutes(1));

	// The original is still there, so only a separate copy is offered; it lands beside, under a free name.
	dialogs.file = package;
	dialogs.directory = root / "work";
	dialogs.restore_answer = wxID_OK;
	Click(frame, "workbench-nav-restore");
	ASSERT_EQ(1u, dialogs.restores.size());
	EXPECT_TRUE(dialogs.restores[0].StartsWith("Restore Alpha from its backup of ")) << dialogs.restores[0];
	EXPECT_TRUE(dialogs.restores[0].Contains("Video files are not in it.")) << dialogs.restores[0];
	EXPECT_TRUE(dialogs.restores[0].Contains("is still at")) << dialogs.restores[0];
	ASSERT_TRUE(WaitFor([&] { return status->GetLabelText().StartsWith("Restored to"); })) << status->GetLabelText();
	auto copy = Open(root / "work/Alpha (2)");
	EXPECT_NE(project.id, copy.id);
	EXPECT_EQ("[Script Info]\n", Bytes(copy.root / "subtitles/ep.ass"));
	auto details = dynamic_cast<wxStaticText*>(frame->FindWindow("workbench-project-details"));
	EXPECT_TRUE(details->GetLabelText().Contains(to_wx(copy.root))) << details->GetLabelText();

	// Opening the workbench backed the library up; one more by hand, then the one from before the copy is restored.
	std::vector<wxString> kinds;
	dialogs.library_backups = [&](wxDialog* dialog) {
		auto list = dynamic_cast<workbench::ui::List*>(dialog->FindWindow("workbench-library-backup-list"));
		for (long i = 0; i < list->GetItemCount(); ++i) kinds.push_back(list->GetItemText(i, 1));
		EXPECT_FALSE(dialog->FindWindow("workbench-library-restore")->IsEnabled());
		Click(dialog, "workbench-library-backup-now");
		EXPECT_EQ(static_cast<int>(kinds.size()) + 1, list->GetItemCount());
		SelectItem(list, list->GetItemCount() - 1); // the oldest
		Click(dialog, "workbench-library-restore");
		EXPECT_TRUE(dynamic_cast<wxStaticText*>(dialog->FindWindow("workbench-library-backup-status"))->GetLabelText().StartsWith("The library was restored"));
		return wxID_CLOSE;
	};
	Click(frame, "workbench-nav-library-backups");
	EXPECT_EQ((std::vector<wxString>{"Daily", "Made by hand"}), kinds);
	EXPECT_ANY_THROW(Index(database).RegisteredLocation(copy.id));
	EXPECT_EQ(project.root, Index(database).RegisteredLocation(project.id).root);
	ASSERT_EQ(2u, dialogs.restores.size());
	EXPECT_TRUE(dialogs.restores[1].StartsWith("Replace the library")) << dialogs.restores[1];
}

namespace {
namespace release = workbench::release;
std::string ReleaseRecord(std::string const& tag, bool draft = false, bool prerelease = false, std::string page = "") {
	if (page.empty()) page = std::string(release::page_prefix) + tag;
	return R"({"tag_name":")" + tag + R"(","name":"Aegisub Workbench )" + tag + R"(","html_url":")" + page
	       + R"(","draft":)" + (draft ? "true" : "false") + R"(,"prerelease":)" + (prerelease ? "true" : "false")
	       + R"(,"published_at":"2026-12-01T08:00:00Z","body":"Fixes and more.","assets":[]})";
}
release::Answer Ok(std::string body, std::string etag = "") {
	release::Answer answer;
	answer.status = 200;
	answer.body = std::move(body);
	if (!etag.empty()) answer.headers["etag"] = etag;
	return answer;
}
}

TEST(workbench_release, only_this_projects_tags_are_versions_and_they_order_as_semantic_versions) {
	auto v = release::ParseTag("aeg-v1.2.3");
	ASSERT_TRUE(v);
	EXPECT_EQ("1.2.3", v->text());
	EXPECT_EQ("1.0.0-rc.1", release::ParseTag("aeg-v1.0.0-rc.1")->text());
	EXPECT_EQ("1.0.0", release::ParseTag("aeg-v1.0.0+build.7")->text());
	for (auto bad : {"v3.4.2", "3.4.2", "aeg-v1.2", "aeg-v1.2.3.4", "aeg-v01.2.3", "aeg-v1.2.x", "aeg-v1.2.3-", "aeg-v1.2.3-r c", "aeg-v", ""})
		EXPECT_FALSE(release::ParseTag(bad)) << bad;

	auto order = [](char const* a, char const* b) { return release::Compare(*release::ParseVersion(a), *release::ParseVersion(b)); };
	EXPECT_LT(order("1.0.0", "1.0.1"), 0);
	EXPECT_LT(order("1.9.0", "1.10.0"), 0);
	EXPECT_GT(order("2.0.0", "1.99.99"), 0);
	EXPECT_LT(order("1.0.0-rc.1", "1.0.0"), 0);
	EXPECT_LT(order("1.0.0-alpha", "1.0.0-alpha.1"), 0);
	EXPECT_LT(order("1.0.0-alpha.1", "1.0.0-beta"), 0);
	EXPECT_LT(order("1.0.0-rc.2", "1.0.0-rc.10"), 0);
	EXPECT_LT(order("1.0.0-1", "1.0.0-alpha"), 0);
	EXPECT_EQ(0, order("1.0.0", "1.0.0"));
}

TEST(workbench_release, the_latest_release_is_compared_and_a_development_build_never_called_latest) {
	auto local = release::ParseVersion("1.0.0");
	auto newer = release::Interpret(Ok(ReleaseRecord("aeg-v1.1.0"), "\"abc\""), local, std::nullopt, 100);
	EXPECT_EQ(release::Outcome::Newer, newer.outcome);
	EXPECT_EQ("1.1.0", newer.release.version.text());
	EXPECT_EQ("https://github.com/xiaotianMC/Aegisub/releases/tag/aeg-v1.1.0", newer.release.page);
	EXPECT_EQ("Fixes and more.", newer.release.notes);
	EXPECT_EQ(1796112000, newer.release.published_at);
	ASSERT_TRUE(newer.cache);
	EXPECT_EQ("\"abc\"", newer.cache->etag);
	EXPECT_EQ(100, newer.cache->fetched_at);

	EXPECT_EQ(release::Outcome::Same, release::Interpret(Ok(ReleaseRecord("aeg-v1.0.0")), local, std::nullopt, 0).outcome);
	EXPECT_EQ(release::Outcome::LocalNewer, release::Interpret(Ok(ReleaseRecord("aeg-v0.9.0")), local, std::nullopt, 0).outcome);
	// A release candidate build sees its release as newer
	EXPECT_EQ(release::Outcome::Newer,
	          release::Interpret(Ok(ReleaseRecord("aeg-v1.0.0")), release::ParseVersion("1.0.0-rc.1"), std::nullopt, 0).outcome);
	// Without a release version of its own, a build is a development build whatever is published
	auto development = release::Interpret(Ok(ReleaseRecord("aeg-v1.0.0")), std::nullopt, std::nullopt, 0);
	EXPECT_EQ(release::Outcome::Development, development.outcome);
	EXPECT_EQ("aeg-v1.0.0", development.release.tag);
	// No ETag, nothing to keep
	EXPECT_FALSE(release::Interpret(Ok(ReleaseRecord("aeg-v1.0.0")), local, std::nullopt, 0).cache);
}

TEST(workbench_release, drafts_prereleases_other_tags_and_other_pages_are_not_releases) {
	auto local = release::ParseVersion("1.0.0");
	auto failed = [&](std::string body) {
		auto result = release::Interpret(Ok(std::move(body), "\"e\""), local, std::nullopt, 0);
		EXPECT_FALSE(result.cache);
		return result.outcome == release::Outcome::Failed && !result.detail.empty();
	};
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0", true)));
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0", false, true)));
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0-rc.1")));
	EXPECT_TRUE(failed(ReleaseRecord("v3.4.2")));
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0", false, false, "https://example.com/releases/tag/aeg-v2.0.0")));
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0", false, false, "https://github.com/someone/Aegisub/releases/tag/aeg-v2.0.0")));
	EXPECT_TRUE(failed(ReleaseRecord("aeg-v2.0.0", false, false, "https://github.com/xiaotianMC/Aegisub/releases/tag/aeg-v1.0.0")));
	EXPECT_TRUE(failed("not json"));
	EXPECT_TRUE(failed("[1, 2]"));
	EXPECT_TRUE(failed(R"({"tag_name":"aeg-v2.0.0","html_url":"https://github.com/xiaotianMC/Aegisub/releases/tag/aeg-v2.0.0"})"));
	EXPECT_TRUE(failed(R"({"tag_name":7,"html_url":"x","draft":false,"prerelease":false})"));
	EXPECT_TRUE(failed(R"({"tag_name":"aeg-v2.0.0","html_url":"https://github.com/xiaotianMC/Aegisub/releases/tag/aeg-v2.0.0","draft":"no","prerelease":false})"));
}

TEST(workbench_release, cached_answers_missing_releases_rate_limits_and_errors) {
	auto local = release::ParseVersion("1.0.0");
	release::Cache cache{"\"abc\"", ReleaseRecord("aeg-v1.2.0"), 50};
	release::Answer unchanged;
	unchanged.status = 304;
	auto cached = release::Interpret(unchanged, local, cache, 100);
	EXPECT_EQ(release::Outcome::Newer, cached.outcome);
	EXPECT_EQ("1.2.0", cached.release.version.text());
	ASSERT_TRUE(cached.cache);
	EXPECT_EQ(50, cached.cache->fetched_at);
	EXPECT_EQ(release::Outcome::Failed, release::Interpret(unchanged, local, std::nullopt, 100).outcome);

	// Not found is not taken for no release until the list shows none
	release::Answer missing;
	missing.status = 404;
	auto unfound = release::Interpret(missing, local, std::nullopt, 0);
	EXPECT_EQ(release::Outcome::Failed, unfound.outcome);
	EXPECT_TRUE(unfound.check_list);
	EXPECT_EQ(release::Outcome::NoRelease, release::InterpretList(Ok("[]")).outcome);
	EXPECT_EQ(release::Outcome::NoRelease,
	          release::InterpretList(Ok("[" + ReleaseRecord("aeg-v1.0.0", true) + "," + ReleaseRecord("aeg-v1.0.0-rc.1", false, true)
	                                    + "," + ReleaseRecord("v3.4.2", false, false) + "]")).outcome)
	    << "drafts, prereleases and other tags are not this project's releases";
	EXPECT_EQ(release::Outcome::Failed, release::InterpretList(Ok("[" + ReleaseRecord("aeg-v1.0.0") + "]")).outcome);
	std::string full = "[";
	for (int i = 0; i < 100; ++i) full += (i ? "," : "") + ReleaseRecord("aeg-v1.0.0", true);
	EXPECT_EQ(release::Outcome::Failed, release::InterpretList(Ok(full + "]")).outcome) << "a full page may have more after it";
	EXPECT_EQ(release::Outcome::Failed, release::InterpretList(missing).outcome);
	EXPECT_EQ(release::Outcome::Failed, release::InterpretList(Ok("{}")).outcome);

	release::Answer limited;
	limited.status = 429;
	limited.headers["retry-after"] = "30";
	auto wait = release::Interpret(limited, local, std::nullopt, 0);
	EXPECT_EQ(release::Outcome::Failed, wait.outcome);
	EXPECT_EQ(60, wait.retry_after); // never sooner than a minute

	release::Answer exhausted;
	exhausted.status = 403;
	exhausted.headers["x-ratelimit-remaining"] = "0";
	exhausted.headers["x-ratelimit-reset"] = "10000";
	EXPECT_EQ(9000, release::Interpret(exhausted, local, std::nullopt, 1000).retry_after);
	exhausted.headers["x-ratelimit-reset"] = "999999999";
	EXPECT_EQ(24 * 3600, release::Interpret(exhausted, local, std::nullopt, 1000).retry_after); // a day at most

	release::Answer refused;
	refused.status = 403;
	auto forbidden = release::Interpret(refused, local, std::nullopt, 0);
	EXPECT_EQ(release::Outcome::Failed, forbidden.outcome);
	EXPECT_EQ(0, forbidden.retry_after);

	release::Answer moved;
	moved.status = 302; // redirects are not followed, so an answer elsewhere is never read
	moved.headers["location"] = "https://example.com/";
	EXPECT_EQ(release::Outcome::Failed, release::Interpret(moved, local, std::nullopt, 0).outcome);

	release::Answer offline;
	offline.error = "Could not resolve host";
	auto none = release::Interpret(offline, local, cache, 0);
	EXPECT_EQ(release::Outcome::Failed, none.outcome);
	EXPECT_EQ("Could not resolve host", none.detail);
	EXPECT_FALSE(none.cache);
}


TEST_F(workbench_home, fluent_appearance_is_saved_and_restored_with_the_workbench) {
    auto config_file=root/"appearance.json";
    options=std::make_unique<agi::Options>(config_file,GET_DEFAULT_CONFIG(default_config),agi::Options::FLUSH_SKIP);
    options->Get("App/Auto/Save")->SetBool(false);config::opt=options.get();
    auto frame=Launch();Click(frame,"workbench-nav-appearance");
    auto choose=[&](char const* name,int selection){auto control=dynamic_cast<workbench::ui::Choice*>(frame->FindWindow(name));ASSERT_NE(nullptr,control);control->SetSelection(selection);wxCommandEvent e(wxEVT_CHOICE,control->GetId());e.SetEventObject(control);e.SetInt(selection);control->ProcessWindowEvent(e);};
    choose("workbench-appearance-theme",2);choose("workbench-appearance-accent",1);choose("workbench-appearance-density",1);choose("workbench-appearance-radius",1);
    EXPECT_EQ(wxColour(182,156,255),workbench::ui::Colours().accent);
    frame->Destroy();wxTheApp->ProcessPendingEvents();wxTheApp->ProcessIdle();
    config::opt=nullptr;options=std::make_unique<agi::Options>(config_file,GET_DEFAULT_CONFIG(default_config),agi::Options::FLUSH_SKIP);options->ConfigUser();config::opt=options.get();
    EXPECT_EQ(2,options->Get("App/Theme")->GetInt());EXPECT_EQ(1,options->Get("Workbench/Appearance/Accent")->GetInt());EXPECT_EQ(1,options->Get("Workbench/Appearance/Density")->GetInt());EXPECT_EQ(12,options->Get("Workbench/Appearance/Radius")->GetInt());
    auto reopened=Launch();Click(reopened,"workbench-nav-appearance");
    for(auto [name,selection]:{std::pair{"workbench-appearance-theme",2},{"workbench-appearance-accent",1},{"workbench-appearance-density",1},{"workbench-appearance-radius",1}}){auto control=dynamic_cast<workbench::ui::Choice*>(reopened->FindWindow(name));ASSERT_NE(nullptr,control);EXPECT_EQ(selection,control->GetSelection());}
}

TEST_F(workbench_home, fluent_library_groups_an_episode_once_and_keeps_membership_when_unmanaged) {
    auto series=Create(root,"Show",Kind::Series,DefaultFolders(Kind::Series));
    auto episode=CreateEpisodeProject(series,"Episode 01",folders);
    auto standalone=Create(root,"Independent",Kind::Project,folders);
    Index index(Roots::Resolve(paths).database);index.AddEpisode(series,episode,"01");index.Remember(standalone);
    auto frame=Launch();auto list=dynamic_cast<workbench::ui::List*>(frame->FindWindow("workbench-projects"));ASSERT_NE(nullptr,list);
    ASSERT_EQ(3,list->GetItemCount());auto names=Names(list);EXPECT_EQ(1,std::count(names.begin(),names.end(),to_wx(episode.name)));
    auto series_row=[&] {for(long i=0;i<list->GetItemCount();++i)if(list->GetItemText(i)==to_wx(series.name))return i;return -1L;};
    auto row=series_row();ASSERT_GE(row,0);ASSERT_TRUE(list->decorations[row].series);ASSERT_TRUE(bool(list->toggle));list->toggle(row);EXPECT_EQ(2,list->GetItemCount());
    row=series_row();list->toggle(row);EXPECT_EQ(3,list->GetItemCount());
    index.Unmanage(index.RegisteredLocation(episode.id));Click(frame,"workbench-refresh");EXPECT_EQ(2,list->GetItemCount());EXPECT_EQ(1u,Open(series.root).episodes.size());EXPECT_TRUE(fs::exists(episode.root));
}

TEST_F(workbench_home, fluent_menus_stay_aligned_to_their_buttons_inside_the_display) {
    auto frame=Launch();
    int display=wxDisplay::GetFromWindow(frame);
    auto bounds=wxDisplay(display==wxNOT_FOUND?0:display).GetClientArea();
    auto window=bounds;window.Deflate(frame->FromDIP(24));frame->SetSize(window);
    wxTheApp->Yield();
    auto inspect=[&](char const* name,bool below) {
        auto anchor=frame->FindWindow(name);ASSERT_NE(nullptr,anchor);
        wxCommandEvent click(wxEVT_BUTTON,anchor->GetId());click.SetEventObject(anchor);anchor->ProcessWindowEvent(click);
        auto popup=wxWindow::FindWindowByName("workbench-flyout");ASSERT_NE(nullptr,popup);
        auto trigger=anchor->GetScreenRect(), menu=popup->GetScreenRect();
        EXPECT_TRUE(bounds.Contains(menu));
        EXPECT_GE(menu.width,popup->FromDIP(180));
        EXPECT_EQ(below?trigger.GetBottom()+1+popup->FromDIP(4):trigger.y-popup->FromDIP(4)-menu.height,menu.y);
        EXPECT_EQ(trigger.x+menu.width<=bounds.GetRight()+1?trigger.x:trigger.GetRight()+1-menu.width,menu.x);
        popup->Destroy();wxTheApp->ProcessPendingEvents();wxTheApp->ProcessIdle();
    };
    inspect("workbench-create-project",true);
    inspect("workbench-tools-section",false);
}
