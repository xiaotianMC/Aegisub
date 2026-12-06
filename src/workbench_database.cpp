// SPDX-License-Identifier: ISC
#include "workbench_internal.h"
#include "workbench_download.h"
#include "workbench_backup.h"
#include <libaegisub/exception.h>
#include <libaegisub/io.h>
#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <array>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace workbench {
namespace fs = std::filesystem;
using namespace detail;
namespace {
using Error = std::runtime_error;
char const *KindName(Kind kind) { return kind == Kind::Project ? "project" : "series"; }
void Sql(sqlite3 *db, char const *sql) {
	if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) throw Error(sqlite3_errmsg(db));
}
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
Statement Prepare(sqlite3 *db, char const *sql) {
	sqlite3_stmt *stmt = nullptr;
	if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) throw Error(sqlite3_errmsg(db));
	return {stmt, &sqlite3_finalize};
}
int Scalar(sqlite3 *db, char const *sql) {
	auto result = Prepare(db, sql);
	if (sqlite3_step(result.get()) != SQLITE_ROW) throw Error(sqlite3_errmsg(db));
	return sqlite3_column_int(result.get(), 0);
}
void Bind(Statement const& s, int column, std::string_view value) {
	if (sqlite3_bind_text64(s.get(), column, value.empty() ? "" : value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8) != SQLITE_OK)
		throw Error(sqlite3_errmsg(sqlite3_db_handle(s.get())));
}
void Bind(Statement const& s, int column, int64_t value) {
	if (sqlite3_bind_int64(s.get(), column, value) != SQLITE_OK) throw Error(sqlite3_errmsg(sqlite3_db_handle(s.get())));
}
bool Row(Statement const& statement) {
	auto result = sqlite3_step(statement.get());
	if (result == SQLITE_DONE) return false;
	if (result != SQLITE_ROW) throw Error(sqlite3_errmsg(sqlite3_db_handle(statement.get())));
	return true;
}
void Done(Statement const& statement) {
	if (Row(statement)) throw Error("Unexpected result in a database update");
}
std::string Text(Statement const& stmt, int column) {
	if (sqlite3_column_type(stmt.get(), column) != SQLITE_TEXT) throw Error("Damaged workbench record");
	auto value = sqlite3_column_text(stmt.get(), column);
	if (!value) throw Error(sqlite3_errmsg(sqlite3_db_handle(stmt.get())));
	std::string text(reinterpret_cast<char const*>(value), static_cast<size_t>(sqlite3_column_bytes(stmt.get(), column)));
	if (text.find('\0') != text.npos) throw Error("Invalid text in workbench database");
	return text;
}
int64_t Number(Statement const& stmt, int column) {
	if (sqlite3_column_type(stmt.get(), column) != SQLITE_INTEGER) throw Error("Damaged numeric workbench record");
	return sqlite3_column_int64(stmt.get(), column);
}
void Page(int offset, int count) {
	if (offset < 0 || count < 1 || count > 100) throw Error("Invalid workbench list page");
}
void Update(sqlite3* db, char const* sql, std::initializer_list<std::string_view> args) {
	auto stmt = Prepare(db, sql);
	int n = 1;
	for (auto value : args) Bind(stmt, n++, value);
	Done(stmt);
}
class Transaction {
	sqlite3* db;
public:
	explicit Transaction(sqlite3* db, bool immediate = true) : db(db) { Sql(db, immediate ? "BEGIN IMMEDIATE" : "BEGIN"); }
	Transaction(Transaction const&) = delete;
	~Transaction() { if (db) sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr); }
	void Commit() { Sql(db, "COMMIT"); db = nullptr; }
};

void CheckReserved(sqlite3* db, std::string const& id, Path const& root = {}) {
	auto rows = Prepare(db, "SELECT project_id,root FROM folder_removals");
	while (Row(rows))
		if (Text(rows, 0) == id || ContainsPath(Path(Text(rows, 1)), root))
			throw Error("A folder removal is pending for this project.");
}

void CheckInactive(sqlite3* db, std::string const& id) {
	auto active = Prepare(db, "SELECT 1 FROM tasks WHERE project_id=? AND state IN ('registering','resolving','running','postprocessing','verifying','archiving') LIMIT 1");
	Bind(active, 1, id);
	if (Row(active)) throw Error("Stop the active task before removing this project.");
}

void Detach(sqlite3* db, std::string const& id) {
	CheckInactive(db, id);
	Update(db, "INSERT INTO paused_tasks SELECT task_id,state FROM tasks WHERE project_id=? AND state NOT IN ('succeeded','cancelled','failed')", {id});
	Update(db, "UPDATE tasks SET state='paused_project' WHERE project_id=? AND task_id IN (SELECT task_id FROM paused_tasks)", {id});
	for (auto sql : {"DELETE FROM visits WHERE project_id=?", "DELETE FROM recent_files WHERE project_id=?",
	                 "DELETE FROM file_entries WHERE project_id=?", "DELETE FROM scan_state WHERE project_id=?",
	                 "DELETE FROM status_hints WHERE project_id=?"}) Update(db, sql, {id});
	Update(db, "UPDATE locations SET last_root=root,root=NULL,generation=generation+1 WHERE id=?", {id});
}

constexpr int app_id = 0x41454757, schema_version = 9;
// What a download needs beyond its task: the address, the archive rule and name, what the site said the item is,
// how far it got and why it last stopped.
char const* const add_downloads = R"sql(
CREATE TABLE downloads(task_id TEXT PRIMARY KEY NOT NULL REFERENCES tasks(task_id),
 url TEXT NOT NULL, site TEXT NOT NULL, rule TEXT NOT NULL CHECK(rule IN ('platform','series','episode')), name_template TEXT NOT NULL,
 extractor TEXT NOT NULL DEFAULT '', source_id TEXT NOT NULL DEFAULT '', title TEXT NOT NULL DEFAULT '', ext TEXT NOT NULL DEFAULT '',
 stage TEXT NOT NULL DEFAULT 'none' CHECK(stage IN ('none','partial','downloaded','archived','registered')),
 staged TEXT NOT NULL DEFAULT '', archived TEXT NOT NULL DEFAULT '', problem TEXT NOT NULL DEFAULT '',
 attempts INTEGER NOT NULL DEFAULT 0, retries INTEGER NOT NULL DEFAULT 0, retry_at INTEGER NOT NULL DEFAULT 0,
 downloaded INTEGER NOT NULL DEFAULT -1, total INTEGER NOT NULL DEFAULT -1);
PRAGMA user_version=9;
)sql";
// Browser profiles the user allowed to be read without asking each time (Q07); removing a row takes it back.
char const* const add_browser_consents = R"sql(
CREATE TABLE browser_consents(browser TEXT NOT NULL, profile TEXT NOT NULL, container TEXT NOT NULL,
 granted_at INTEGER NOT NULL, PRIMARY KEY(browser,profile,container));
PRAGMA user_version=8;
)sql";
// Accounts keep where their credential came from and how far it was checked; the credential itself is only ever
// in the keychain or this process. Removals of old credentials that failed are retried from credential_cleanup.
char const* const add_account_details = R"sql(
ALTER TABLE account_profiles ADD COLUMN auth_source TEXT NOT NULL DEFAULT 'file' CHECK(auth_source IN ('browser','file'));
ALTER TABLE account_profiles ADD COLUMN persistence TEXT NOT NULL DEFAULT 'session' CHECK(persistence IN ('session','remembered'));
ALTER TABLE account_profiles ADD COLUMN browser TEXT NOT NULL DEFAULT '';
ALTER TABLE account_profiles ADD COLUMN state TEXT NOT NULL DEFAULT 'needs_reauth'
 CHECK(state IN ('unknown','validated','expired','revoked','needs_reauth'));
ALTER TABLE account_profiles ADD COLUMN checked_at INTEGER NOT NULL DEFAULT 0;
ALTER TABLE account_profiles ADD COLUMN binding TEXT NOT NULL DEFAULT '';
ALTER TABLE account_profiles ADD COLUMN scope_domains TEXT NOT NULL DEFAULT '';
ALTER TABLE account_profiles ADD COLUMN cookie_count INTEGER NOT NULL DEFAULT 0;
ALTER TABLE account_profiles ADD COLUMN login_cookie INTEGER NOT NULL DEFAULT 0;
ALTER TABLE account_profiles ADD COLUMN login_expires INTEGER NOT NULL DEFAULT 0;
CREATE TABLE credential_cleanup(secret_ref TEXT PRIMARY KEY NOT NULL,
 account_id TEXT NOT NULL REFERENCES account_profiles(account_id), revision INTEGER NOT NULL, since INTEGER NOT NULL);
CREATE TABLE sensitive_files(path TEXT PRIMARY KEY NOT NULL, added_at INTEGER NOT NULL);
PRAGMA user_version=7;
)sql";
// Search keys are derived: a later version may compute them again from the names and paths they come from.
char const* const add_search_keys = R"sql(
ALTER TABLE locations ADD COLUMN search_text TEXT NOT NULL DEFAULT '';
UPDATE locations SET search_text=search_key(name);
ALTER TABLE file_entries ADD COLUMN search_key TEXT NOT NULL DEFAULT '';
UPDATE file_entries SET search_key=search_key(path);
PRAGMA user_version=6;
)sql";
char const* const add_folder_removals = R"sql(
CREATE TABLE folder_removals(project_id TEXT PRIMARY KEY NOT NULL REFERENCES locations(id), root TEXT NOT NULL,
 generation INTEGER NOT NULL, series_id TEXT NOT NULL, series_root TEXT NOT NULL, membership TEXT NOT NULL, staged TEXT NOT NULL,
 identity TEXT NOT NULL, scope TEXT NOT NULL, phase TEXT NOT NULL CHECK(phase IN ('planned','ready','disposed')));
PRAGMA user_version=5;
)sql";
char const* const add_detached_locations = R"sql(
CREATE TABLE replacement_locations(id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL, name TEXT NOT NULL,
 root TEXT UNIQUE, last_root TEXT, generation INTEGER NOT NULL DEFAULT 1);
INSERT INTO replacement_locations(id,kind,name,root) SELECT id,kind,name,root FROM locations;
DROP TABLE locations;
ALTER TABLE replacement_locations RENAME TO locations;
CREATE INDEX locations_name ON locations(name COLLATE NOCASE,id);
CREATE TABLE paused_tasks(task_id TEXT PRIMARY KEY REFERENCES tasks(task_id), previous_state TEXT NOT NULL);
PRAGMA user_version=4;
)sql";
char const* const add_dashboard_tables = R"sql(
CREATE TABLE visits(project_id TEXT NOT NULL UNIQUE REFERENCES locations(id), page TEXT NOT NULL,
 status TEXT NOT NULL, updated_at INTEGER NOT NULL, cover TEXT NOT NULL);
CREATE TABLE recent_files(project_id TEXT NOT NULL REFERENCES locations(id), path TEXT NOT NULL, UNIQUE(project_id,path));
CREATE TABLE status_hints(project_id TEXT PRIMARY KEY REFERENCES locations(id), token TEXT NOT NULL, revision INTEGER NOT NULL, status TEXT NOT NULL);
CREATE TABLE reviewed_downloads(project_id TEXT PRIMARY KEY REFERENCES locations(id), task_id TEXT NOT NULL REFERENCES tasks(task_id));
PRAGMA user_version=3;
)sql";
char const* const add_work_tables = R"sql(
CREATE TABLE account_profiles(
 account_id TEXT PRIMARY KEY NOT NULL, site TEXT NOT NULL, name TEXT NOT NULL,
 secret_ref TEXT, credential_revision INTEGER NOT NULL CHECK(credential_revision>=0));
CREATE TABLE tasks(
 task_id TEXT PRIMARY KEY NOT NULL, project_id TEXT REFERENCES locations(id), name TEXT NOT NULL,
 source_kind TEXT NOT NULL CHECK(source_kind IN ('local_import','web')),
 auth_mode TEXT NOT NULL, account_id TEXT REFERENCES account_profiles(account_id),
 state TEXT NOT NULL, cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK(cancel_requested IN (0,1)),
 reason TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
 CHECK ((source_kind='local_import' AND auth_mode='none' AND account_id IS NULL) OR
        (source_kind='web' AND ((auth_mode='anonymous' AND account_id IS NULL) OR (auth_mode='account' AND account_id IS NOT NULL)))));
CREATE INDEX tasks_state ON tasks(source_kind,state,created_at,task_id);
CREATE TABLE attempts(
 attempt_id TEXT PRIMARY KEY NOT NULL, task_id TEXT NOT NULL REFERENCES tasks(task_id),
 account_id TEXT REFERENCES account_profiles(account_id), credential_revision INTEGER,
 state TEXT NOT NULL, started_at INTEGER NOT NULL, finished_at INTEGER,
 CHECK ((account_id IS NULL AND credential_revision IS NULL) OR (account_id IS NOT NULL AND credential_revision>=0 AND credential_revision IS NOT NULL)));
CREATE INDEX attempts_task ON attempts(task_id,state);
CREATE UNIQUE INDEX attempts_registering ON attempts(task_id) WHERE state='registering';
CREATE TABLE outputs(
 output_id TEXT PRIMARY KEY NOT NULL, task_id TEXT NOT NULL REFERENCES tasks(task_id),
 asset_id TEXT NOT NULL UNIQUE, path TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),
 sha256 TEXT NOT NULL, file_id TEXT NOT NULL, stage TEXT NOT NULL, UNIQUE(task_id,path));
CREATE INDEX outputs_task ON outputs(task_id,stage,output_id);
CREATE TABLE pending_steps(
 output_id TEXT PRIMARY KEY NOT NULL REFERENCES outputs(output_id), operation TEXT NOT NULL, started_at INTEGER NOT NULL);
CREATE TABLE file_entries(
 project_id TEXT NOT NULL REFERENCES locations(id), path TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),
 PRIMARY KEY(project_id,path)) WITHOUT ROWID;
CREATE TABLE scan_state(
 project_id TEXT PRIMARY KEY NOT NULL REFERENCES locations(id), generation INTEGER NOT NULL CHECK(generation>0),
 files INTEGER NOT NULL CHECK(files>=0), scanned_at INTEGER NOT NULL);
PRAGMA user_version=2;
)sql";

using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
Connection Connect(Path const& path, int flags) {
	sqlite3* raw = nullptr;
	int result = sqlite3_open_v2(path.string().c_str(), &raw, flags, nullptr);
	Connection db(raw, &sqlite3_close);
	if (result != SQLITE_OK) throw Error(raw ? sqlite3_errmsg(raw) : "Cannot open workbench database");
	sqlite3_busy_timeout(raw, 250);
	return db;
}

void BackupBeforeMigration(Path const& file, int version) {
	// A separate reader sees the last committed state under the migrator's write lock.
	auto source = Connect(file, SQLITE_OPEN_READONLY);
	auto backups = file.parent_path() / "backups";
	if (Linked(backups)) throw Error("Linked database backup directory");
	fs::create_directories(backups);
	auto directory = backups / ("before-v" + std::to_string(schema_version) + "-" + NewId());
	if (!fs::create_directory(directory)) throw Error("Cannot reserve the database backup directory");
	auto copy = directory / "workbench.sqlite3";
	try {
		auto target = Connect(copy, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
		auto backup = sqlite3_backup_init(target.get(), "main", source.get(), "main");
		if (!backup) throw Error(sqlite3_errmsg(target.get()));
		int copied = sqlite3_backup_step(backup, -1);
		int finished = sqlite3_backup_finish(backup);
		if (copied != SQLITE_DONE || finished != SQLITE_OK) throw Error("Could not back up the previous workbench database");
		auto check = Prepare(target.get(), "PRAGMA quick_check");
		if (!Row(check) || Text(check, 0) != "ok" || Scalar(target.get(), "PRAGMA user_version") != version)
			throw Error("Could not verify the previous workbench database");
	}
	catch (...) {
		std::error_code ec;
		fs::remove(copy, ec);
		fs::remove(directory, ec);
		throw;
	}
}

void ValidateTables(sqlite3* db) {
	for (auto sql : {"SELECT id,kind,name,root,last_root,generation FROM locations LIMIT 0",
	     "SELECT task_id,previous_state FROM paused_tasks LIMIT 0",
	     "SELECT project_id,root,generation,series_id,series_root,membership,staged,identity,scope,phase FROM folder_removals LIMIT 0",
	     "SELECT project_id,page,status,updated_at,cover FROM visits LIMIT 0", "SELECT project_id,path FROM recent_files LIMIT 0",
	     "SELECT project_id,token,revision,status FROM status_hints LIMIT 0",
	     "SELECT project_id,task_id FROM reviewed_downloads LIMIT 0",
	     "SELECT account_id,site,name,secret_ref,credential_revision,auth_source,persistence,browser,state,checked_at,binding,"
	     "scope_domains,cookie_count,login_cookie,login_expires FROM account_profiles LIMIT 0",
	     "SELECT secret_ref,account_id,revision,since FROM credential_cleanup LIMIT 0",
	     "SELECT browser,profile,container,granted_at FROM browser_consents LIMIT 0",
	     "SELECT task_id,url,site,rule,name_template,extractor,source_id,title,ext,stage,staged,archived,problem,attempts,retries,"
	     "retry_at,downloaded,total FROM downloads LIMIT 0", "SELECT path,added_at FROM sensitive_files LIMIT 0",
	     "SELECT task_id,project_id,name,source_kind,auth_mode,account_id,state,cancel_requested,reason,created_at,updated_at FROM tasks LIMIT 0",
	     "SELECT attempt_id,task_id,account_id,credential_revision,state,started_at,finished_at FROM attempts LIMIT 0",
	     "SELECT output_id,task_id,asset_id,path,size,sha256,file_id,stage FROM outputs LIMIT 0",
	     "SELECT output_id,operation,started_at FROM pending_steps LIMIT 0",
	     "SELECT project_id,path,size,search_key FROM file_entries LIMIT 0", "SELECT search_text FROM locations LIMIT 0", "SELECT project_id,generation,files,scanned_at FROM scan_state LIMIT 0"})
		Prepare(db, sql);
}
}

void Index::CloseDatabase::operator()(sqlite3 *db) const { sqlite3_close(db); }
Index::Index(Path const& database) : file(database) {
	fs::create_directories(database.parent_path());
	if (Linked(database)) throw Error("Linked workbench database: " + database.string());
	auto marker = database.parent_path() / (database.filename().string() + ".initialized");
	constexpr char marker_text[] = "Aegisub workbench database\n";
	if (Linked(marker)) throw Error("Invalid database initialization marker: " + marker.string());
	bool initialized = fs::exists(marker);
	if (initialized && ReadBytes(marker) != marker_text) throw Error("Invalid database initialization marker: " + marker.string());
	bool existed = fs::exists(database);
	if (initialized && !existed) throw Error("The workbench database is missing. Restore it at " + database.string());
	int flags = SQLITE_OPEN_READWRITE;
	if (!initialized && !existed) flags |= SQLITE_OPEN_CREATE;
	db.reset(Connect(database, flags).release());
	auto raw = db.get();
	if (sqlite3_create_function_v2(raw, "media_kind", 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr,
	    [](sqlite3_context* c, int, sqlite3_value** args) {
		    auto path = sqlite3_value_text(args[0]);
		    if (!path) { sqlite3_result_error_nomem(c); return; }
		    sqlite3_result_int(c, static_cast<int>(MediaKind(reinterpret_cast<char const*>(path))));
	    }, nullptr, nullptr, nullptr) != SQLITE_OK) throw Error(sqlite3_errmsg(raw));
	if (sqlite3_create_function_v2(raw, "search_key", 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr,
	    [](sqlite3_context* c, int, sqlite3_value** args) {
		    auto text = sqlite3_value_text(args[0]);
		    if (!text) { sqlite3_result_text(c, "", 0, SQLITE_STATIC); return; }
		    try {
			    auto key = SearchKey({reinterpret_cast<char const*>(text), static_cast<size_t>(sqlite3_value_bytes(args[0]))});
			    sqlite3_result_text64(c, key.data(), key.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
		    }
		    catch (std::exception const& e) { sqlite3_result_error(c, e.what(), -1); }
	    }, nullptr, nullptr, nullptr) != SQLITE_OK) throw Error(sqlite3_errmsg(raw));
	if (Scalar(raw, "PRAGMA application_id") != app_id || Scalar(raw, "PRAGMA user_version") != schema_version) {
		// The v4 migration rebuilds the parent table without changing any IDs.
		Sql(raw, "PRAGMA foreign_keys=OFF");
		Transaction migration(raw);
		auto identity = Scalar(raw, "PRAGMA application_id"), version = Scalar(raw, "PRAGMA user_version");
		if (identity == 0 && version == 0 && !initialized && !existed && Scalar(raw, "SELECT count(*) FROM sqlite_master") == 0) {
			Sql(raw, "CREATE TABLE locations(id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL, name TEXT NOT NULL, root TEXT NOT NULL UNIQUE);"
			         "CREATE INDEX locations_name ON locations(name COLLATE NOCASE, id); PRAGMA application_id=0x41454757");
			Sql(raw, add_work_tables);
			Sql(raw, add_dashboard_tables);
			Sql(raw, add_detached_locations);
			Sql(raw, add_folder_removals);
			Sql(raw, add_search_keys);
			Sql(raw, add_account_details);
			Sql(raw, add_browser_consents);
			Sql(raw, add_downloads);
		}
		else if (identity == app_id && version >= 1 && version < schema_version) {
			Prepare(raw, "SELECT id,kind,name,root FROM locations LIMIT 0");
			BackupBeforeMigration(database, version);
			if (version == 1) Sql(raw, add_work_tables);
			if (version < 3) Sql(raw, add_dashboard_tables);
			if (version < 4) Sql(raw, add_detached_locations);
			if (version < 5) Sql(raw, add_folder_removals);
			if (version < 6) Sql(raw, add_search_keys);
			if (version < 7) Sql(raw, add_account_details);
			if (version < 8) Sql(raw, add_browser_consents);
			Sql(raw, add_downloads);
		}
		else if (identity != app_id || version != schema_version)
			throw Error("Unrecognized or damaged workbench database: " + database.string());
		ValidateTables(raw);
		if (Row(Prepare(raw, "PRAGMA foreign_key_check"))) throw Error("Invalid workbench references after migration");
		migration.Commit();
	}
	else ValidateTables(raw);
	Sql(raw, "PRAGMA foreign_keys=ON");
	if (!initialized) {
		agi::io::Save out(marker, true);
		out.Get() << marker_text;
		out.Commit();
	}
}

void Index::CheckLocation() const {
	int moved = 0;
	auto result = sqlite3_file_control(db.get(), "main", SQLITE_FCNTL_HAS_MOVED, &moved);
	if (!fs::is_regular_file(file) || Linked(file) || (result == SQLITE_OK && moved))
		throw Error("The workbench database changed location. Reopen it at " + file.string());
	if (result != SQLITE_OK && result != SQLITE_NOTFOUND) throw Error(sqlite3_errstr(result));
}

void Index::Remember(Manifest const& m) {
	CheckLocation();
	std::optional<Transaction> write;
	if (sqlite3_get_autocommit(db.get())) write.emplace(db.get());
	CheckReserved(db.get(), m.id, m.root);
	auto stmt = Prepare(db.get(), "INSERT INTO locations(id,kind,name,root,search_text) VALUES(?1,?2,?3,?4,?5) "
	                    "ON CONFLICT(id) DO UPDATE SET name=excluded.name,search_text=excluded.search_text "
	                    "WHERE locations.root=excluded.root AND locations.kind=excluded.kind");
	// The details as this manifest has them; edits made elsewhere are searchable after the project is next opened here.
	auto const& about = m.metadata;
	std::string text = m.name;
	for (auto const* field : {&about.description, &about.source, &about.source_language, &about.target_language, &about.owner})
		if (!field->empty()) text += "\n" + *field;
	for (auto const& tag : about.tags) text += "\n" + tag;
	std::array<std::string, 5> values{m.id, KindName(m.kind), m.name, m.root.string(), SearchKey(text)};
	for (int i = 0; i < 5; ++i)
		if (sqlite3_bind_text(stmt.get(), i+1, values[i].c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
			throw Error(sqlite3_errmsg(db.get()));
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) throw Error(sqlite3_errmsg(db.get()));
	if (!sqlite3_changes(db.get())) throw Error("This project was removed from management or is registered elsewhere. Use Register Existing Folder to check its registration.");
	if (write) write->Commit();
}

Location Index::RegisteredLocation(std::string const& id) const {
	CheckLocation();
	auto row = Prepare(db.get(), "SELECT name,root,generation FROM locations WHERE id=? AND root IS NOT NULL");
	Bind(row, 1, id);
	if (!Row(row)) throw Error("The project is no longer registered.");
	Location location{id, Text(row, 0), Path(Text(row, 1))};
	location.generation = Number(row, 2);
	return location;
}

int64_t Index::PendingTasks(std::string const& id) const {
	CheckLocation();
	auto row = Prepare(db.get(), "SELECT count(*) FROM tasks WHERE project_id=? AND state NOT IN ('succeeded','cancelled','failed')");
	Bind(row, 1, id); Row(row); return Number(row, 0);
}

namespace {
bool SameLocation(Location const& left, Location const& right) {
	return left.id == right.id && left.root == right.root && left.generation == right.generation;
}

std::string TaskScope(sqlite3* db, std::string const& id) {
	auto rows = Prepare(db, "SELECT task_id,state FROM tasks WHERE project_id=? AND state NOT IN ('succeeded','cancelled','failed') ORDER BY task_id");
	Bind(rows, 1, id);
	std::string result;
	while (Row(rows)) result += Text(rows, 0) + '\0' + Text(rows, 1) + '\0';
	return result;
}

void CheckRemovalScope(sqlite3* db, Path const& database, Location const& location) {
	for (Path directory(fs::canonical(database.parent_path()));; directory = directory.parent_path()) {
		std::error_code ignored;
		if (ContainsPath(location.root, directory) || fs::equivalent(location.root, directory, ignored))
			throw Error("The project directory contains the workbench database.");
		if (directory == directory.root_path()) break;
	}
	auto rows = Prepare(db, "SELECT root FROM locations WHERE root IS NOT NULL AND id<>?");
	Bind(rows, 1, location.id);
	while (Row(rows)) {
		Path root(Text(rows, 0));
		if (ContainsPath(location.root, root)) throw Error("The project contains another registered project: " + root.string());
	}
}

bool SameSeries(std::optional<Manifest> const& left, std::optional<Manifest> const& right) {
	return left && right ? left->root == right->root && left->bytes == right->bytes : !left && !right;
}

void ConfirmPreview(FolderRemoval const& expected, FolderRemoval const& current) {
	if (!SameLocation(expected.location, current.location) || expected.project.bytes != current.project.bytes ||
	    !SameSeries(expected.series, current.series) || expected.files != current.files || expected.tasks != current.tasks ||
	    expected.identity != current.identity || expected.scope != current.scope || expected.task_scope != current.task_scope)
		throw Error("The project, series membership, files or tasks changed. Review the removal again.");
}

struct RemovalRecord {
	Location location;
	std::string series_id, membership;
	Path series_root, staged;
	std::string identity, scope, phase;
};

std::vector<RemovalRecord> RemovalRecords(sqlite3* db) {
	auto rows = Prepare(db, "SELECT project_id,name,folder_removals.root,folder_removals.generation,"
	                        "series_id,membership,series_root,staged,identity,scope,phase FROM folder_removals JOIN locations ON id=project_id");
	std::vector<RemovalRecord> records;
	while (Row(rows)) {
		RemovalRecord record{{Text(rows, 0), Text(rows, 1), Path(Text(rows, 2))}, Text(rows, 4), Text(rows, 5),
		                     Path(Text(rows, 6)), Path(Text(rows, 7)), Text(rows, 8), Text(rows, 9), Text(rows, 10)};
		record.location.generation = Number(rows, 3);
		auto const& root = record.location.root;
		if (!ValidId(record.location.id) || !root.is_absolute() || root != root.lexically_normal() || root == root.root_path() ||
		    (!record.series_root.empty() && (!ValidId(record.series_id) || record.membership.empty() || !record.series_root.is_absolute() ||
		                                    root == record.series_root || !ContainsPath(record.series_root, root))))
			throw Error("Invalid folder removal record.");
		if (!record.staged.empty()) {
			constexpr std::string_view prefix = ".aegisub-remove-";
			auto wrapper = record.staged.parent_path();
			auto name = wrapper.filename().string();
			if (wrapper.parent_path() != root.parent_path() || record.staged.filename() != root.filename() ||
			    !name.starts_with(prefix) || !ValidId(name.substr(prefix.size())))
				throw Error("Invalid staged folder removal record.");
		}
		records.push_back(std::move(record));
	}
	return records;
}

void CleanStage(RemovalRecord const& record) {
	if (record.staged.empty()) return;
	std::error_code ignored;
	auto wrapper = record.staged.parent_path();
	if (!fs::is_directory(fs::symlink_status(wrapper, ignored))) return;
	try { InspectRemovalIdentity(wrapper); }
	catch (std::exception const&) { return; }
	fs::remove(wrapper, ignored);
}

void ClearRemoval(sqlite3* db, RemovalRecord const& record) {
	CleanStage(record);
	Update(db, "DELETE FROM folder_removals WHERE project_id=?", {record.location.id});
}

bool MatchesRemoval(RemovalRecord const& record, Path const& path) {
	if (!PathOccupied(path)) return false;
	if (record.phase == "planned") return InspectRemovalIdentity(path) == record.identity;
	auto current = InspectRemovalScope(path);
	return current.identity == record.identity && current.digest == record.scope;
}

void RollBackRemoval(sqlite3* db, RemovalRecord const& record) {
	auto const& root = record.location.root;
	if (!record.staged.empty() && PathOccupied(record.staged)) {
		if (PathOccupied(root) || !MatchesRemoval(record, record.staged)) return;
		MoveRemovalFolder(record.staged, root);
	}
	// An atomic move to Trash leaves the original directory alone on failure.
	// A surviving staged directory moved back by the user has the same identity.
	if (PathOccupied(root) && InspectRemovalIdentity(root) == record.identity) ClearRemoval(db, record);
}

bool CanRestoreRemainder(RemovalRecord const& record) {
	try {
		return record.phase != "disposed" && !record.staged.empty() && !PathOccupied(record.location.root) &&
		       PathOccupied(record.staged) && InspectRemovalIdentity(record.staged) == record.identity;
	}
	catch (std::exception const&) { return false; }
}

bool CanConfirmRemoval(RemovalRecord const& record) {
	if (record.phase == "disposed") return true;
	try {
		if (record.phase != "ready" || (!record.staged.empty() && PathOccupied(record.staged))) return false;
		auto const& root = record.location.root;
		return !PathOccupied(root) || Linked(root) || !fs::is_directory(fs::symlink_status(root)) ||
		       InspectRemovalIdentity(root) != record.identity;
	}
	catch (std::exception const&) { return false; }
}

bool OriginalRestored(RemovalRecord const& record) {
	auto const& root = record.location.root;
	try {
		if (!PathOccupied(root) || !fs::is_directory(fs::symlink_status(root))) return false;
		auto project = Open(root);
		return project.kind == Kind::Project && project.root == root && project.id == record.location.id;
	}
	catch (agi::Exception const&) { return false; }
	catch (std::exception const&) { return false; }
}

void FinalizeRemoval(sqlite3* db, RemovalRecord const& record) {
	Transaction write(db);
	auto row = Prepare(db, "SELECT root,generation FROM locations WHERE id=? AND root IS NOT NULL");
	Bind(row, 1, record.location.id);
	if (!Row(row) || Path(Text(row, 0)) != record.location.root || Number(row, 1) != record.location.generation)
		throw Error("The project registration changed while completing folder removal.");
	Detach(db, record.location.id);
	ClearRemoval(db, record);
	write.Commit();
}

void FinishInterruptedRemoval(sqlite3* db, RemovalRecord const& record) {
	if (OriginalRestored(record)) {
		ClearRemoval(db, record);
		return;
	}
	if (!record.series_root.empty()) {
		// Only remove the confirmed member. Later series changes to other members are preserved.
		WriteLock lock(ProjectWriteLock(record.series_root));
		auto series = Open(record.series_root);
		if (series.kind != Kind::Series || series.root != record.series_root || series.id != record.series_id)
			throw Error("The original parent series is unavailable: " + record.series_root.string());
		Path relative(record.location.root.lexically_relative(record.series_root));
		if (EpisodeMembership(series, record.location.id, relative) == record.membership) {
			auto output = PrepareEpisodeRemoval(series, record.location.id, relative);
			if (output) CommitEpisodeRemoval(series, *output);
		}
	}
	FinalizeRemoval(db, record);
}
}

FolderRemoval Index::PreviewFolderRemoval(Location const& expected) const {
	auto location = RegisteredLocation(expected.id);
	if (!SameLocation(location, expected)) throw Error("The project registration changed. Refresh it first.");
	CheckReserved(db.get(), location.id, location.root);
	CheckInactive(db.get(), location.id);
	CheckRemovalScope(db.get(), file, location);
	auto scope = InspectRemovalScope(location.root);
	auto project = Open(location.root);
	if (project.kind != Kind::Project || project.id != location.id || project.root != location.root)
		throw Error("The selected directory no longer contains this project.");
	auto series = ParentSeries(project);
	return {std::move(location), std::move(project), std::move(series), scope.files, PendingTasks(expected.id),
	        std::move(scope.identity), std::move(scope.digest), TaskScope(db.get(), expected.id)};
}

void Index::RemoveFolder(FolderRemoval const& expected, FolderDisposition mode,
                         std::function<void(Path const&)> const& dispose) {
	CheckLocation();
	RecoverInterrupted();
	WriteLock owner(file.parent_path() / "removals.lock");
	auto current = PreviewFolderRemoval(expected.location);
	ConfirmPreview(expected, current);
	auto const root = current.location.root;
	std::optional<WriteLock> series_lock, project_lock;
	if (current.series) series_lock.emplace(ProjectWriteLock(current.series->root));
	project_lock.emplace(ProjectWriteLock(root));
	RemovalRecord record;
	std::unique_ptr<agi::io::Save> episode_update;
	bool stage_created = false;
	try {
		Transaction mark(db.get());
		current = PreviewFolderRemoval(expected.location);
		ConfirmPreview(expected, current);
		record = {current.location, {}, {}, {}, {}, current.identity, current.scope, "ready"};
		if (current.series) {
			record.series_id = current.series->id;
			record.series_root = current.series->root;
			Path relative(root.lexically_relative(record.series_root));
			record.membership = EpisodeMembership(*current.series, current.project.id, relative);
			episode_update = PrepareEpisodeRemoval(*current.series, current.project.id, relative);
			if (record.membership.empty() || !episode_update) throw Error("The episode membership changed. Refresh the series.");
		}
		if (mode == FolderDisposition::Permanent) {
			record.staged = root.parent_path() / (".aegisub-remove-" + NewId()) / root.filename();
			record.phase = "planned";
			CreateRemovalStage(record.staged.parent_path());
			stage_created = true;
		}
		auto insert = Prepare(db.get(), "INSERT INTO folder_removals VALUES(?,?,?,?,?,?,?,?,?,?)");
		Bind(insert, 1, record.location.id); Bind(insert, 2, root.string()); Bind(insert, 3, record.location.generation);
		Bind(insert, 4, record.series_id); Bind(insert, 5, record.series_root.string()); Bind(insert, 6, record.membership);
		Bind(insert, 7, record.staged.string()); Bind(insert, 8, record.identity); Bind(insert, 9, record.scope); Bind(insert, 10, record.phase);
		Done(insert);
		mark.Commit();
	}
	catch (...) {
		if (stage_created) CleanStage(record);
		throw;
	}
	// A Windows lock handle inside the directory can prevent a native move.
	project_lock.reset();
	auto const& target = record.staged.empty() ? root : record.staged;
	try {
		if (!record.staged.empty()) {
			MoveRemovalFolder(root, target);
			auto staged = InspectRemovalScope(target);
			if (staged.identity != record.identity || staged.digest != record.scope) {
				// The move completed, but the disposer has never seen this directory.
				MoveRemovalFolder(target, root);
				throw Error("The project directory contents changed before removal.");
			}
			Update(db.get(), "UPDATE folder_removals SET phase='ready' WHERE project_id=?", {record.location.id});
			record.phase = "ready";
		}
		else if (!MatchesRemoval(record, root)) throw Error("The project directory contents changed before removal.");
		dispose(target);
		if (PathOccupied(target)) throw Error("The disposal did not remove the project directory: " + target.string());
		Update(db.get(), "UPDATE folder_removals SET phase='disposed' WHERE project_id=?", {record.location.id});
	}
	catch (...) {
		try { RollBackRemoval(db.get(), record); }
		catch (...) {
			throw Error("Could not restore the project directory. Check " + target.string() + " and " + root.string());
		}
		if (!record.staged.empty() && PathOccupied(record.staged))
			throw Error("Permanent removal did not finish. Check the remaining files at " + record.staged.string());
		throw;
	}
	if (OriginalRestored(record)) {
		ClearRemoval(db.get(), record);
		throw Error("The project directory was restored before the removal could be completed.");
	}
	if (episode_update) CommitEpisodeRemoval(*current.series, *episode_update);
	FinalizeRemoval(db.get(), record);
}

std::vector<Location> Index::UncertainFolderRemovals() const {
	CheckLocation();
	std::vector<Location> result;
	for (auto const& record : RemovalRecords(db.get()))
		result.push_back(record.location);
	return result;
}

std::optional<FolderRemovalRecovery> Index::FolderRecovery(Location const& expected) const {
	CheckLocation();
	for (auto const& record : RemovalRecords(db.get())) {
		if (SameLocation(expected, record.location))
			return FolderRemovalRecovery{record.staged, CanConfirmRemoval(record), CanRestoreRemainder(record)};
	}
	return {};
}

void Index::ConfirmFolderRemoval(Location const& expected) {
	CheckLocation();
	WriteLock owner(file.parent_path() / "removals.lock");
	for (auto const& record : RemovalRecords(db.get())) {
		if (!SameLocation(expected, record.location)) continue;
		if (!CanConfirmRemoval(record))
			throw Error("The interrupted folder removal cannot be confirmed at this location.");
		Update(db.get(), "UPDATE folder_removals SET phase='disposed' WHERE project_id=?", {record.location.id});
		FinishInterruptedRemoval(db.get(), record);
		return;
	}
	throw Error("The pending folder removal changed. Refresh it first.");
}

void Index::RestoreFolderRemainder(Location const& expected) {
	CheckLocation();
	WriteLock owner(file.parent_path() / "removals.lock");
	for (auto const& record : RemovalRecords(db.get())) {
		if (!SameLocation(expected, record.location)) continue;
		if (!CanRestoreRemainder(record)) throw Error("The remaining project directory cannot be restored at this location.");
		MoveRemovalFolder(record.staged, record.location.root);
		if (InspectRemovalIdentity(record.location.root) != record.identity) {
			MoveRemovalFolder(record.location.root, record.staged);
			throw Error("The remaining project directory changed before it could be restored.");
		}
		ClearRemoval(db.get(), record);
		return;
	}
	throw Error("The pending folder removal changed. Refresh it first.");
}

void Index::RecoverFolderRemovals() {
	if (!Scalar(db.get(), "SELECT EXISTS(SELECT 1 FROM folder_removals)")) return;
	WriteLock owner(file.parent_path() / "removals.lock", true);
	if (!owner.Acquired()) return;
	for (auto const& record : RemovalRecords(db.get())) {
		try {
			if (record.phase == "disposed")
				FinishInterruptedRemoval(db.get(), record);
			else RollBackRemoval(db.get(), record);
		}
		catch (agi::Exception const&) { /* Keep the journal until the original locations are available. */ }
		catch (std::exception const&) { /* Other projects remain available while this removal is pending. */ }
	}
}

void Index::Unmanage(Location const& expected) {
	CheckLocation();
	RecoverInterrupted();
	Transaction write(db.get());
	auto location = RegisteredLocation(expected.id);
	if (location.root != expected.root || location.generation != expected.generation) throw Error("The project registration changed. Refresh it first.");
	CheckReserved(db.get(), expected.id, location.root);
	Detach(db.get(), expected.id);
	write.Commit();
}

void Index::RegisterExisting(Manifest const& expected) {
	CheckLocation();
	Transaction write(db.get());
	auto actual = Open(expected.root);
	if (actual.id != expected.id || actual.root != expected.root || actual.kind != expected.kind) throw Error("The selected folder changed.");
	Update(db.get(), "UPDATE locations SET root=?,last_root=NULL,generation=generation+1 WHERE id=? AND kind=? AND root IS NULL",
	       {actual.root.string(), actual.id, KindName(actual.kind)});
	Remember(actual);
	Update(db.get(), "UPDATE tasks SET state=(SELECT previous_state FROM paused_tasks WHERE task_id=tasks.task_id) "
	       "WHERE project_id=? AND state='paused_project' AND task_id IN (SELECT task_id FROM paused_tasks)", {actual.id});
	Update(db.get(), "DELETE FROM paused_tasks WHERE task_id IN (SELECT task_id FROM tasks WHERE project_id=?)", {actual.id});
	write.Commit();
}

namespace {
// The manifest at a folder if it holds the given ID and kind; nothing when the folder is gone or holds something else.
std::optional<Manifest> Holding(Path const& root, std::string const& id, Kind kind) {
	try {
		if (root.empty() || !root.is_absolute() || Linked(root) || !fs::is_directory(root)) return {};
		auto m = Open(root);
		if (m.id == id && m.kind == kind) return m;
	}
	catch (agi::Exception const&) {}
	catch (std::exception const&) {}
	return {};
}
}

PlacementCheck Index::CheckPlacement(Manifest const& found) const {
	CheckLocation();
	auto row = Prepare(db.get(), "SELECT kind,name,root,generation FROM locations WHERE id=?");
	Bind(row, 1, found.id);
	if (!Row(row)) return {Placement::New, {}};
	if (Text(row, 0) != KindName(found.kind)) throw Error("This ID is registered here for a different kind of folder.");
	Location registered{found.id, Text(row, 1), {}};
	registered.generation = Number(row, 3);
	if (sqlite3_column_type(row.get(), 2) == SQLITE_NULL) return {Placement::Detached, registered};
	registered.root = Path(Text(row, 2));
	if (registered.root == found.root) return {Placement::Registered, registered};
	return {Holding(registered.root, found.id, found.kind) ? Placement::Duplicate : Placement::Moved, registered};
}

void Index::Relocate(Manifest const& found, Location const& expected) {
	CheckLocation();
	Transaction write(db.get());
	auto check = CheckPlacement(found);
	if ((check.state != Placement::Moved && check.state != Placement::Duplicate) || check.registered.root != expected.root
	    || check.registered.generation != expected.generation)
		throw Error("The registration changed. Open the folder again.");
	CheckReserved(db.get(), found.id, expected.root);
	CheckReserved(db.get(), found.id, found.root);
	CheckInactive(db.get(), found.id);
	if (!Holding(found.root, found.id, found.kind)) throw Error("The folder changed. Open it again.");
	auto other = Prepare(db.get(), "SELECT name FROM locations WHERE root=? AND id<>?");
	Bind(other, 1, found.root.string()); Bind(other, 2, found.id);
	if (Row(other)) throw Error("This folder is registered for " + Text(other, 0) + ". Remove that registration first.");
	Update(db.get(), "UPDATE locations SET root=?,generation=generation+1 WHERE id=?", {found.root.string(), found.id});
	// Another copy may hold other files: the list comes from a scan of this folder.
	Update(db.get(), "DELETE FROM file_entries WHERE project_id=?", {found.id});
	Update(db.get(), "DELETE FROM scan_state WHERE project_id=?", {found.id});
	Remember(found);
	write.Commit();
}

FolderMoveOutcome Index::MoveFolder(FolderMovePreview const& preview, std::stop_token stop, CopyProgress const& progress) {
	CheckLocation();
	auto const& folder = preview.folder;
	if (CheckPlacement(folder).state != Placement::Registered) throw Error("Register this folder here before moving it.");
	CheckReserved(db.get(), folder.id, folder.root);
	CheckInactive(db.get(), folder.id);
	for (auto const& episode : preview.episodes) {
		CheckReserved(db.get(), episode.id, episode.root);
		CheckInactive(db.get(), episode.id);
	}
	auto old_root = folder.root;
	return workbench::MoveFolder(preview, [&](Manifest const& moved) {
		Transaction write(db.get());
		// Everything registered inside the folder moved with it: the folder itself and the episodes of a series.
		std::vector<std::pair<std::string, Path>> inside;
		auto rows = Prepare(db.get(), "SELECT id,root FROM locations WHERE root IS NOT NULL");
		while (Row(rows)) {
			Path root(Text(rows, 1));
			if (!ContainsPath(old_root, root)) continue;
			Path below(root.lexically_relative(old_root));
			inside.emplace_back(Text(rows, 0), below == Path(".") ? moved.root : moved.root / below);
		}
		for (auto const& [id, root] : inside)
			Update(db.get(), "UPDATE locations SET root=?,generation=generation+1 WHERE id=?", {root.string(), id});
		Remember(moved);
		write.Commit();
	}, stop, progress);
}

EpisodePlacement Index::PlaceEpisodes(Manifest const& series) {
	CheckLocation();
	if (series.kind != Kind::Series) throw Error("Only a series has episodes.");
	if (CheckPlacement(series).state != Placement::Registered) throw Error("Register the series at this folder first.");
	EpisodePlacement result;
	for (auto const& episode : series.episodes) {
		auto label = episode.label.empty() ? episode.relative.generic_string() : episode.label;
		auto child = Holding(series.root / episode.relative, episode.project_id, Kind::Project);
		if (!child) {
			++result.missing;
			result.notes.push_back(label + ": not found at " + episode.relative.generic_string());
			continue;
		}
		auto check = CheckPlacement(*child);
		switch (check.state) {
			case Placement::New: Remember(*child); ++result.registered; break;
			case Placement::Moved: Relocate(*child, check.registered); ++result.relocated; break;
			case Placement::Duplicate:
				++result.duplicates;
				result.notes.push_back(label + ": also at " + check.registered.root.string() + ". Open the episode to choose.");
				break;
			case Placement::Registered: case Placement::Detached: break;
		}
	}
	return result;
}

Manifest Index::AddEpisode(Manifest const& series, Manifest const& child, std::string const& label) {
	CheckLocation();
	std::vector<Location> others;
	{
		auto rows = Prepare(db.get(), "SELECT id,name,root FROM locations WHERE kind='series' AND root IS NOT NULL AND id<>?");
		Bind(rows, 1, series.id);
		while (Row(rows)) others.push_back({Text(rows, 0), Text(rows, 1), Path(Text(rows, 2))});
	}
	for (auto const& location : others) {
		if (!location.root.is_absolute()) continue;
		std::optional<Manifest> other;
		try {
			if (!Linked(location.root) && fs::is_regular_file(location.root / ".aeg/series.json")) other = Open(location.root);
		}
		catch (agi::Exception const&) { continue; }
		catch (std::out_of_range const&) { continue; }
		catch (std::runtime_error const&) { continue; }
		if (other && other->kind == Kind::Series && other->id == location.id)
			for (auto const& member : other->episodes)
				if (member.project_id == child.id) throw Error("This project already belongs to another series: " + other->name);
	}
	// The manifest owns membership. If the final database commit fails, retrying
	// the same link restores the local positions without appending another entry.
	Transaction positions(db.get());
	Remember(series);
	auto latest = Open(child.root);
	if (latest.id != child.id || latest.kind != Kind::Project) throw Error("The episode folder contains a different project");
	Remember(latest);
	auto updated = LinkEpisode(series, latest, label);
	Remember(updated);
	positions.Commit();
	return updated;
}

void Index::Visit(Manifest const& project, std::string const& page) {
	if (!page.empty() && page != "home" && page != "dashboard" && page != "series" && page != "files" && page != "tasks" && page != "downloads")
		throw Error("Invalid workbench page");
	CheckLocation();
	Transaction write(db.get());
	Remember(project);
	auto stmt = Prepare(db.get(), page.empty()
	    ? "UPDATE visits SET status=?2,updated_at=?3,cover=?4 WHERE project_id=?1"
	    : "INSERT OR REPLACE INTO visits(project_id,status,updated_at,cover,page) VALUES(?1,?2,?3,?4,?5)");
	Bind(stmt, 1, project.id); Bind(stmt, 2, project.metadata.status);
	Bind(stmt, 3, project.updated_at); Bind(stmt, 4, project.cover.generic_string());
	if (!page.empty()) Bind(stmt, 5, page);
	Done(stmt);
	write.Commit();
}

std::vector<Location> Index::List(int offset, int count, LibraryView view, std::string const& search, std::string const& status) const {
	CheckLocation();
	Page(offset, count);
	auto stmt = Prepare(db.get(), "SELECT id,name,root,coalesce(page,''),coalesce(status,''),coalesce(updated_at,0),coalesce(cover,''),generation "
	    "FROM locations LEFT JOIN visits ON id=project_id "
	    "WHERE root IS NOT NULL AND (?3=0 OR (?3=1 AND kind='series') OR (?3=2 AND visits.rowid IS NOT NULL)) "
	    "AND (?4='' OR instr(lower(name),lower(?4)) OR instr(lower(root),lower(?4))) "
	    "AND (?5='' OR status=?5) "
	    "ORDER BY CASE WHEN ?3=2 THEN visits.rowid END DESC,name COLLATE NOCASE,id LIMIT ?1 OFFSET ?2");
	Bind(stmt, 1, count);
	Bind(stmt, 2, offset);
	Bind(stmt, 3, static_cast<int>(view));
	Bind(stmt, 4, search);
	Bind(stmt, 5, status);
	std::vector<Location> result;
	while (Row(stmt)) {
		auto id = Text(stmt, 0), name = Text(stmt, 1), root = Text(stmt, 2);
		if (!ValidId(id) || !ValidDisplayName(name) || !Path(root).is_absolute()) throw Error("Invalid project location");
		auto cover = Path(Text(stmt, 6));
		if (!cover.empty() && cover.parent_path() != Path(".aeg/covers")) throw Error("Invalid cached project cover");
		result.push_back({std::move(id), std::move(name), Path(root), Text(stmt, 3), Text(stmt, 4), Number(stmt, 5), std::move(cover), Number(stmt, 7)});
	}
	return result;
}

namespace {
Manifest CurrentProject(sqlite3* db, std::string const& id) {
	auto stmt = Prepare(db, "SELECT root FROM locations WHERE id=?1 AND kind='project' AND root IS NOT NULL");
	Bind(stmt, 1, id);
	if (!Row(stmt)) throw Error("The project location is unavailable");
	Path root(Text(stmt, 0));
	CheckReserved(db, id, root);
	if (!root.is_absolute() || Linked(root)) throw Error("Invalid project location");
	auto project = Open(root);
	if (project.id != id || project.kind != Kind::Project || project.root != root) throw Error("This folder now contains a different project");
	return project;
}
void ConfirmLocation(sqlite3* db, Manifest const& expected) {
	if (CurrentProject(db, expected.id).root != expected.root) throw Error("The project moved. Reopen it first.");
}
}

ScanState Index::Scan(std::string const& project_id) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT generation,files FROM scan_state WHERE project_id=?");
	Bind(stmt, 1, project_id);
	return Row(stmt) ? ScanState{Number(stmt, 0), Number(stmt, 1)} : ScanState{};
}

FileView MediaKind(std::string_view path) {
	auto pos = path.find_last_of('.');
	if (pos == path.npos) return FileView::All;
	auto ext = path.substr(pos);
	auto matches = [&](std::string_view lower) {
		return ext.size() == lower.size() && std::equal(ext.begin(), ext.end(), lower.begin(), [](char a, char b) {
			return (a >= 'A' && a <= 'Z' ? a + ('a' - 'A') : a) == b;
		});
	};
	for (auto s : {".ass", ".ssa", ".srt", ".sub", ".ttxt", ".txt"})
		if (matches(s)) return FileView::Subtitles;
	for (auto s : {".mkv", ".mp4", ".mov", ".avi", ".webm", ".m4v", ".ts", ".m2ts", ".mpeg", ".mpg", ".wmv", ".flv",
	               ".avs", ".y4m", ".yuv", ".asf", ".d2v", ".h264", ".hevc", ".ogm"})
		if (matches(s)) return FileView::Video;
	return FileView::All;
}

bool Index::RecordFile(Manifest const& project, Path const& relative, FileEvent event) {
	CheckLocation();
	Transaction write(db.get());
	CheckReserved(db.get(), project.id, project.root);
	auto row = Prepare(db.get(), "SELECT id FROM locations WHERE root=? AND kind='project'");
	Bind(row, 1, project.root.string());
	if (!Row(row) || Text(row, 0) != project.id) return false;
	ResolveProjectFile(project, relative);
	Update(db.get(), "INSERT OR REPLACE INTO recent_files(project_id,path) VALUES(?,?)", {project.id, relative.generic_string()});
	Update(db.get(), "DELETE FROM recent_files WHERE project_id=?1 AND rowid NOT IN "
	       "(SELECT rowid FROM recent_files WHERE project_id=?1 ORDER BY rowid DESC LIMIT 100)", {project.id});
	std::string proposed;
	if (event == FileEvent::Saved && project.metadata.status == "todo") proposed = "doing";
	if (event == FileEvent::Exported && (project.metadata.status == "doing" || project.metadata.status == "todo")) proposed = "review";
	if (!proposed.empty()) {
		auto stmt = Prepare(db.get(), "INSERT OR REPLACE INTO status_hints(project_id,token,revision,status) VALUES(?,?,?,?)");
		Bind(stmt, 1, project.id); Bind(stmt, 2, NewId()); Bind(stmt, 3, project.revision); Bind(stmt, 4, proposed); Done(stmt);
	}
	write.Commit();
	return true;
}

std::optional<StatusHint> Index::SuggestedStatus(Manifest const& project) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT token,status FROM status_hints WHERE project_id=? AND revision=?");
	Bind(stmt, 1, project.id); Bind(stmt, 2, project.revision);
	if (Row(stmt)) return StatusHint{Text(stmt, 0), Text(stmt, 1)};
	if (project.metadata.status != "todo") return {};
	auto task = Prepare(db.get(), "SELECT task_id FROM (SELECT t.task_id FROM tasks t WHERE t.project_id=?1 "
	    "AND t.source_kind='web' AND t.state='succeeded' AND t.updated_at>=?2 "
	    "AND EXISTS(SELECT 1 FROM outputs o WHERE o.task_id=t.task_id AND o.stage='registered') "
	    "AND NOT EXISTS(SELECT 1 FROM outputs o WHERE o.task_id=t.task_id AND o.stage<>'registered') "
	    "ORDER BY t.updated_at DESC,t.rowid DESC LIMIT 1) "
	    "WHERE task_id NOT IN (SELECT task_id FROM reviewed_downloads WHERE project_id=?1)");
	Bind(task, 1, project.id); Bind(task, 2, project.updated_at);
	if (Row(task)) return StatusHint{Text(task, 0), "doing", true};
	return {};
}

Manifest Index::ResolveSuggestion(Manifest const& project, StatusHint const& hint, bool accept) {
	CheckLocation();
	Transaction write(db.get());
	auto latest = CurrentProject(db.get(), project.id);
	auto saved = SuggestedStatus(latest);
	if (!saved || saved->token != hint.token || project.bytes != latest.bytes) throw Error("This suggestion changed. Refresh the dashboard.");
	if (accept) {
		auto values = latest.metadata;
		values.status = saved->status;
		latest = UpdateMetadata(latest, values);
	}
	if (saved->download)
		Update(db.get(), "INSERT OR REPLACE INTO reviewed_downloads(project_id,task_id) VALUES(?,?)", {project.id, saved->token});
	else Update(db.get(), "DELETE FROM status_hints WHERE project_id=? AND token=?", {project.id, saved->token});
	write.Commit();
	return latest;
}

std::vector<FileEntry> Index::Files(std::string const& project_id, int offset, int count, FileView view,
                                    FileOrder order, bool descending, std::string const& filter) const {
	CheckLocation();
	Page(offset, count);
	bool recent = view == FileView::Recent;
	std::string sql = recent ?
	    "SELECT r.path,coalesce(f.size,0) FROM recent_files r LEFT JOIN file_entries f USING(project_id,path) WHERE r.project_id=?1" :
	    "SELECT path,size FROM file_entries r WHERE project_id=?1 AND (?4=0 OR media_kind(path)=?4)";
	if (!filter.empty()) sql += " AND r.path LIKE ?5 ESCAPE '\\'";
	char const *direction = descending ? " DESC" : "";
	if (order == FileOrder::Size) sql += std::string(" ORDER BY 2") + direction + ",1" + direction;
	else if (order == FileOrder::Name || !recent) sql += std::string(" ORDER BY 1") + direction;
	else sql += std::string(" ORDER BY r.rowid") + (descending ? "" : " DESC");
	sql += " LIMIT ?2 OFFSET ?3";
	auto stmt = Prepare(db.get(), sql.c_str());
	Bind(stmt, 1, project_id); Bind(stmt, 2, count); Bind(stmt, 3, offset);
	if (!recent) Bind(stmt, 4, static_cast<int>(view));
	if (!filter.empty()) {
		std::string pattern = "%";
		for (char c : filter) {
			if (c == '%' || c == '_' || c == '\\') pattern += '\\';
			pattern += c;
		}
		Bind(stmt, 5, pattern + "%");
	}
	std::vector<FileEntry> result;
	while (Row(stmt)) result.push_back({Path(Text(stmt, 0)), Number(stmt, 1)});
	return result;
}

std::vector<SearchResult> Index::Search(std::string const& text, std::optional<SearchKind> only, int offset, int count,
                                       std::stop_token stop) const {
	CheckLocation();
	Page(offset, count);
	CheckStop(stop);
	auto key = SearchKey(text);
	if (key.find_first_not_of(" \t\r\n") == key.npos) return {};
	// A long query over many files stops between steps once the caller no longer wants it.
	struct Interrupt {
		sqlite3* db;
		Interrupt(sqlite3* db, std::stop_token* stop) : db(db) {
			sqlite3_progress_handler(db, 2000, [](void* token) { return static_cast<std::stop_token*>(token)->stop_requested() ? 1 : 0; }, stop);
		}
		~Interrupt() { sqlite3_progress_handler(db, 0, nullptr, nullptr); }
	} interrupt(db.get(), &stop);
	auto stmt = Prepare(db.get(),
	    "SELECT k,id,name,root,path,project_id,detail,web FROM ("
	    " SELECT CASE kind WHEN 'project' THEN 0 ELSE 1 END AS k,id,name,root,'' AS path,id AS project_id,'' AS detail,0 AS web,"
	    "  instr(search_text,?1)=1 AS first,search_key(name) AS sort FROM locations"
	    "  WHERE root IS NOT NULL AND (?2<0 OR ?2=CASE kind WHEN 'project' THEN 0 ELSE 1 END) AND instr(search_text,?1)>0"
	    " UNION ALL"
	    " SELECT 2,t.task_id,t.name,coalesce(l.root,''),'',coalesce(t.project_id,''),t.state,t.source_kind='web',"
	    "  instr(search_key(t.name),?1)=1,search_key(t.name) FROM tasks t"
	    "  LEFT JOIN locations l ON l.id=t.project_id AND l.root IS NOT NULL LEFT JOIN account_profiles a ON a.account_id=t.account_id"
	    // State, source and error codes read as words: "network_timeout" is found as "network timeout".
	    "  WHERE (?2<0 OR ?2=2) AND instr(search_key(t.name||char(10)||t.task_id||char(10)||replace(t.state||char(10)||t.source_kind"
	    "   ||char(10)||t.reason,'_',' ')||char(10)||coalesce(a.site,'')),?1)>0"
	    " UNION ALL"
	    " SELECT 3,l.id,l.name,l.root,f.path,l.id,'',0,instr(f.search_key,?1)=1 OR instr(f.search_key,'/'||?1)>0,f.search_key"
	    "  FROM file_entries f JOIN locations l ON l.id=f.project_id AND l.root IS NOT NULL"
	    "  WHERE (?2<0 OR ?2=3) AND instr(f.search_key,?1)>0"
	    ") ORDER BY k,first DESC,sort,id,path LIMIT ?3 OFFSET ?4");
	Bind(stmt, 1, key);
	Bind(stmt, 2, only ? static_cast<int64_t>(*only) : -1);
	Bind(stmt, 3, count);
	Bind(stmt, 4, offset);
	std::vector<SearchResult> result;
	while (true) {
		auto step = sqlite3_step(stmt.get());
		if (step == SQLITE_DONE) break;
		if (step == SQLITE_INTERRUPT || stop.stop_requested()) throw agi::UserCancelException("Search stopped");
		if (step != SQLITE_ROW) throw Error(sqlite3_errmsg(db.get()));
		SearchResult row{static_cast<SearchKind>(Number(stmt, 0)), Text(stmt, 1), Text(stmt, 2), Path(Text(stmt, 3)),
		                 Path(Text(stmt, 4)), Text(stmt, 5), Text(stmt, 6), Number(stmt, 7) != 0};
		if (!row.root.empty() && !row.root.is_absolute()) throw Error("Invalid project location");
		result.push_back(std::move(row));
	}
	std::map<Path, bool> reachable;
	for (auto& row : result) {
		if (row.root.empty()) continue;
		auto [place, added] = reachable.try_emplace(row.root, false);
		if (added) { std::error_code error; place->second = fs::is_directory(row.root, error); }
		row.offline = !place->second;
	}
	return result;
}

SearchScope Index::Scope() const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT root,EXISTS(SELECT 1 FROM scan_state s WHERE s.project_id=id) FROM locations "
	                    "WHERE kind='project' AND root IS NOT NULL");
	SearchScope scope;
	while (Row(stmt)) {
		++scope.projects;
		if (!Number(stmt, 1)) ++scope.unscanned;
		std::error_code error;
		if (!fs::is_directory(Path(Text(stmt, 0)), error)) ++scope.offline;
	}
	return scope;
}

namespace {
// A queued or interrupted registration verifies the file at the path it recorded.
void CheckUnfinishedOutputs(sqlite3* db, std::string const& project_id, Path const& relative) {
	auto pending = Prepare(db, "SELECT o.path FROM outputs o JOIN tasks t USING(task_id) WHERE t.project_id=?1 "
	    "AND o.stage NOT IN ('registered','released') AND t.state NOT IN ('succeeded','cancelled','failed') "
	    "AND (o.path=?2 OR substr(o.path,1,length(?2)+1)=?2||'/') LIMIT 1");
	Bind(pending, 1, project_id); Bind(pending, 2, relative.generic_string());
	if (Row(pending)) throw Error("An unfinished registration task still reads " + Text(pending, 0) + ". Finish or cancel it first.");
}
void MoveIndexed(sqlite3* db, Manifest const& project, Path const& relative, Path const& moved) {
	auto from = relative.generic_string(), to = moved.generic_string();
	if (to == from) return;
	try {
		Transaction write(db);
		for (auto sql : {
		    "UPDATE OR REPLACE file_entries SET path=?3||substr(path,length(?2)+1),search_key=search_key(?3||substr(path,length(?2)+1)) "
		    "WHERE project_id=?1 AND (path=?2 OR substr(path,1,length(?2)+1)=?2||'/')",
		    "UPDATE OR REPLACE recent_files SET path=?3||substr(path,length(?2)+1) WHERE project_id=?1 AND (path=?2 OR substr(path,1,length(?2)+1)=?2||'/')",
		    "UPDATE outputs SET path=?3||substr(path,length(?2)+1) WHERE stage='registered' AND task_id IN (SELECT task_id FROM tasks WHERE project_id=?1) "
		    "AND (path=?2 OR substr(path,1,length(?2)+1)=?2||'/')"})
			Update(db, sql, {project.id, from, to});
		write.Commit();
	}
	catch (std::exception const& e) {
		throw Error(std::string("Moved, but the file list could not be updated. Rebuild the file index. ") + e.what());
	}
}
}

Manifest Index::RenameEntry(Manifest const& project, Path const& relative, std::string const& name,
                            std::function<bool(Path const&)> const& in_use) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	CheckReserved(db.get(), project.id, project.root);
	ResumeFileOperations(project);
	CheckUnfinishedOutputs(db.get(), project.id, relative);
	auto renamed = workbench::RenameEntry(project, relative, name, in_use);
	MoveIndexed(db.get(), project, relative, relative.parent_path() / name);
	return renamed;
}

MoveOutcome Index::MoveEntry(Manifest const& project, Path const& relative, Path const& folder, NameConflict conflict,
                             std::function<bool(Path const&)> const& in_use, std::stop_token stop, CopyProgress const& progress) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	CheckReserved(db.get(), project.id, project.root);
	ResumeFileOperations(project);
	CheckUnfinishedOutputs(db.get(), project.id, relative);
	if (conflict == NameConflict::Replace) CheckUnfinishedOutputs(db.get(), project.id, folder / relative.filename());
	auto result = workbench::MoveEntry(project, relative, folder, conflict, in_use, stop, progress);
	if (result.moved) {
		MoveIndexed(db.get(), project, relative, *result.moved);
		RecordLeft(project, result.left);
	}
	return result;
}

// Files a move between volumes left behind are listed again at their old place.
void Index::RecordLeft(Manifest const& project, std::vector<Path> const& left) {
	std::vector<FileEntry> files;
	for (auto const& path : left) {
		std::error_code error;
		auto file = project.root / path;
		if (!Linked(file) && fs::is_regular_file(fs::symlink_status(file)))
			files.push_back({path, static_cast<int64_t>(fs::file_size(file, error))});
	}
	try { RecordImported(project, files); } catch (std::exception const&) {}
}

UndoOutcome Index::UndoFileOperation(Manifest const& project, std::string const& event_id,
                                     std::function<bool(Path const&)> const& in_use) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	CheckReserved(db.get(), project.id, project.root);
	ResumeFileOperations(project);
	for (auto const& entry : FileHistory(project, std::numeric_limits<size_t>::max())) {
		if (entry.event_id != event_id) continue;
		CheckUnfinishedOutputs(db.get(), project.id, entry.to.empty() ? entry.from : entry.to);
		break;
	}
	auto result = workbench::UndoFileOperation(project, event_id, in_use);
	if (!result.restored) {
		MoveIndexed(db.get(), project, result.from, result.to);
		return result;
	}
	try {
		std::vector<FileEntry> files;
		auto restored = project.root / result.to;
		auto add = [&](Path const& file) {
			std::error_code error;
			if (!Linked(file) && fs::is_regular_file(fs::symlink_status(file)))
				files.push_back({Path(file.lexically_relative(project.root)), static_cast<int64_t>(fs::file_size(file, error))});
		};
		add(restored);
		if (fs::is_directory(fs::symlink_status(restored)))
			for (auto const& item : fs::recursive_directory_iterator(restored)) add(Path(item.path()));
		RecordImported(project, files);
		// The outputs whose records came back are registered again.
		Transaction write(db.get());
		for (auto const& asset : result.assets)
			Update(db.get(), "UPDATE outputs SET stage='registered', path=?3 WHERE output_id=?1 AND task_id=?2 AND stage='released'",
			       {asset.output_id, asset.task_id, asset.relative.generic_string()});
		write.Commit();
	}
	catch (std::exception const& e) {
		throw Error(std::string("Restored, but the file list could not be updated. Rebuild the file index. ") + e.what());
	}
	return result;
}

std::vector<InterruptedOperation> Index::ResumeFileOperations(Manifest const& project) {
	CheckLocation();
	auto result = workbench::ResumeFileOperations(project);
	for (auto const& step : result) {
		if (step.state != InterruptedOperation::Finished) continue;
		MoveIndexed(db.get(), project, step.from, step.to);
		RecordLeft(project, step.left);
	}
	return result;
}

void Index::DismissFileOperation(Manifest const& project, std::string const& id) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	workbench::DismissFileOperation(project, id);
}

EntryResult Index::CopyEntry(Manifest const& project, Path const& relative, Path const& folder, NameConflict conflict,
                             std::stop_token stop) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	if (conflict == NameConflict::Replace) {
		try { CheckUnfinishedOutputs(db.get(), project.id, folder / relative.filename()); }
		catch (std::exception const& e) { return {relative, {}, EntryResult::Failed, e.what(), {}}; }
	}
	auto result = workbench::CopyEntry(project, relative, folder, conflict, stop);
	try { RecordImported(project, result.files); }
	catch (std::exception const& e) {
		result.error += std::string(result.error.empty() ? "" : " ") + "Rebuild the file index to list it: " + e.what();
	}
	return result;
}

RemovalOutcome Index::RemoveEntry(Manifest const& project, Path const& relative, EntryRemoval mode,
                                  std::function<void(Path const&)> const& dispose,
                                  std::function<bool(Path const&)> const& in_use) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	CheckReserved(db.get(), project.id, project.root);
	ResumeFileOperations(project);
	CheckUnfinishedOutputs(db.get(), project.id, relative);
	auto prefix = relative.generic_string();
	// Whatever happened on disk, the index follows the manifest and the files that remain.
	auto reconcile = [&] {
		auto current = Open(project.root);
		if (current.id != project.id) return;
		Transaction write(db.get());
		auto under = " AND (path=?2 OR substr(path,1,length(?2)+1)=?2||'/')";
		for (auto table : {"file_entries", "recent_files"}) {
			auto rows = Prepare(db.get(), (std::string("SELECT path FROM ") + table + " WHERE project_id=?1" + under).c_str());
			Bind(rows, 1, project.id); Bind(rows, 2, prefix);
			std::vector<std::string> missing;
			while (Row(rows)) if (!PathOccupied(project.root / Path(Text(rows, 0)))) missing.push_back(Text(rows, 0));
			for (auto const& path : missing)
				Update(db.get(), (std::string("DELETE FROM ") + table + " WHERE project_id=? AND path=?").c_str(), {project.id, path});
		}
		// A registered output whose asset record is gone is released, so it can be registered again by choice
		// and is never restored by a later check.
		auto outputs = Prepare(db.get(), (std::string("SELECT output_id,path FROM outputs WHERE stage='registered' AND task_id IN "
		                       "(SELECT task_id FROM tasks WHERE project_id=?1)") + under).c_str());
		Bind(outputs, 1, project.id); Bind(outputs, 2, prefix);
		std::vector<std::string> released;
		while (Row(outputs)) if (!RegisteredPath(current, Path(Text(outputs, 1)))) released.push_back(Text(outputs, 0));
		for (auto const& id : released) Update(db.get(), "UPDATE outputs SET stage='released' WHERE output_id=?", {id});
		Update(db.get(), "UPDATE scan_state SET files=(SELECT count(*) FROM file_entries WHERE project_id=?1) WHERE project_id=?1", {project.id});
		write.Commit();
	};
	RemovalOutcome result;
	try { result = workbench::RemoveEntry(project, relative, mode, dispose, in_use); }
	catch (...) {
		try { reconcile(); } catch (...) {}
		throw;
	}
	try { reconcile(); }
	catch (std::exception const& e) {
		throw Error(std::string("Removed, but the file list could not be updated. Rebuild the file index. ") + e.what());
	}
	return result;
}

void Index::RecordImported(Manifest const& project, std::vector<FileEntry> const& files) {
	CheckLocation();
	if (files.empty()) return;
	Transaction write(db.get());
	ConfirmLocation(db.get(), project);
	// An unscanned project gets its list from the first scan instead.
	if (!Scan(project.id).generation) return;
	auto insert = Prepare(db.get(), "INSERT OR REPLACE INTO file_entries(project_id,path,size,search_key) VALUES(?1,?2,?3,search_key(?2))");
	for (auto const& file : files) {
		Bind(insert, 1, project.id); Bind(insert, 2, file.relative.generic_string()); Bind(insert, 3, file.bytes);
		Done(insert);
		sqlite3_reset(insert.get());
	}
	Update(db.get(), "UPDATE scan_state SET files=(SELECT count(*) FROM file_entries WHERE project_id=?1) WHERE project_id=?1", {project.id});
	write.Commit();
}

namespace {
// Lists the regular files under a project folder the way a full scan does: workbench data, links, working files,
// nested projects and the workbench data directory stay out.
template<class Found>
void WalkIndexed(Path const& root, Path const& start, Path const& machine, std::stop_token const& stop, Found found) {
	for (fs::recursive_directory_iterator it(start), end; it != end; ++it) {
		CheckStop(stop);
		Path path(it->path());
		auto name = path.filename();
		if (Linked(path) || InternalDirectoryName(name) || WorkingFile(name)) { it.disable_recursion_pending(); continue; }
		if (it->is_directory()) {
			if (fs::equivalent(path, machine) || fs::exists(path / ".aeg") || Linked(path / ".aeg"))
				it.disable_recursion_pending();
			continue;
		}
		if (!it->is_regular_file()) continue;
		auto bytes = it->file_size();
		if (bytes > static_cast<uintmax_t>((std::numeric_limits<int64_t>::max)())) throw Error("File is too large to index");
		found(Path(path.lexically_relative(root)).generic_string(), static_cast<int64_t>(bytes));
	}
}
// Whether a full scan would reach this place: every folder above it is an ordinary one of this project.
bool ScannedPlace(Path const& root, Path const& relative, Path const& machine) {
	if (relative.empty() || relative.has_root_path() || relative != relative.lexically_normal()) return false;
	Path folder = root;
	for (auto const& item : relative) {
		Path part(item);
		if (part == "." || part == ".." || InternalDirectoryName(part) || WorkingFile(part)) return false;
		std::error_code error;
		if (folder != root && (Linked(folder) || fs::exists(folder / ".aeg", error) || Linked(folder / ".aeg")
		                       || fs::equivalent(folder, machine, error)))
			return false;
		folder /= part;
	}
	return true;
}
}

void Index::RebuildFiles(Manifest const& project, std::stop_token stop) {
	CheckStop(stop);
	CheckLocation();
	ConfirmLocation(db.get(), project);
	auto registration = RegisteredLocation(project.id).generation;
	auto before = Scan(project.id);
	if (before.generation == (std::numeric_limits<int64_t>::max)()) throw Error("File index generation limit reached");
	Path machine(fs::canonical(file.parent_path()));
	if (fs::equivalent(project.root, machine)) throw Error("The workbench data directory cannot be indexed as a project");
	// Only the connection-local staging table is written during the directory walk.
	Sql(db.get(), "CREATE TEMP TABLE IF NOT EXISTS scanning(path TEXT PRIMARY KEY,size INTEGER NOT NULL) WITHOUT ROWID");
	int64_t total = 0;
	{
		Transaction staging(db.get(), false);
		Sql(db.get(), "DELETE FROM temp.scanning");
		auto insert = Prepare(db.get(), "INSERT INTO temp.scanning VALUES(?,?)");
		WalkIndexed(project.root, project.root, machine, stop, [&](std::string const& path, int64_t bytes) {
			Bind(insert, 1, path);
			Bind(insert, 2, bytes);
			Done(insert);
			sqlite3_reset(insert.get());
			++total;
		});
		staging.Commit();
	}
	if (file_operation_hooks.step) file_operation_hooks.step("index:walked");
	Transaction publish(db.get());
	CheckLocation();
	ConfirmLocation(db.get(), project);
	if (RegisteredLocation(project.id).generation != registration) throw Error("The project registration changed during the scan.");
	if (Scan(project.id).generation != before.generation) throw Error("Another scan already updated this project");
	Update(db.get(), "DELETE FROM file_entries WHERE project_id=?", {project.id});
	Update(db.get(), "INSERT INTO file_entries(project_id,path,size,search_key) SELECT ?,path,size,search_key(path) FROM temp.scanning", {project.id});
	auto state = Prepare(db.get(), "INSERT INTO scan_state VALUES(?,?,?,?) ON CONFLICT(project_id) DO UPDATE SET "
	                     "generation=excluded.generation,files=excluded.files,scanned_at=excluded.scanned_at");
	Bind(state, 1, project.id); Bind(state, 2, before.generation + 1); Bind(state, 3, total); Bind(state, 4, Now());
	Done(state);
	CheckStop(stop);
	publish.Commit();
}

bool Index::ApplyChanges(Manifest const& project, std::vector<Path> const& changed, std::stop_token stop) {
	CheckStop(stop);
	CheckLocation();
	ConfirmLocation(db.get(), project);
	if (!Scan(project.id).generation) return false;
	Path machine(fs::canonical(file.parent_path()));
	// A change notice only says where to look: each place is read again from the disk.
	std::set<std::string> cleared;
	std::map<std::string, int64_t> found;
	for (auto const& relative : changed) {
		CheckStop(stop);
		if (!ScannedPlace(project.root, relative, machine)) continue;
		cleared.insert(relative.generic_string());
		auto path = project.root / relative;
		std::error_code error;
		auto status = fs::symlink_status(path, error);
		if (error || Linked(path)) continue;
		if (fs::is_regular_file(status)) {
			auto bytes = fs::file_size(path, error);
			if (!error && bytes <= static_cast<uintmax_t>((std::numeric_limits<int64_t>::max)()))
				found[relative.generic_string()] = static_cast<int64_t>(bytes);
		}
		else if (fs::is_directory(status) && !fs::exists(path / ".aeg", error) && !Linked(path / ".aeg")
		         && !fs::equivalent(path, machine, error)) {
			try {
				WalkIndexed(project.root, path, machine, stop, [&](std::string const& item, int64_t bytes) { found[item] = bytes; });
			}
			catch (fs::filesystem_error const&) {
				// It went away while it was read; a later notice for it brings what is left.
			}
		}
	}
	Transaction write(db.get());
	ConfirmLocation(db.get(), project);
	if (!Scan(project.id).generation) return false;
	for (auto const& path : cleared)
		Update(db.get(), "DELETE FROM file_entries WHERE project_id=?1 AND (path=?2 OR substr(path,1,length(?2)+1)=?2||'/')", {project.id, path});
	auto insert = Prepare(db.get(), "INSERT OR REPLACE INTO file_entries(project_id,path,size,search_key) VALUES(?1,?2,?3,search_key(?2))");
	for (auto const& [path, bytes] : found) {
		Bind(insert, 1, project.id); Bind(insert, 2, path); Bind(insert, 3, bytes);
		Done(insert);
		sqlite3_reset(insert.get());
	}
	Update(db.get(), "UPDATE scan_state SET files=(SELECT count(*) FROM file_entries WHERE project_id=?1) WHERE project_id=?1", {project.id});
	write.Commit();
	return true;
}

std::string Index::QueueRegistration(Manifest const& project, std::vector<Path> const& files, std::stop_token stop) {
	CheckLocation();
	ConfirmLocation(db.get(), project);
	auto registration = RegisteredLocation(project.id).generation;
	if (files.empty()) throw Error("Choose at least one project file");
	auto task = NewId();
	std::vector<RegistrationOutput> outputs;
	std::set<std::string> seen;
	for (auto const& relative : files) {
		if (!seen.insert(relative.generic_string()).second) continue;
		auto fingerprint = HashFile(project, relative, stop);
		outputs.push_back({NewId(), NewId(), relative, fingerprint.stamp.bytes,
		                   fingerprint.sha256, fingerprint.stamp.identity, "none"});
	}
	Transaction write(db.get());
	CheckLocation();
	ConfirmLocation(db.get(), project);
	if (RegisteredLocation(project.id).generation != registration) throw Error("The project registration changed while checking files.");
	auto insert = Prepare(db.get(), "INSERT INTO tasks(task_id,project_id,name,source_kind,auth_mode,state,created_at,updated_at) "
	                      "VALUES(?1,?2,?3,'local_import','none','queued',?4,?4)");
	Bind(insert, 1, task); Bind(insert, 2, project.id); Bind(insert, 3, outputs.front().relative.filename().string()); Bind(insert, 4, Now());
	Done(insert);
	auto add = Prepare(db.get(), "INSERT INTO outputs(output_id,task_id,asset_id,path,size,sha256,file_id,stage)"
	                   " VALUES(?,?,?,?,?,?,?,'none')");
	for (auto const& out : outputs) {
		auto duplicate = Prepare(db.get(), "SELECT 1 FROM outputs o JOIN tasks t ON t.task_id=o.task_id "
		                         "WHERE t.project_id=? AND o.path=? AND (o.stage='registered' OR (o.stage<>'released' AND t.state<>'cancelled')) LIMIT 1");
		Bind(duplicate, 1, project.id); Bind(duplicate, 2, out.relative.generic_string());
		if (Row(duplicate)) throw Error("This file already has a registration task: " + out.relative.string());
		Bind(add, 1, out.id); Bind(add, 2, task); Bind(add, 3, out.asset_id); Bind(add, 4, out.relative.generic_string());
		Bind(add, 5, out.bytes); Bind(add, 6, out.sha256); Bind(add, 7, out.file_id);
		Done(add);
		sqlite3_reset(add.get());
	}
	CheckStop(stop);
	write.Commit();
	return task;
}

std::vector<RegistrationTask> Index::Tasks(TaskView view, int offset, int count, std::string const& project_id) const {
	CheckLocation();
	Page(offset, count);
	auto stmt = Prepare(db.get(), "SELECT t.task_id,coalesce(t.project_id,''),coalesce(l.name,''),t.name,t.state,t.reason,"
	    "(SELECT count(*) FROM outputs WHERE task_id=t.task_id),"
	    "(SELECT count(*) FROM outputs WHERE task_id=t.task_id AND stage='registered') "
	    "FROM tasks t LEFT JOIN locations l ON l.id=t.project_id WHERE (?4='' OR t.project_id=?4) AND "
	    "((?3='' AND state NOT IN ('succeeded','cancelled','failed')) OR source_kind=?3) "
	    "ORDER BY (state IN ('succeeded','cancelled')),created_at DESC,t.rowid DESC LIMIT ?1 OFFSET ?2");
	Bind(stmt, 1, count); Bind(stmt, 2, offset);
	Bind(stmt, 3, view == TaskView::Unfinished ? "" : view == TaskView::Downloads ? "web" : "local_import");
	Bind(stmt, 4, project_id);
	std::vector<RegistrationTask> result;
	while (Row(stmt)) result.push_back({Text(stmt, 0), Text(stmt, 1), Text(stmt, 2), Text(stmt, 3), Text(stmt, 4),
	                                    Text(stmt, 5), Number(stmt, 6), Number(stmt, 7)});
	return result;
}
int64_t Index::UnfinishedRegistrations() const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT count(*) FROM tasks WHERE source_kind='local_import' AND state NOT IN ('succeeded','cancelled')");
	if (!Row(stmt)) throw Error("Cannot read registration task count");
	return Number(stmt, 0);
}

namespace {
RegistrationOutput ReadOutput(Statement const& row) {
	RegistrationOutput out{Text(row, 0), Text(row, 1), Path(Text(row, 2)), Number(row, 3), Text(row, 4), Text(row, 5), Text(row, 6)};
	if (!ValidId(out.id) || !ValidId(out.asset_id) || out.bytes < 0 || out.sha256.size() != 64 ||
	    out.sha256.find_first_not_of("0123456789abcdef") != std::string::npos || out.file_id.empty())
		throw Error("Damaged registration output");
	return out;
}
}
std::vector<RegistrationOutput> Index::Outputs(std::string const& task_id, int offset, int count) const {
	CheckLocation();
	Page(offset, count);
	auto stmt = Prepare(db.get(), "SELECT output_id,asset_id,path,size,sha256,file_id,stage FROM outputs "
	                    "WHERE task_id=? ORDER BY path LIMIT ? OFFSET ?");
	Bind(stmt, 1, task_id); Bind(stmt, 2, count); Bind(stmt, 3, offset);
	std::vector<RegistrationOutput> result;
	while (Row(stmt)) result.push_back(ReadOutput(stmt));
	return result;
}

namespace {
struct TaskState { std::string project, state; bool cancel; };
TaskState State(sqlite3* db, std::string const& task) {
	auto stmt = Prepare(db, "SELECT project_id,state,cancel_requested FROM tasks WHERE task_id=? AND source_kind='local_import'");
	Bind(stmt, 1, task);
	if (!Row(stmt)) throw Error("Local registration task not found");
	TaskState result{Text(stmt, 0), Text(stmt, 1), Number(stmt, 2) != 0};
	if (!ValidId(result.project) || (result.state != "paused_project" && result.state != "queued" && result.state != "registering" &&
	    result.state != "interrupted" && result.state != "needs_attention" && result.state != "cancelled" && result.state != "succeeded"))
		throw Error("Damaged local registration task");
	return result;
}
void RecoverAbandoned(sqlite3* db) {
	Transaction write(db);
	Sql(db, "UPDATE attempts SET state='interrupted',finished_at=CAST(strftime('%s','now') AS INTEGER) "
	        "WHERE state='registering' AND task_id IN (SELECT task_id FROM tasks WHERE source_kind='local_import' AND state='registering');"
	        "UPDATE tasks SET state='interrupted',updated_at=CAST(strftime('%s','now') AS INTEGER) WHERE source_kind='local_import' AND state='registering'");
	write.Commit();
}
std::optional<RegistrationOutput> NextOutput(sqlite3* db, std::string const& task, bool pending_only) {
	auto sql = pending_only ?
		"SELECT o.output_id,asset_id,path,size,sha256,file_id,stage FROM outputs o JOIN pending_steps p ON p.output_id=o.output_id "
		"WHERE task_id=? AND p.operation='register_existing' ORDER BY path LIMIT 1" :
		"SELECT output_id,asset_id,path,size,sha256,file_id,stage FROM outputs WHERE task_id=? AND stage NOT IN ('registered','released') ORDER BY path LIMIT 1";
	auto stmt = Prepare(db, sql);
	Bind(stmt, 1, task);
	if (!Row(stmt)) return {};
	auto out = ReadOutput(stmt);
	if (out.stage != "none" && out.stage != "archived") throw Error("Unexpected local output stage");
	return out;
}
std::string SetState(sqlite3* db, std::string const& task, std::string state, std::string reason = {}) {
	Transaction write(db);
	// A cancellation received while verifying a file can finish as soon as all
	// potentially published manifest changes have been accounted for.
	if ((state == "interrupted" || state == "needs_attention") && State(db, task).cancel && !NextOutput(db, task, true)) {
		state = NextOutput(db, task, false) ? "cancelled" : "succeeded";
		reason.clear();
	}
	auto set = Prepare(db, "UPDATE tasks SET state=?,reason=?,updated_at=? WHERE task_id=?");
	Bind(set, 1, state); Bind(set, 2, reason); Bind(set, 3, Now()); Bind(set, 4, task);
	Done(set);
	auto finish = Prepare(db, "UPDATE attempts SET state=?,finished_at=? WHERE task_id=? AND state='registering'");
	Bind(finish, 1, state); Bind(finish, 2, Now()); Bind(finish, 3, task);
	Done(finish);
	write.Commit();
	return state;
}
}

void Index::RecoverInterrupted() {
	CheckLocation();
	RecoverFolderRemovals();
	if (!Scalar(db.get(), "SELECT EXISTS(SELECT 1 FROM tasks WHERE source_kind='local_import' AND state='registering')")) return;
	WriteLock owner(file.parent_path() / "registrations.lock", true);
	if (owner.Acquired()) RecoverAbandoned(db.get());
}

void Index::RunRegistration(std::string const& task, std::stop_token stop) {
	CheckLocation();
	WriteLock owner(file.parent_path() / "registrations.lock");
	RecoverAbandoned(db.get());
	{
		Transaction begin(db.get());
		auto initial = State(db.get(), task);
		if (initial.state == "succeeded" || initial.state == "cancelled") return;
		CheckReserved(db.get(), initial.project);
		if (initial.state == "paused_project") throw Error("Register the original project before continuing this task.");
		auto attempt = Prepare(db.get(), "INSERT INTO attempts(attempt_id,task_id,state,started_at) VALUES(?,?,'registering',?)");
		Bind(attempt, 1, NewId()); Bind(attempt, 2, task); Bind(attempt, 3, Now()); Done(attempt);
		Update(db.get(), "UPDATE tasks SET state='registering',reason='',updated_at=CAST(strftime('%s','now') AS INTEGER) WHERE task_id=?", {task});
		begin.Commit();
	}
	try {
		for (;;) {
			CheckLocation();
			auto current = State(db.get(), task);
			// A cancelled task only reconciles outputs whose manifest write may already have happened.
			auto out = NextOutput(db.get(), task, current.cancel);
			if (!out) {
				bool remaining = current.cancel && NextOutput(db.get(), task, false).has_value();
				SetState(db.get(), task, remaining ? "cancelled" : "succeeded");
				return;
			}
			CheckStop(stop);
			auto project = CurrentProject(db.get(), current.project);
			if (current.cancel && !ContainsOutput(project, task, *out)) {
				Update(db.get(), "DELETE FROM pending_steps WHERE output_id=?", {out->id});
				continue;
			}
			auto fingerprint = HashFile(project, out->relative, stop);
			if (fingerprint.stamp.bytes != out->bytes || fingerprint.stamp.identity != out->file_id || fingerprint.sha256 != out->sha256)
				throw Error("The selected file changed. Check it before registration: " + out->relative.string());
			CheckLocation();
			if (!current.cancel) {
				Transaction checkpoint(db.get());
				Update(db.get(), "UPDATE outputs SET stage='archived' WHERE output_id=?", {out->id});
				auto mark = Prepare(db.get(), "INSERT INTO pending_steps VALUES(?,'register_existing',?) ON CONFLICT(output_id) DO NOTHING");
				Bind(mark, 1, out->id); Bind(mark, 2, Now()); Done(mark);
				checkpoint.Commit();
			}
			CheckStop(stop);
			CheckLocation();
			auto cancelled = State(db.get(), task).cancel;
			bool published = PublishAsset(project, task, *out, fingerprint.stamp, cancelled);
			Transaction complete(db.get());
			CheckLocation();
			if (published) Update(db.get(), "UPDATE outputs SET stage='registered' WHERE output_id=?", {out->id});
			Update(db.get(), "DELETE FROM pending_steps WHERE output_id=?", {out->id});
			complete.Commit();
		}
	}
	catch (agi::UserCancelException const&) {
		CheckLocation();
		if (SetState(db.get(), task, "interrupted") == "interrupted") throw;
	}
	catch (agi::Exception const& e) {
		CheckLocation();
		if (SetState(db.get(), task, "needs_attention", e.GetMessage()) == "needs_attention") throw;
	}
	catch (std::exception const& e) {
		CheckLocation();
		if (SetState(db.get(), task, "needs_attention", e.what()) == "needs_attention") throw;
	}
}

void Index::CancelRegistration(std::string const& task) {
	CheckLocation();
	{
		Transaction intent(db.get());
		auto current = State(db.get(), task);
		if (current.state == "succeeded" || current.state == "cancelled") return;
		CheckReserved(db.get(), current.project);
		if (current.state == "paused_project") throw Error("Register the original project before changing this task.");
		Update(db.get(), "UPDATE tasks SET cancel_requested=1 WHERE task_id=?", {task});
		if (current.state != "registering" && !NextOutput(db.get(), task, true)) {
			Update(db.get(), "UPDATE tasks SET state=?,reason='',updated_at=CAST(strftime('%s','now') AS INTEGER) WHERE task_id=?",
			       {NextOutput(db.get(), task, false) ? "cancelled" : "succeeded", task});
			intent.Commit();
			return;
		}
		intent.Commit();
	}
	WriteLock owner(file.parent_path() / "registrations.lock", true);
	if (!owner.Acquired()) return;
	if (NextOutput(db.get(), task, true)) {
		SetState(db.get(), task, "interrupted", "Check the pending registration to finish cancellation.");
		return;
	}
	SetState(db.get(), task, NextOutput(db.get(), task, false) ? "cancelled" : "succeeded");
}

namespace {
char const* StateName(AccountState state) {
	switch (state) {
	case AccountState::Unknown: return "unknown";
	case AccountState::Validated: return "validated";
	case AccountState::Expired: return "expired";
	case AccountState::Revoked: return "revoked";
	case AccountState::NeedsReauth: return "needs_reauth";
	}
	return "needs_reauth";
}
AccountState ParseState(std::string const& name) {
	for (auto state : {AccountState::Unknown, AccountState::Validated, AccountState::Expired, AccountState::Revoked})
		if (name == StateName(state)) return state;
	return AccountState::NeedsReauth;
}
constexpr char session_prefix[] = "session:", keychain_prefix[] = "keychain:";
std::string SecretKey(std::string const& account, int64_t revision) {
	return "Aegisub/workbench/account/" + account + "/" + std::to_string(revision);
}
// Takes a credential out of where it is kept; false when it is still there afterwards.
bool ForgetSecret(std::string const& ref, SecretKeeper const& keeper) {
	if (ref.starts_with(session_prefix)) { DropSessionSecret(ref.substr(sizeof session_prefix - 1)); return true; }
	if (!ref.starts_with(keychain_prefix)) return true;
	auto key = ref.substr(sizeof keychain_prefix - 1);
	if (!keeper.forget || !keeper.load) return false;
	try {
		keeper.forget(key);
		return !keeper.load(key);
	}
	catch (...) { return false; }
}
char const* const account_columns =
	"SELECT account_id,site,name,auth_source,persistence,browser,state,checked_at,credential_revision,secret_ref IS NOT NULL,"
	"EXISTS(SELECT 1 FROM credential_cleanup c WHERE c.account_id=a.account_id),scope_domains,cookie_count,login_cookie,login_expires,"
	"coalesce(secret_ref,''),binding "
	"FROM account_profiles a ";
Account ReadAccount(Statement const& rows) {
	Account account;
	account.id = Text(rows, 0);
	account.site = Text(rows, 1);
	account.name = Text(rows, 2);
	account.source = Text(rows, 3) == "browser" ? AuthSource::Browser : AuthSource::File;
	account.persistence = Text(rows, 4) == "remembered" ? Persistence::Remembered : Persistence::Session;
	account.browser = Text(rows, 5);
	account.state = ParseState(Text(rows, 6));
	account.checked_at = Number(rows, 7);
	account.revision = Number(rows, 8);
	account.has_credential = Number(rows, 9) != 0;
	account.cleanup_pending = Number(rows, 10) != 0;
	std::string domains = Text(rows, 11);
	for (size_t from = 0; from < domains.size();) {
		auto space = domains.find(' ', from);
		account.scope.domains.push_back(domains.substr(from, space == domains.npos ? domains.npos : space - from));
		from = space == domains.npos ? domains.size() : space + 1;
	}
	account.scope.kept = static_cast<size_t>(Number(rows, 12));
	account.scope.login_cookie = Number(rows, 13) != 0;
	account.scope.login_expires = Number(rows, 14);
	// A session credential of an earlier run, or one saved on another machine or user account, cannot be used.
	auto ref = Text(rows, 15);
	if (account.has_credential && account.state != AccountState::Revoked &&
	    (Text(rows, 16) != LocalBinding() || (ref.starts_with(session_prefix) && !HeldSessionSecret(ref.substr(sizeof session_prefix - 1)))))
		account.state = AccountState::NeedsReauth;
	return account;
}
// Old credentials still read by an attempt that has not finished are removed once it has.
bool InUse(sqlite3* db, std::string const& account, int64_t revision) {
	auto stmt = Prepare(db, "SELECT 1 FROM attempts WHERE account_id=? AND credential_revision=? AND finished_at IS NULL");
	Bind(stmt, 1, account);
	Bind(stmt, 2, revision);
	return Row(stmt);
}
void Retire(sqlite3* db, std::string const& account, int64_t revision, std::string const& ref) {
	auto stmt = Prepare(db, "INSERT OR IGNORE INTO credential_cleanup(secret_ref,account_id,revision,since) VALUES(?,?,?,?)");
	Bind(stmt, 1, ref);
	Bind(stmt, 2, account);
	Bind(stmt, 3, revision);
	Bind(stmt, 4, Now());
	Done(stmt);
}
}

Account Index::CreateAccount(std::string const& site, std::string const& name) {
	CheckLocation();
	if (!FindSite(site)) throw Error("Accounts can only be made for a supported site");
	if (!ValidDisplayName(name)) throw Error("Invalid account name");
	auto id = NewId();
	auto stmt = Prepare(db.get(), "INSERT INTO account_profiles(account_id,site,name,secret_ref,credential_revision,binding) VALUES(?,?,?,NULL,0,?)");
	Bind(stmt, 1, id);
	Bind(stmt, 2, site);
	Bind(stmt, 3, name);
	Bind(stmt, 4, LocalBinding());
	Done(stmt);
	return GetAccount(id);
}

Account Index::GetAccount(std::string const& id) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), (std::string(account_columns) + "WHERE account_id=?").c_str());
	Bind(stmt, 1, id);
	if (!Row(stmt)) throw Error("The account no longer exists");
	return ReadAccount(stmt);
}

std::vector<Account> Index::Accounts(std::string const& site) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), (std::string(account_columns) + "WHERE ?='' OR site=? ORDER BY site,name COLLATE NOCASE,account_id").c_str());
	Bind(stmt, 1, site);
	Bind(stmt, 2, site);
	std::vector<Account> accounts;
	while (Row(stmt)) accounts.push_back(ReadAccount(stmt));
	return accounts;
}

void Index::RenameAccount(std::string const& id, std::string const& name) {
	CheckLocation();
	if (!ValidDisplayName(name)) throw Error("Invalid account name");
	GetAccount(id);
	Update(db.get(), "UPDATE account_profiles SET name=? WHERE account_id=?", {name, id});
}

Account Index::StoreCredential(std::string const& id, std::vector<Cookie> const& cookies, AuthSource source,
                               Persistence persistence, std::string const& browser, SecretKeeper const& keeper) {
	CheckLocation();
	auto account = GetAccount(id);
	auto const* site = FindSite(account.site);
	if (!site) throw Error("The account's site is not supported");
	CookieScope scope;
	// Whatever came in, only the site's own cookies are kept.
	auto kept = FilterCookies(cookies, *site, Now(), &scope);
	if (kept.empty()) throw Error("There are no cookies of " + site->name + " to keep");
	auto text = WriteCookieFile(kept);
	auto revision = account.revision + 1;
	auto key = SecretKey(id, revision);
	std::string ref;
	if (persistence == Persistence::Session) {
		HoldSessionSecret(key, text);
		ref = session_prefix + key;
	}
	else {
		// Saved and read back intact before anything points at it; there is no plain-text fallback.
		bool saved = false;
		try { saved = keeper.save && keeper.load && keeper.save(key, text) && keeper.load(key) == text; }
		catch (...) {}
		if (!saved) {
			try { if (keeper.forget) keeper.forget(key); } catch (...) {}
			throw Error("The credential could not be kept in the system keychain. Use it for this session only, or try again.");
		}
		ref = keychain_prefix + key;
	}
	std::string old_ref;
	try {
		Transaction transaction(db.get());
		auto current = Prepare(db.get(), "SELECT coalesce(secret_ref,''),credential_revision FROM account_profiles WHERE account_id=?");
		Bind(current, 1, id);
		if (!Row(current) || Number(current, 1) != account.revision) throw Error("The account changed meanwhile; try again");
		old_ref = Text(current, 0);
		std::string domains;
		for (auto const& domain : scope.domains) domains += (domains.empty() ? "" : " ") + domain;
		auto stmt = Prepare(db.get(),
			"UPDATE account_profiles SET secret_ref=?,credential_revision=?,auth_source=?,persistence=?,browser=?,state='unknown',"
			"checked_at=0,binding=?,scope_domains=?,cookie_count=?,login_cookie=?,login_expires=? WHERE account_id=?");
		Bind(stmt, 1, ref);
		Bind(stmt, 2, revision);
		Bind(stmt, 3, source == AuthSource::Browser ? "browser" : "file");
		Bind(stmt, 4, persistence == Persistence::Remembered ? "remembered" : "session");
		Bind(stmt, 5, browser);
		Bind(stmt, 6, LocalBinding());
		Bind(stmt, 7, domains);
		Bind(stmt, 8, static_cast<int64_t>(scope.kept));
		Bind(stmt, 9, static_cast<int64_t>(scope.login_cookie));
		Bind(stmt, 10, scope.login_expires);
		Bind(stmt, 11, id);
		Done(stmt);
		if (!old_ref.empty()) Retire(db.get(), id, account.revision, old_ref);
		transaction.Commit();
	}
	catch (...) {
		ForgetSecret(ref, keeper);
		throw;
	}
	RetryCredentialCleanup(keeper);
	return GetAccount(id);
}

std::optional<std::string> Index::LoadCredential(std::string const& id, SecretKeeper const& keeper) {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT coalesce(secret_ref,''),binding,state FROM account_profiles WHERE account_id=?");
	Bind(stmt, 1, id);
	if (!Row(stmt)) throw Error("The account no longer exists");
	auto ref = Text(stmt, 0), binding = Text(stmt, 1);
	auto state = ParseState(Text(stmt, 2));
	std::optional<std::string> found;
	// A credential saved on another machine or user account is not used, even if it could be read here.
	if (!ref.empty() && binding == LocalBinding() && state != AccountState::NeedsReauth && state != AccountState::Revoked) {
		if (ref.starts_with(session_prefix)) found = HeldSessionSecret(ref.substr(sizeof session_prefix - 1));
		else if (ref.starts_with(keychain_prefix) && keeper.load) {
			try { found = keeper.load(ref.substr(sizeof keychain_prefix - 1)); } catch (...) {}
		}
	}
	if (!found && !ref.empty() && state != AccountState::Revoked)
		Update(db.get(), "UPDATE account_profiles SET state='needs_reauth' WHERE account_id=?", {id});
	return found;
}

void Index::SetAccountState(std::string const& id, int64_t revision, AccountState state) {
	CheckLocation();
	auto stmt = Prepare(db.get(), "UPDATE account_profiles SET state=?,checked_at=? WHERE account_id=? AND credential_revision=? AND secret_ref IS NOT NULL");
	Bind(stmt, 1, StateName(state));
	Bind(stmt, 2, Now());
	Bind(stmt, 3, id);
	Bind(stmt, 4, revision);
	Done(stmt);
}

std::vector<std::pair<std::string, std::string>> Index::AccountTasks(std::string const& id) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT task_id,name FROM tasks WHERE account_id=? AND state NOT IN ('succeeded','cancelled') ORDER BY created_at,task_id");
	Bind(stmt, 1, id);
	std::vector<std::pair<std::string, std::string>> tasks;
	while (Row(stmt)) tasks.emplace_back(Text(stmt, 0), Text(stmt, 1));
	return tasks;
}

bool Index::ClearCredential(std::string const& id, SecretKeeper const& keeper) {
	CheckLocation();
	{
		Transaction transaction(db.get());
		auto stmt = Prepare(db.get(), "SELECT coalesce(secret_ref,''),credential_revision FROM account_profiles WHERE account_id=?");
		Bind(stmt, 1, id);
		if (!Row(stmt)) throw Error("The account no longer exists");
		auto ref = Text(stmt, 0);
		if (!ref.empty()) Retire(db.get(), id, Number(stmt, 1), ref);
		// No new attempt can read it from here on, whether or not taking it out of the keychain works.
		Update(db.get(), "UPDATE account_profiles SET secret_ref=NULL,state='needs_reauth',checked_at=0,scope_domains='',"
		                 "cookie_count=0,login_cookie=0,login_expires=0 WHERE account_id=?", {id});
		transaction.Commit();
	}
	RetryCredentialCleanup(keeper);
	return !GetAccount(id).cleanup_pending;
}

void Index::RemoveAccount(std::string const& id, SecretKeeper const& keeper) {
	CheckLocation();
	auto used = Prepare(db.get(), "SELECT EXISTS(SELECT 1 FROM tasks WHERE account_id=?) OR EXISTS(SELECT 1 FROM attempts WHERE account_id=?)");
	Bind(used, 1, id);
	Bind(used, 2, id);
	if (Row(used) && Number(used, 0)) throw Error("Tasks name this account, so it can be cleared but not removed");
	if (!ClearCredential(id, keeper)) throw Error("The account's credential could not be removed from the system keychain; try again");
	Transaction transaction(db.get());
	Update(db.get(), "DELETE FROM credential_cleanup WHERE account_id=?", {id});
	Update(db.get(), "DELETE FROM account_profiles WHERE account_id=?", {id});
	transaction.Commit();
}

int64_t Index::RetryCredentialCleanup(SecretKeeper const& keeper) {
	CheckLocation();
	std::vector<std::tuple<std::string, std::string, int64_t>> waiting;
	{
		auto stmt = Prepare(db.get(), "SELECT secret_ref,account_id,revision FROM credential_cleanup ORDER BY since,secret_ref");
		while (Row(stmt)) waiting.emplace_back(Text(stmt, 0), Text(stmt, 1), Number(stmt, 2));
	}
	int64_t left = 0;
	for (auto const& [ref, account, revision] : waiting) {
		if (InUse(db.get(), account, revision) || !ForgetSecret(ref, keeper)) { ++left; continue; }
		Update(db.get(), "DELETE FROM credential_cleanup WHERE secret_ref=?", {ref});
	}
	return left;
}

void Index::MarkSensitiveFile(Path const& path) {
	CheckLocation();
	auto stmt = Prepare(db.get(), "INSERT OR IGNORE INTO sensitive_files(path,added_at) VALUES(?,?)");
	Bind(stmt, 1, Path(path.lexically_normal()).string());
	Bind(stmt, 2, Now());
	Done(stmt);
}

bool Index::SensitiveFile(Path const& path) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT 1 FROM sensitive_files WHERE path=?");
	Bind(stmt, 1, Path(path.lexically_normal()).string());
	return Row(stmt);
}

bool Index::BrowserConsent(std::string const& browser, Path const& profile, std::string const& container) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT 1 FROM browser_consents WHERE browser=? AND profile=? AND container=?");
	Bind(stmt, 1, browser); Bind(stmt, 2, profile.string()); Bind(stmt, 3, container);
	return Row(stmt);
}

void Index::RememberBrowserConsent(std::string const& browser, Path const& profile, std::string const& container) {
	CheckLocation();
	auto stmt = Prepare(db.get(), "INSERT INTO browser_consents(browser,profile,container,granted_at) VALUES(?,?,?,?) "
	                    "ON CONFLICT DO UPDATE SET granted_at=excluded.granted_at");
	Bind(stmt, 1, browser); Bind(stmt, 2, profile.string()); Bind(stmt, 3, container); Bind(stmt, 4, Now());
	Done(stmt);
}

std::vector<BrowserConsentEntry> Index::BrowserConsents() const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT browser,profile,container,granted_at FROM browser_consents ORDER BY browser,profile,container");
	std::vector<BrowserConsentEntry> result;
	while (Row(stmt)) result.push_back({Text(stmt, 0), Path(Text(stmt, 1)), Text(stmt, 2), Number(stmt, 3)});
	return result;
}

void Index::RevokeBrowserConsent(std::string const& browser, Path const& profile, std::string const& container) {
	CheckLocation();
	Update(db.get(), "DELETE FROM browser_consents WHERE browser=? AND profile=? AND container=?", {browser, profile.string(), container});
}

// ---- Downloads --------------------------------------------------------------------------------------------------------

bool DownloadTask::Active() const {
	return state == "resolving" || state == "running" || state == "postprocessing" || state == "verifying" ||
	       state == "archiving" || state == "registering";
}

namespace {
constexpr char download_columns[] =
	"SELECT t.task_id,coalesce(t.project_id,''),coalesce(l.name,''),t.name,coalesce(t.account_id,''),d.url,d.site,d.rule,"
	"d.name_template,t.state,t.reason,d.problem,d.extractor,d.source_id,d.title,d.ext,d.stage,d.staged,d.archived,"
	"d.attempts,d.retries,d.retry_at,d.downloaded,d.total,t.created_at,t.updated_at,t.cancel_requested "
	"FROM tasks t JOIN downloads d ON d.task_id=t.task_id LEFT JOIN locations l ON l.id=t.project_id ";
DownloadTask ReadDownload(Statement const& row) {
	DownloadTask t;
	t.id = Text(row, 0); t.project_id = Text(row, 1); t.project_name = Text(row, 2); t.name = Text(row, 3);
	t.account_id = Text(row, 4); t.url = Text(row, 5); t.site = Text(row, 6); t.rule = Text(row, 7);
	t.name_template = Text(row, 8); t.state = Text(row, 9); t.reason = Text(row, 10); t.problem = Text(row, 11);
	t.extractor = Text(row, 12); t.source_id = Text(row, 13); t.title = Text(row, 14); t.ext = Text(row, 15);
	t.stage = Text(row, 16); t.staged = Path(Text(row, 17)); t.archived = Path(Text(row, 18));
	t.attempts = Number(row, 19); t.retries = Number(row, 20); t.retry_at = Number(row, 21);
	t.downloaded = Number(row, 22); t.total = Number(row, 23); t.created_at = Number(row, 24); t.updated_at = Number(row, 25);
	t.cancel_requested = Number(row, 26) != 0;
	return t;
}
DownloadTask LoadDownload(sqlite3* db, std::string const& id) {
	auto stmt = Prepare(db, (std::string(download_columns) + "WHERE t.task_id=?").c_str());
	Bind(stmt, 1, id);
	if (!Row(stmt)) throw Error("The download no longer exists");
	return ReadDownload(stmt);
}
void SetTask(sqlite3* db, std::string const& id, std::string const& state, std::string const& reason) {
	auto set = Prepare(db, "UPDATE tasks SET state=?,reason=?,updated_at=? WHERE task_id=?");
	Bind(set, 1, state); Bind(set, 2, reason); Bind(set, 3, Now()); Bind(set, 4, id);
	Done(set);
}
void EndAttempt(sqlite3* db, std::string const& attempt, std::string const& state) {
	auto end = Prepare(db, "UPDATE attempts SET state=?,finished_at=? WHERE attempt_id=? AND finished_at IS NULL");
	Bind(end, 1, state); Bind(end, 2, Now()); Bind(end, 3, attempt);
	Done(end);
}
// The waits before automatic retries of a network failure: one, five, then fifteen minutes.
int64_t RetryWait(int64_t retry) { return retry <= 1 ? 60 : retry == 2 ? 300 : 900; }

void ResetCancelledDownload(sqlite3* db, std::string const& id) {
	// Keep the archive checkpoint if registration failed after the file reached the project.
	Update(db, "UPDATE downloads SET stage='none',staged='',downloaded=-1,total=-1 "
	           "WHERE task_id=? AND stage IN ('none','partial','downloaded')", {id});
}

void CleanDownloadArtifacts(Index const& index, DownloadTask const& task) {
	std::error_code ec;
	if (task.state == "cancelled" || task.state == "awaiting_assignment")
		fs::remove_all(index.DownloadFolder(task.id), ec);
	if ((task.state == "cancelled" || task.state == "interrupted") &&
	    task.stage != "downloaded" && task.stage != "archived")
		fs::remove_all(index.InboxFolder(task.id), ec);
}
}

Path Index::DownloadFolder(std::string const& id) const {
	if (!ValidId(id)) throw Error("Invalid download");
	return file.parent_path() / "downloads" / id;
}
Path Index::InboxFolder(std::string const& id) const {
	if (!ValidId(id)) throw Error("Invalid download");
	return file.parent_path() / "inbox" / id;
}

std::string Index::QueueDownload(DownloadRequest const& request) {
	CheckLocation();
	auto address = CheckAddress(request.url);
	if (!ParseArchiveRule(request.rule)) throw Error("Unknown archive rule");
	if (request.name_template.empty() || request.name_template.find_first_of("/\\") != std::string::npos)
		throw Error("The file name pattern cannot be empty or contain folders.");
	Transaction write(db.get());
	if (!request.project_id.empty()) {
		auto project = CurrentProject(db.get(), request.project_id);
		CheckReserved(db.get(), project.id);
	}
	std::string auth = "anonymous";
	if (!request.account_id.empty()) {
		auto account = GetAccount(request.account_id);
		auto site = FindSite(account.site);
		// An account's cookies only ever go to its own site.
		if (!site || address.site != account.site)
			throw Error("This address is not on " + (site ? site->name : account.site) + ", the account's site. Choose another account or download without one.");
		auth = "account";
	}
	auto id = NewId();
	auto name = address.url.size() > 120 ? address.url.substr(0, 120) + "…" : address.url;
	auto task = Prepare(db.get(), "INSERT INTO tasks(task_id,project_id,name,source_kind,auth_mode,account_id,state,created_at,updated_at) "
	                    "VALUES(?1,nullif(?2,''),?3,'web',?4,nullif(?5,''),'queued',?6,?6)");
	Bind(task, 1, id); Bind(task, 2, request.project_id); Bind(task, 3, name); Bind(task, 4, auth);
	Bind(task, 5, request.account_id); Bind(task, 6, Now());
	Done(task);
	auto details = Prepare(db.get(), "INSERT INTO downloads(task_id,url,site,rule,name_template) VALUES(?,?,?,?,?)");
	Bind(details, 1, id); Bind(details, 2, address.url); Bind(details, 3, address.site); Bind(details, 4, request.rule);
	Bind(details, 5, request.name_template);
	Done(details);
	write.Commit();
	return id;
}

std::vector<DownloadTask> Index::Downloads(int offset, int count, std::string const& project_id) const {
	CheckLocation();
	Page(offset, count);
	auto stmt = Prepare(db.get(), (std::string(download_columns) +
		"WHERE (?3='' OR t.project_id=?3) ORDER BY (t.state IN ('succeeded','cancelled')),t.created_at DESC,t.rowid DESC LIMIT ?1 OFFSET ?2").c_str());
	Bind(stmt, 1, count); Bind(stmt, 2, offset); Bind(stmt, 3, project_id);
	std::vector<DownloadTask> result;
	while (Row(stmt)) result.push_back(ReadDownload(stmt));
	return result;
}

DownloadTask Index::GetDownload(std::string const& id) const {
	CheckLocation();
	return LoadDownload(db.get(), id);
}

std::vector<std::string> Index::ReadyDownloads(int64_t now) const {
	CheckLocation();
	auto stmt = Prepare(db.get(), "SELECT t.task_id FROM tasks t JOIN downloads d ON d.task_id=t.task_id "
	                    "WHERE t.cancel_requested=0 AND ((t.state='queued' AND d.retry_at<=?) OR t.state IN ('archiving','registering')) "
	                    "ORDER BY t.state='queued',t.created_at,t.rowid");
	Bind(stmt, 1, now);
	std::vector<std::string> ids;
	while (Row(stmt)) ids.push_back(Text(stmt, 0));
	return ids;
}

std::optional<DownloadClaim> Index::ClaimDownload(std::string const& id, int64_t now) {
	CheckLocation();
	Transaction write(db.get());
	auto task = LoadDownload(db.get(), id);
	if (task.state != "queued" || task.cancel_requested || task.retry_at > now) return std::nullopt;
	if (!task.project_id.empty()) CheckReserved(db.get(), task.project_id);
	DownloadClaim claim{task, NewId(), -1};
	if (!task.account_id.empty()) claim.revision = GetAccount(task.account_id).revision;
	auto attempt = Prepare(db.get(), "INSERT INTO attempts(attempt_id,task_id,account_id,credential_revision,state,started_at) "
	                       "VALUES(?,?,nullif(?,''),?,'resolving',?)");
	Bind(attempt, 1, claim.attempt); Bind(attempt, 2, id); Bind(attempt, 3, task.account_id);
	if (claim.revision >= 0) Bind(attempt, 4, claim.revision);
	else sqlite3_bind_null(attempt.get(), 4);
	Bind(attempt, 5, Now());
	Done(attempt);
	SetTask(db.get(), id, "resolving", "");
	Update(db.get(), "UPDATE downloads SET attempts=attempts+1,problem='',downloaded=-1,total=-1 WHERE task_id=?", {id});
	write.Commit();
	claim.task.state = "resolving";
	++claim.task.attempts;
	return claim;
}

void Index::SetDownloadPhase(DownloadClaim const& claim, std::string const& state) {
	CheckLocation();
	if (state != "running" && state != "postprocessing" && state != "verifying") throw Error("Unknown download phase");
	Transaction write(db.get());
	Update(db.get(), "UPDATE tasks SET state=?,updated_at=CAST(strftime('%s','now') AS INTEGER) "
	                 "WHERE task_id=? AND state IN ('resolving','running','postprocessing','verifying')", {state, claim.task.id});
	Update(db.get(), "UPDATE attempts SET state=? WHERE attempt_id=? AND finished_at IS NULL", {state, claim.attempt});
	write.Commit();
}

void Index::RecordDownloadInfo(std::string const& id, std::string const& extractor, std::string const& source_id,
                               std::string const& title, std::string const& ext) {
	CheckLocation();
	auto clip = [](std::string const& text, size_t limit) {
		if (text.size() <= limit) return text;
		size_t cut = limit;
		while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
		return text.substr(0, cut);
	};
	Transaction write(db.get());
	Update(db.get(), "UPDATE downloads SET extractor=?,source_id=?,title=?,ext=? WHERE task_id=?",
	       {clip(extractor, 100), clip(source_id, 200), clip(title, 500), clip(ext, 16), id});
	if (!title.empty()) Update(db.get(), "UPDATE tasks SET name=? WHERE task_id=?", {clip(title, 200), id});
	write.Commit();
}

void Index::RecordDownloadProgress(std::string const& id, int64_t downloaded, int64_t total) {
	CheckLocation();
	auto stmt = Prepare(db.get(), "UPDATE downloads SET downloaded=?,total=?,stage=CASE WHEN stage='none' AND ?>0 THEN 'partial' ELSE stage END WHERE task_id=?");
	Bind(stmt, 1, downloaded); Bind(stmt, 2, total); Bind(stmt, 3, downloaded); Bind(stmt, 4, id);
	Done(stmt);
}

DownloadTask Index::FinishDownload(DownloadClaim const& claim, DownloadEnd const& end) {
	CheckLocation();
	Transaction write(db.get());
	auto task = LoadDownload(db.get(), claim.task.id);
	auto const& id = task.id;
	{
		auto active = Prepare(db.get(), "SELECT 1 FROM attempts WHERE attempt_id=? AND task_id=? AND finished_at IS NULL");
		Bind(active, 1, claim.attempt);
		Bind(active, 2, id);
		if (!Row(active)) return task;
	}
	Path inbox_file;
	if (end.cancelled || task.cancel_requested) {
		EndAttempt(db.get(), claim.attempt, "cancelled");
		SetTask(db.get(), id, "cancelled", "");
		ResetCancelledDownload(db.get(), id);
	}
	else if (end.problem.empty() && !end.file.empty()) {
		// Hold the same write transaction used by CancelDownload while publishing the Inbox file.
		if (task.project_id.empty())
			inbox_file = InboxFolder(id) / end.file.filename();
		EndAttempt(db.get(), claim.attempt, "succeeded");
		Update(db.get(), "UPDATE downloads SET stage='downloaded',staged=?,problem='',retries=0 WHERE task_id=?",
		       {(inbox_file.empty() ? end.file : inbox_file).string(), id});
		SetTask(db.get(), id, task.project_id.empty() ? "awaiting_assignment" : "archiving", "");
	}
	else {
		auto problem = end.problem.empty() ? std::string("failed") : end.problem;
		EndAttempt(db.get(), claim.attempt, "failed");
		Update(db.get(), "UPDATE downloads SET problem=? WHERE task_id=?", {problem, id});
		if (problem == "network" && task.retries < end.max_retries) {
			auto retry = task.retries + 1;
			auto stmt = Prepare(db.get(), "UPDATE downloads SET retries=?,retry_at=? WHERE task_id=?");
			Bind(stmt, 1, retry); Bind(stmt, 2, Now() + RetryWait(retry)); Bind(stmt, 3, id);
			Done(stmt);
			SetTask(db.get(), id, "queued", end.reason);
		}
		else {
			// Problems the user can act on wait for them; the rest have failed.
			bool attention = problem == "sign_in" || problem == "space" || problem == "tool";
			SetTask(db.get(), id, attention ? "needs_attention" : "failed", end.reason);
		}
	}
	if (!inbox_file.empty()) {
		fs::create_directories(inbox_file.parent_path());
		fs::rename(end.file, inbox_file);
	}
	try { write.Commit(); }
	catch (...) {
		if (!inbox_file.empty()) {
			std::error_code ec;
			fs::rename(inbox_file, end.file, ec);
		}
		throw;
	}
	// Recheck the committed state under the write lock before deleting files a retry might need.
	Transaction cleanup(db.get());
	auto finished = LoadDownload(db.get(), id);
	CleanDownloadArtifacts(*this, finished);
	return finished;
}

namespace {
// Whether two files hold the same bytes, read a piece at a time.
bool SameContents(Path const& a, Path const& b) {
	std::ifstream first(a.c_str(), std::ios::binary), second(b.c_str(), std::ios::binary);
	if (!first || !second) return false;
	std::vector<char> x(1 << 20), y(1 << 20);
	for (;;) {
		first.read(x.data(), x.size());
		second.read(y.data(), y.size());
		if (first.gcount() != second.gcount() || !std::equal(x.begin(), x.begin() + first.gcount(), y.begin())) return false;
		if (!first || !second) return !first && !second;
	}
}
// The episode label and series name of a project that is an episode, for archive rules and names.
ArchiveFields Fields(Manifest const& project, DownloadTask const& task) {
	ArchiveFields fields;
	fields.title = task.title.empty() ? task.source_id : task.title;
	fields.id = task.source_id;
	auto site = FindSite(task.site);
	fields.site = site ? site->name : task.extractor;
	if (auto series = ParentSeries(project)) {
		fields.series = series->name;
		for (auto const& e : series->episodes)
			if (e.project_id == project.id) fields.episode = e.label;
	}
	return fields;
}
}

DownloadTask Index::ArchiveDownload(std::string const& id, std::stop_token stop) {
	CheckLocation();
	auto task = GetDownload(id);
	if (task.state != "archiving" && task.state != "registering") throw Error("This download is not ready to be archived.");
	if (task.project_id.empty()) throw Error("Choose the project for this download first.");
	try {
		auto project = CurrentProject(db.get(), task.project_id);
		CheckReserved(db.get(), project.id);
		Path relative = task.archived;
		if (task.stage == "downloaded") {
			// Put the file in the project under a name no other file has, then record where it went.
			std::error_code ec;
			if (!fs::is_regular_file(task.staged, ec) || Linked(task.staged))
				throw Error("The downloaded file is missing. Download it again: " + task.staged.string());
			auto fields = Fields(project, task);
			auto video = project.folders.contains("video") ? project.folders.at("video") : std::string("video");
			auto rule = *ParseArchiveRule(task.rule);
			auto folder = ArchiveFolder(Path(video), rule, fields);
			auto name = ArchiveName(task.name_template, fields, task.ext.empty() ? task.staged.extension().string().substr(1) : task.ext);
			auto directory = ProjectFile(project, folder);
			fs::create_directories(directory);
			if (Linked(directory)) throw Error("The archive folder is a link: " + directory.string());
			// The copy has a name of its own task, so one an interruption left is found and replaced.
			auto temporary = directory / (".aegisub-" + id + ".tmp");
			fs::remove(temporary, ec);
			auto staged_size = fs::file_size(task.staged);
			Path target;
			// A target recorded by an earlier run that got as far as moving the file is taken as it is.
			if (!task.archived.empty()) {
				auto earlier = ProjectFile(project, task.archived);
				if (fs::is_regular_file(earlier, ec) && !Linked(earlier) && fs::file_size(earlier, ec) == staged_size &&
				    !RegisteredPath(project, task.archived) && SameContents(earlier, task.staged))
					target = earlier;
			}
			if (target.empty()) {
				for (int n = 1; target.empty(); ++n) {
					auto candidate = Path(directory / Numbered(name, false, n));
					if (!PathOccupied(candidate)) target = candidate;
					if (n > 999) throw Error("Too many files with this name in " + directory.string());
				}
				// Where the file is going is recorded before it goes there.
				Update(db.get(), "UPDATE downloads SET archived=? WHERE task_id=?",
				       {Path(target.lexically_relative(project.root)).generic_string(), id});
				CopyContents(task.staged, temporary, stop);
				if (fs::file_size(temporary) != staged_size) {
					fs::remove(temporary, ec);
					throw Error("The copy in the project does not match the download.");
				}
				if (!MoveNoReplace(temporary, target)) {
					fs::remove(temporary, ec);
					throw Error("Another file took the name meant for the download. Retry to choose another: " + target.string());
				}
				if (file_operation_hooks.step) file_operation_hooks.step("download_moved");
			}
			relative = Path(target.lexically_relative(project.root));
			auto fingerprint = HashFile(project, relative, stop);
			Transaction write(db.get());
			auto output = Prepare(db.get(), "INSERT INTO outputs(output_id,task_id,asset_id,path,size,sha256,file_id,stage) VALUES(?,?,?,?,?,?,?,'archived')");
			Bind(output, 1, NewId()); Bind(output, 2, id); Bind(output, 3, NewId()); Bind(output, 4, relative.generic_string());
			Bind(output, 5, fingerprint.stamp.bytes); Bind(output, 6, fingerprint.sha256); Bind(output, 7, fingerprint.stamp.identity);
			Done(output);
			Update(db.get(), "UPDATE downloads SET stage='archived',archived=? WHERE task_id=?", {relative.generic_string(), id});
			SetTask(db.get(), id, "registering", "");
			write.Commit();
			RecordImported(project, {{relative, fingerprint.stamp.bytes}});
		}
		if (task.stage != "registered") {
			// Registers each archived output as an asset of the project, as a local registration does.
			auto outputs = Outputs(id, 0, 100);
			for (auto const& out : outputs) {
				if (out.stage == "registered") continue;
				auto fingerprint = HashFile(project, out.relative, stop);
				if (fingerprint.sha256 != out.sha256 || fingerprint.stamp.bytes != out.bytes)
					throw Error("The archived file changed before it was registered: " + out.relative.string());
				{
					Transaction mark(db.get());
					auto pending = Prepare(db.get(), "INSERT INTO pending_steps VALUES(?,'register_existing',?) ON CONFLICT(output_id) DO NOTHING");
					Bind(pending, 1, out.id); Bind(pending, 2, Now()); Done(pending);
					mark.Commit();
				}
				bool published = PublishAsset(project, id, out, fingerprint.stamp, false);
				Transaction complete(db.get());
				if (published) Update(db.get(), "UPDATE outputs SET stage='registered' WHERE output_id=?", {out.id});
				Update(db.get(), "DELETE FROM pending_steps WHERE output_id=?", {out.id});
				complete.Commit();
			}
			Transaction done(db.get());
			Update(db.get(), "UPDATE downloads SET stage='registered',staged='' WHERE task_id=?", {id});
			SetTask(db.get(), id, "succeeded", "");
			done.Commit();
		}
		std::error_code ec;
		if (!task.staged.empty()) fs::remove_all(task.staged.parent_path(), ec);
	}
	catch (agi::UserCancelException const&) {
		throw;
	}
	catch (std::exception const& e) {
		Transaction failed(db.get());
		Update(db.get(), "UPDATE downloads SET problem='archive' WHERE task_id=?", {id});
		SetTask(db.get(), id, "needs_attention", e.what());
		failed.Commit();
		throw;
	}
	return GetDownload(id);
}

void Index::AssignDownload(std::string const& id, std::string const& project_id, std::string const& rule) {
	CheckLocation();
	if (!ParseArchiveRule(rule)) throw Error("Unknown archive rule");
	Transaction write(db.get());
	auto task = LoadDownload(db.get(), id);
	if (task.state != "awaiting_assignment" && !(task.state == "needs_attention" && task.stage == "downloaded"))
		throw Error("Only a downloaded file waiting in the Inbox can be given a project.");
	auto project = CurrentProject(db.get(), project_id);
	CheckReserved(db.get(), project.id);
	if (!task.account_id.empty()) {
		// The account's tasks stay with it; nothing changes there.
	}
	Update(db.get(), "UPDATE tasks SET project_id=? WHERE task_id=?", {project_id, id});
	Update(db.get(), "UPDATE downloads SET rule=? WHERE task_id=?", {rule, id});
	SetTask(db.get(), id, "archiving", "");
	write.Commit();
}

DownloadTask Index::CancelDownload(std::string const& id) {
	CheckLocation();
	Transaction write(db.get());
	auto task = LoadDownload(db.get(), id);
	if (task.Finished()) {
		CleanDownloadArtifacts(*this, task);
		return task;
	}
	if (task.state == "paused_project") throw Error("Register the original project before changing this task.");
	if (task.state == "archiving" || task.state == "registering") {
		// A file on its way into the project finishes first; cancelling it now could leave it half recorded.
		throw Error("The file is being put into the project. Wait for it to finish, then remove it from the project if it is not wanted.");
	}
	Update(db.get(), "UPDATE tasks SET cancel_requested=1 WHERE task_id=?", {id});
	bool running = task.state == "resolving" || task.state == "running" || task.state == "postprocessing" || task.state == "verifying";
	if (!running) {
		SetTask(db.get(), id, "cancelled", "");
		ResetCancelledDownload(db.get(), id);
	}
	write.Commit();
	Transaction cleanup(db.get());
	auto cancelled = LoadDownload(db.get(), id);
	CleanDownloadArtifacts(*this, cancelled);
	return cancelled;
}

void Index::RetryDownload(std::string const& id) {
	CheckLocation();
	Transaction write(db.get());
	auto task = LoadDownload(db.get(), id);
	if (task.state != "failed" && task.state != "needs_attention" && task.state != "cancelled" && task.state != "interrupted")
		throw Error("Only a stopped download can be started again.");
	std::error_code ec;
	bool have_file = (task.stage == "downloaded" && fs::is_regular_file(task.staged, ec)) || task.stage == "archived";
	if (!have_file) {
		// A crash during publication can leave a file with no committed Inbox record.
		fs::remove_all(InboxFolder(id));
		if (task.state == "cancelled") fs::remove_all(DownloadFolder(id));
	}
	Update(db.get(), "UPDATE tasks SET cancel_requested=0 WHERE task_id=?", {id});
	Update(db.get(), "UPDATE downloads SET retries=0,retry_at=0,problem='' WHERE task_id=?", {id});
	if (have_file) SetTask(db.get(), id, task.project_id.empty() ? "awaiting_assignment" : "archiving", "");
	else {
		Update(db.get(), "UPDATE downloads SET stage='none',staged='' WHERE task_id=? AND stage IN ('none','partial','downloaded')", {id});
		SetTask(db.get(), id, "queued", "");
	}
	write.Commit();
}

int64_t Index::CleanDownloadFolders() {
	CheckLocation();
	Transaction write(db.get());
	std::error_code ec;
	auto root = file.parent_path() / "downloads";
	if (!fs::is_directory(root, ec)) return 0;
	std::vector<Path> folders;
	for (auto const& entry : fs::directory_iterator(root, ec))
		if (entry.is_directory(ec) && !entry.is_symlink(ec)) folders.push_back(Path(entry.path()));
	int64_t removed = 0;
	for (auto const& folder : folders) {
		auto id = folder.filename().string();
		auto stmt = Prepare(db.get(), "SELECT t.state FROM tasks t JOIN downloads d ON d.task_id=t.task_id WHERE t.task_id=?");
		Bind(stmt, 1, id);
		// Partial files of a download that can still go on are kept; those of a finished or unknown one go.
		if (Row(stmt)) {
			auto state = Text(stmt, 0);
			if (state != "succeeded" && state != "cancelled") continue;
		}
		else if (!ValidId(id)) continue;
		fs::remove_all(folder, ec);
		if (!fs::exists(folder, ec)) ++removed;
	}
	return removed;
}

void Index::RecoverDownloads() {
	CheckLocation();
	WriteLock owner(file.parent_path() / "downloads.lock", true);
	if (!owner.Acquired()) return; // another instance runs them
	Transaction write(db.get());
	auto cancelled = Prepare(db.get(), "SELECT task_id FROM tasks WHERE source_kind='web' AND cancel_requested "
	                                  "AND state IN ('resolving','running','postprocessing','verifying')");
	while (Row(cancelled)) ResetCancelledDownload(db.get(), Text(cancelled, 0));
	Sql(db.get(), "UPDATE attempts SET state='interrupted',finished_at=CAST(strftime('%s','now') AS INTEGER) "
	              "WHERE finished_at IS NULL AND task_id IN (SELECT task_id FROM tasks WHERE source_kind='web' "
	              "AND state IN ('resolving','running','postprocessing','verifying'));"
	              "UPDATE tasks SET state=CASE WHEN cancel_requested THEN 'cancelled' ELSE 'interrupted' END,"
	              "updated_at=CAST(strftime('%s','now') AS INTEGER) "
	              "WHERE source_kind='web' AND state IN ('resolving','running','postprocessing','verifying')");
	write.Commit();
	Transaction cleanup(db.get());
	auto pending = Prepare(db.get(), "SELECT task_id FROM tasks WHERE source_kind='web' "
	                                "AND state IN ('cancelled','interrupted','awaiting_assignment')");
	while (Row(pending)) CleanDownloadArtifacts(*this, LoadDownload(db.get(), Text(pending, 0)));
}
}

// ---- Library backups ---------------------------------------------------------------------------------------------
namespace workbench {
namespace {
Path LibraryBackupFolder(Path const& database) {
	auto backups = database.parent_path() / "backups";
	if (Linked(backups)) throw Error("Linked database backup directory");
	fs::create_directories(backups);
	return backups;
}
std::string LibraryBackupKind(std::string const& folder) {
	for (char const* kind : {"daily", "manual", "before-restore"})
		if (folder.starts_with(std::string(kind) + "-")) return kind;
	if (folder.starts_with("before-v")) return "migration";
	return {};
}
// A workbench library that SQLite reads as whole, of this or an older version.
int CheckLibraryFile(sqlite3* db) {
	auto check = Prepare(db, "PRAGMA quick_check");
	if (!Row(check) || Text(check, 0) != "ok") throw Error("The library backup is damaged.");
	if (Scalar(db, "PRAGMA application_id") != app_id) throw Error("This is not a workbench library.");
	auto version = Scalar(db, "PRAGMA user_version");
	if (version < 1) throw Error("This is not a workbench library.");
	if (version > schema_version) throw Error("This library backup was made by a newer version. Update Aegisub to restore it.");
	return version;
}
void CopyDatabase(sqlite3* from, sqlite3* to) {
	auto backup = sqlite3_backup_init(to, "main", from, "main");
	if (!backup) throw Error(sqlite3_errmsg(to));
	int copied = sqlite3_backup_step(backup, -1);
	int finished = sqlite3_backup_finish(backup);
	if (copied != SQLITE_DONE || finished != SQLITE_OK) throw Error(std::string("Could not copy the library: ") + sqlite3_errmsg(to));
}
}

LibraryBackup Index::BackupLibrary(std::string const& kind) {
	CheckLocation();
	if (kind != "daily" && kind != "manual" && kind != "before-restore") throw Error("Unknown library backup kind");
	auto now = Now();
	auto directory = LibraryBackupFolder(file) / (kind + "-" + LocalStamp(now) + "-" + NewId().substr(0, 8));
	if (!fs::create_directory(directory)) throw Error("Cannot reserve the library backup directory");
	auto copy = directory / "workbench.sqlite3";
	try {
		auto target = Connect(copy, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
		CopyDatabase(db.get(), target.get());
		// Pages the change frees are overwritten and the file rebuilt, so the old text is not left in it.
		Sql(target.get(), "PRAGMA secure_delete=ON");
		// Addresses can carry a token of the site in their query; the copy keeps the address without it.
		// A web task is named after its address too.
		for (auto [select, update] : {std::pair{"SELECT task_id,url FROM downloads", "UPDATE downloads SET url=? WHERE task_id=?"},
		                              std::pair{"SELECT task_id,name FROM tasks WHERE source_kind='web'", "UPDATE tasks SET name=? WHERE task_id=?"}}) {
			std::vector<std::pair<std::string, std::string>> redacted;
			auto rows = Prepare(target.get(), select);
			while (Row(rows)) {
				auto url = Text(rows, 1), safe = RedactSensitiveQuery(url);
				if (safe != url) redacted.emplace_back(Text(rows, 0), safe);
			}
			rows.reset();
			for (auto const& [id, url] : redacted) Update(target.get(), update, {url, id});
		}
		Sql(target.get(), "VACUUM");
		CheckLibraryFile(target.get());
	}
	catch (...) {
		std::error_code ignored;
		fs::remove_all(directory, ignored);
		throw;
	}
	return {copy, kind, now, static_cast<int64_t>(fs::file_size(copy))};
}

std::vector<LibraryBackup> Index::LibraryBackups() const {
	CheckLocation();
	std::vector<LibraryBackup> result;
	auto backups = file.parent_path() / "backups";
	std::error_code error;
	if (!fs::is_directory(backups) || Linked(backups)) return result;
	for (fs::directory_iterator it(backups, error), end; !error && it != end; it.increment(error)) {
		auto name = it->path().filename().string();
		auto kind = LibraryBackupKind(name);
		Path folder(it->path());
		Path copy = folder / "workbench.sqlite3";
		if (kind.empty() || Linked(folder) || !fs::is_regular_file(copy) || Linked(copy)) continue;
		std::error_code size_error;
		auto bytes = fs::file_size(copy, size_error);
		result.push_back({copy, kind, ModifiedAt(copy), size_error ? 0 : static_cast<int64_t>(bytes)});
	}
	std::sort(result.begin(), result.end(), [](auto const& a, auto const& b) {
		return a.created_at != b.created_at ? a.created_at > b.created_at : a.file > b.file;
	});
	return result;
}

std::optional<LibraryBackup> Index::DailyBackup() {
	CheckLocation();
	auto today = LocalDay(Now());
	auto made_today = [&] {
		for (auto const& backup : LibraryBackups())
			if (backup.kind == "daily" && LocalDay(backup.created_at) == today) return true;
		return false;
	};
	if (made_today()) return std::nullopt;
	WriteLock lock(LibraryBackupFolder(file) / "backups.lock", true);
	if (!lock.Acquired() || made_today()) return std::nullopt;
	auto made = BackupLibrary("daily");
	int kept = 0;
	for (auto const& backup : LibraryBackups()) {
		if (backup.kind != "daily" || ++kept <= 7) continue;
		std::error_code ignored;
		fs::remove_all(backup.file.parent_path(), ignored);
	}
	return made;
}

void Index::RestoreLibrary(Path const& backup) {
	CheckLocation();
	if (!fs::is_regular_file(backup) || Linked(backup)) throw Error("Choose a library backup file.");
	{
		auto source = Connect(backup, SQLITE_OPEN_READONLY);
		CheckLibraryFile(source.get());
	}
	// An older backup is brought to this version in a copy first, as opening it here would.
	auto staging = LibraryBackupFolder(file) / (".restore-" + NewId() + ".tmp");
	if (!fs::create_directory(staging)) throw Error("Cannot prepare the library restore");
	try {
		auto copy = staging / "workbench.sqlite";
		{
			auto source = Connect(backup, SQLITE_OPEN_READONLY);
			auto target = Connect(copy, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
			CopyDatabase(source.get(), target.get());
		}
		{ Index migrated(copy); }
		BackupLibrary("before-restore");
		{
			auto source = Connect(copy, SQLITE_OPEN_READONLY);
			CheckLibraryFile(source.get());
			CopyDatabase(source.get(), db.get());
		}
		// Credentials are not in a backup and may have changed since: every account is checked or authorized again.
		Transaction write(db.get());
		Sql(db.get(), "UPDATE account_profiles SET state='needs_reauth' WHERE state<>'revoked'");
		write.Commit();
	}
	catch (...) {
		std::error_code ignored;
		fs::remove_all(staging, ignored);
		throw;
	}
	std::error_code ignored;
	fs::remove_all(staging, ignored);
	RecoverDownloads();
}

std::string Index::OriginalIdentityBlocker(BackupInfo const& info) const {
	CheckLocation();
	std::vector<std::string> ids{info.id};
	ids.insert(ids.end(), info.episode_ids.begin(), info.episode_ids.end());
	for (auto const& id : ids) {
		auto row = Prepare(db.get(), "SELECT name,root FROM locations WHERE id=? AND root IS NOT NULL");
		Bind(row, 1, id);
		if (Row(row) && PathOccupied(Path(Text(row, 1)) / ".aeg"))
			return Text(row, 0) + " is still at " + Text(row, 1) + ". Restore it as a separate copy, or remove that folder from management first.";
	}
	return {};
}

Manifest Index::RestoreBackup(Path const& package, Path const& parent, std::string const& folder_name, RestoreIdentity identity,
                              std::stop_token stop, CopyProgress const& progress) {
	CheckLocation();
	if (identity == RestoreIdentity::Original) {
		auto blocker = OriginalIdentityBlocker(InspectBackup(package));
		if (!blocker.empty()) throw Error(blocker);
	}
	auto restored = workbench::RestoreBackup(package, parent, folder_name, identity, stop, progress);
	auto check = CheckPlacement(restored);
	switch (check.state) {
		case Placement::New: Remember(restored); break;
		case Placement::Moved: Relocate(restored, check.registered); break;
		case Placement::Detached: RegisterExisting(restored); break;
		case Placement::Registered: case Placement::Duplicate: break;
	}
	if (restored.kind == Kind::Series) PlaceEpisodes(restored);
	return Open(restored.root);
}
}
