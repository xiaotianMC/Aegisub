// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_accounts.h"

#include <libaegisub/fs.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace agi { class Options; class Path; }
struct sqlite3;

namespace workbench {
using Path = agi::fs::path;
using Folders = std::map<std::string, std::string>;
enum class Kind { Project, Series };

struct Roots {
	Path templates;
	Path database;
	static Roots Resolve(agi::Path const& paths);
};

Folders DefaultFolders(Kind kind);
struct DirectoryTemplate {
	Folders folders;
	std::optional<std::string> bytes;
};
DirectoryTemplate LoadTemplate(Path const& directory, Kind kind);
void SaveTemplate(Path const& directory, Kind kind, Folders const& folders, DirectoryTemplate const& expected);
Folders ImportTemplate(Path const& file, Kind kind);
void ExportTemplate(Path const& file, Kind kind, Folders const& folders);

struct PreferenceChange {
	std::string key;
	bool current, incoming;
};
struct PreferenceImport {
	Path source, destination;
	std::optional<std::string> previous_file;
	std::vector<PreferenceChange> choices;
};
PreferenceImport PreviewPreferences(Path const& source, Path const& destination, agi::Options& active);
Path ImportPreferences(PreferenceImport const& preview, std::vector<size_t> const& selected, agi::Options& active);

struct Metadata {
	std::string description, source, source_language, target_language, owner;
	std::vector<std::string> tags;
	std::string status = "todo";
	bool operator==(Metadata const&) const = default;
};
struct Episode {
	std::string project_id, label, name;
	Path relative;
};
struct Manifest {
	Path root;
	Kind kind;
	std::string id, name;
	int64_t revision;
	Folders folders;
	std::string bytes; // Compare the exact opened revision, including edits made by other tools.
	Path cover; // Relative to the project or series, empty if no cover was chosen.
	Metadata metadata;
	std::vector<Episode> episodes;
	int64_t updated_at = 0;
};

struct EpisodeState {
	std::string name, status, error;
};
struct SeriesOverview {
	Manifest series;
	std::vector<EpisodeState> states; // Same order as series.episodes.
};
SeriesOverview InspectSeries(Manifest const& series, std::stop_token stop = {});
Manifest OpenEpisode(Manifest const& series, Episode const& episode);
Manifest RemoveEpisode(Manifest const& series, std::string const& project_id);
Manifest CreateEpisodeProject(Manifest const& series, std::string const& name, Folders const& folders);

Manifest Create(Path const& parent, std::string const& name, Kind kind, Folders const& folders);
Manifest RegisterFolder(Path const& root, std::string const& name, Kind kind, Folders const& folders);
Manifest Open(Path const& root);
Manifest Rename(Manifest const& expected, std::string const& name);
Manifest UpdateMetadata(Manifest const& expected, Metadata const& values);
Path CoverFile(Manifest const& manifest);
Manifest SetCover(Manifest const& expected, Path const& source,
                  std::function<bool(std::string const&)> const& can_decode);

struct Location {
	std::string id, name;
	Path root;
	std::string page{}, status{};
	int64_t updated_at = 0;
	Path cover{};
	int64_t generation = 1;
};
enum class FolderDisposition { Trash, Permanent };
struct FolderRemoval {
	Location location;
	Manifest project;
	std::optional<Manifest> series;
	int64_t files, tasks;
	std::string identity, scope, task_scope;
};
struct FolderRemovalRecovery {
	Path staged;
	bool can_confirm, can_restore;
};
enum class LibraryView { All, Series, Recent };
enum class FileView { All, Recent, Video, Subtitles };
enum class FileEvent { Opened, Saved, Exported };
enum class TaskView { Registrations, Downloads, Unfinished };
FileView MediaKind(std::string_view path);
Path ResolveProjectFile(Manifest const& project, Path const& relative);
struct StatusHint { std::string token, status; bool download = false; };

struct FileEntry {
	Path relative;
	int64_t bytes;
};
enum class FileOrder { Default, Name, Size };
struct DirectoryEntry {
	Path name;
	bool directory;
	int64_t bytes, modified; // modified is in seconds since the Unix epoch
};
// Lists one folder of a project (empty for its root), leaving out workbench data, links and nested projects.
std::vector<DirectoryEntry> ListDirectory(Manifest const& project, Path const& relative);
// Creates an empty folder inside an existing project folder and returns its relative path.
Path CreateFolder(Manifest const& project, Path const& parent, std::string const& name);
// Renames a project file or folder in place and updates the asset paths and template folders that the manifest
// records under it. The entry is left where it was when in_use reports it open or the manifest cannot be saved.
Manifest RenameEntry(Manifest const& expected, Path const& relative, std::string const& name,
                     std::function<bool(Path const&)> const& in_use = {});
// How far a copy between volumes is: files copied, of how many. Called before each file.
using CopyProgress = std::function<void(int64_t done, int64_t total)>;
// What to do when the destination folder already has an entry of the same name. Replace applies to a file
// over a file only; the old file is set aside until the new one is in place.
enum class NameConflict { Skip, KeepBoth, Replace };
struct EntryResult {
	Path source, relative; // relative is the new name inside the project
	enum Outcome { Done, Skipped, Failed } outcome = Failed;
	std::string error;
	std::vector<FileEntry> files; // the regular files that were copied
};
// Copies a file or folder from outside into an existing project folder. Nothing is replaced unless conflict is
// Replace, and never a file the manifest records as an asset.
EntryResult ImportEntry(Manifest const& project, Path const& source, Path const& folder, NameConflict conflict,
                        std::stop_token stop = {});
// Copies a file or folder of the project into one of its folders, with the same rules as ImportEntry.
EntryResult CopyEntry(Manifest const& project, Path const& relative, Path const& folder, NameConflict conflict,
                      std::stop_token stop = {});
struct MoveOutcome {
	Manifest project;
	std::optional<Path> moved; // the new relative path; empty when skipped, unchanged when already in the folder
	std::vector<Path> left;    // a move between volumes leaves files that changed while it ran at their old place
};
// Moves a project file or folder into another project folder and updates the manifest records under it, as
// RenameEntry does. A move to another volume copies and verifies the entry first, then removes from the old place
// only what is still as it was copied. Replace is for moves on one volume.
MoveOutcome MoveEntry(Manifest const& expected, Path const& relative, Path const& folder, NameConflict conflict,
                      std::function<bool(Path const&)> const& in_use = {}, std::stop_token stop = {},
                      CopyProgress const& progress = {});
// Unregister keeps the files and removes only the asset records under the entry, so later scans list them as
// ordinary files. Trash and Permanent hand the entry to dispose, then drop the records of assets that are gone.
enum class EntryRemoval { Unregister, Trash, Permanent };
struct RemovalOutcome {
	Manifest project;
	std::vector<std::string> assets; // the asset ids no longer recorded
	bool removed = false;            // the entry is no longer on disk
};
RemovalOutcome RemoveEntry(Manifest const& expected, Path const& relative, EntryRemoval mode,
                           std::function<void(Path const&)> const& dispose = {},
                           std::function<bool(Path const&)> const& in_use = {});
// The number of registered assets at or under a project path.
size_t CountAssets(Manifest const& project, Path const& relative);

// The file operations in a project's history, newest first. blocked says why Undo is unavailable; Undo is offered
// for renames, moves on one volume and moves to the system Trash, while the entry is still where the operation left
// it and its old place is free.
struct FileHistoryEntry {
	std::string event_id, operation;
	int64_t at = 0;
	Path from, to; // a removal records only from
	size_t assets = 0;
	bool undone = false;
	std::string blocked;
};
std::vector<FileHistoryEntry> FileHistory(Manifest const& project, size_t limit = 200);
struct RestoredAsset {
	std::string asset_id, task_id, output_id;
	Path relative;
};
struct UndoOutcome {
	Manifest project;
	Path from, to;                      // the entry went from `from` back to `to`
	bool restored = false;              // it came back from the system Trash
	std::vector<RestoredAsset> assets;  // records restored with it
};
UndoOutcome UndoFileOperation(Manifest const& expected, std::string const& event_id,
                              std::function<bool(Path const&)> const& in_use = {});
// Moves that change registered asset paths and moves between volumes keep a checkpoint in the project until they
// finish. Resuming completes what can be verified and leaves the rest for the user to check.
struct InterruptedOperation {
	std::string id, operation;
	Path from, to;
	enum State { Finished, RolledBack, NeedsCheck } state = NeedsCheck;
	std::vector<Path> left; // files left at the old place
};
std::vector<InterruptedOperation> ResumeFileOperations(Manifest const& expected);
// Forgets an interrupted operation the user has checked by hand.
void DismissFileOperation(Manifest const& expected, std::string const& id);
struct ScanState {
	int64_t generation = 0, files = 0;
};
// Search covers project and series names with their details, indexed file paths and task records; never what
// is inside a file.
enum class SearchKind { Project, Series, Task, File };
struct SearchResult {
	SearchKind kind;
	std::string id;           // the project, series or task; for a file, its project
	std::string name;         // the project, series or task name; for a file, its project's name
	Path root;                // the project or series folder; for a task or a file, its project's folder if it has one
	Path relative;            // a file's path in its project
	std::string project_id;   // the project a task or file belongs to
	std::string detail;       // a task's state
	bool download = false;    // a task that downloads from the web, rather than a registration
	bool offline = false;     // the folder is not reachable now; a file comes from the last scan
};
// What a file search could not cover: registered projects not scanned yet, and those whose folder is not reachable.
struct SearchScope {
	int64_t projects = 0, unscanned = 0, offline = 0;
};
struct RegistrationTask {
	std::string id, project_id, project_name, name, state, reason;
	int64_t outputs, registered;
};
struct RegistrationOutput {
	std::string id, asset_id;
	Path relative;
	int64_t bytes;
	std::string sha256, file_id, stage;
};

// How a project or series folder that was just opened relates to the local registration of its ID.
enum class Placement {
	New,        // not registered here: on a new machine, or never registered
	Registered, // registered at this folder
	Moved,      // registered at a folder that no longer holds it
	Duplicate,  // registered at another folder that still holds the same ID: one of them is a copy
	Detached,   // removed from management here; registering it again brings back its paused tasks
};
struct PlacementCheck {
	Placement state = Placement::New;
	Location registered; // where it is registered, unless New
};
// What registering a series' episodes found.
struct EpisodePlacement {
	int64_t registered = 0, relocated = 0, missing = 0, duplicates = 0;
	std::vector<std::string> notes; // one line for each episode that was not found or needs a choice
};
// Moving a whole project or series folder to another parent folder.
struct FolderMovePreview {
	Manifest folder;
	Path target;                       // where the folder will be
	bool across_volumes = false;       // copied and checked, then removed from the old place
	int64_t files = 0;
	std::vector<Manifest> episodes;    // a series' episodes inside its folder, which move with it
	std::vector<std::string> external; // media a subtitle names outside the folder: "subtitle → media"
};
// Refuses an episode of a series (the series moves instead), a target inside the folder, and a name already used.
FolderMovePreview PreviewFolderMove(Manifest const& folder, Path const& parent);
struct FolderMoveOutcome {
	Manifest moved;
	std::vector<Path> left; // what stayed at the old place after a move between volumes
};
// Moves the folder without replacing anything and records move_folder with the old place, so media a subtitle
// names relative to the old place can still be found. Between volumes the copy is checked file by file and the
// old place keeps whatever changed during the move.
// `registered` moves the local registration to the moved folder; between volumes the old place is cleaned only
// after it succeeds, and when it fails the copy is removed instead.
FolderMoveOutcome MoveFolder(FolderMovePreview const& preview, std::function<void(Manifest const&)> const& registered = {},
                             std::stop_token stop = {}, CopyProgress const& progress = {});
// Where media a subtitle names is now, for a subtitle whose project folder moved: the stored path read from the
// subtitle's old place. Empty when the project has no record of a move or nothing is there.
Path MovedMedia(Path const& subtitle, std::string const& stored);
// Gives a copy of a project its own ID, so it and the original can both be registered.
Manifest NewIdentity(Manifest const& copy);

// A browser profile the user allowed to be read without asking first.
struct BrowserConsentEntry {
	std::string browser; // as yt-dlp names it
	Path profile;
	std::string container;
	int64_t granted_at = 0;
};

// A download from the web. Without a project it waits in the Inbox, after downloading, for one to be chosen.
struct DownloadRequest {
	std::string project_id; // empty for the Inbox
	std::string url;
	std::string account_id; // empty for an anonymous download, which the user chose
	std::string rule = "platform";
	std::string name_template = "E{episode} - {title} [{site}-{id}]";
};
struct DownloadTask {
	std::string id, project_id, project_name, name, account_id, url, site, rule, name_template;
	// queued, resolving, running, postprocessing, verifying, awaiting_assignment, archiving, registering,
	// succeeded, needs_attention, failed, cancelled, interrupted, paused_project
	std::string state, reason;
	std::string problem;              // DownloadProblemId of the last failure
	std::string extractor, source_id, title, ext;
	std::string stage = "none";       // none, partial, downloaded, archived, registered
	Path staged;                      // the downloaded file while it waits to be archived
	Path archived;                    // where it went in the project
	int64_t attempts = 0, retries = 0, retry_at = 0, downloaded = -1, total = -1, created_at = 0, updated_at = 0;
	bool cancel_requested = false;
	bool Active() const;              // a process or file step of it may be running
	bool Finished() const { return state == "succeeded" || state == "cancelled"; }
};
// The attempt a download runs as, with the credential revision it is fixed to.
struct DownloadClaim {
	DownloadTask task;
	std::string attempt;
	int64_t revision = -1; // -1 for an anonymous download
};
// How an attempt ended. A network problem is retried by itself up to `retries` times, with growing waits.
struct DownloadEnd {
	std::string problem;  // DownloadProblemId, empty when a file was downloaded
	std::string reason;
	Path file;            // the downloaded file, when there is one
	bool cancelled = false;
	int max_retries = 3;
};

struct LibraryBackup;
struct BackupInfo;
enum class RestoreIdentity;
class Index {
	struct CloseDatabase { void operator()(sqlite3 *db) const; };
	std::unique_ptr<sqlite3, CloseDatabase> db;
	Path file;
	void CheckLocation() const;
	void RecoverFolderRemovals();
	void RecordLeft(Manifest const& project, std::vector<Path> const& left);
public:
	explicit Index(Path const& database);
	void Remember(Manifest const& manifest);
	Location RegisteredLocation(std::string const& id) const;
	int64_t PendingTasks(std::string const& id) const;
	void Unmanage(Location const& expected);
	FolderRemoval PreviewFolderRemoval(Location const& expected) const;
	void RemoveFolder(FolderRemoval const& expected, FolderDisposition mode,
	                  std::function<void(Path const&)> const& dispose);
	std::vector<Location> UncertainFolderRemovals() const;
	std::optional<FolderRemovalRecovery> FolderRecovery(Location const& expected) const;
	void ConfirmFolderRemoval(Location const& expected);
	void RestoreFolderRemainder(Location const& expected);
	void RegisterExisting(Manifest const& manifest);
	PlacementCheck CheckPlacement(Manifest const& found) const;
	// Moves the registration to the folder of `found` after the user chose it; the index of its files is read
	// again from the new folder. Refused while one of its tasks is running.
	void Relocate(Manifest const& found, Location const& expected);
	// Registers or relocates each episode found at its place in the series folder. An episode registered at
	// another folder that still holds it is left for the user to choose.
	EpisodePlacement PlaceEpisodes(Manifest const& series);
	// Moves a project or series folder after PreviewFolderMove and moves the registrations of the folder and its
	// episodes along. Refused while one of their tasks runs or a folder removal is pending.
	FolderMoveOutcome MoveFolder(FolderMovePreview const& preview, std::stop_token stop = {}, CopyProgress const& progress = {});
	Manifest AddEpisode(Manifest const& series, Manifest const& child, std::string const& label);
	void Visit(Manifest const& project, std::string const& page);
	std::vector<Location> List(int offset = 0, int count = 50, LibraryView view = LibraryView::All, std::string const& search = {},
	                           std::string const& status = {}) const;
	bool RecordFile(Manifest const& project, Path const& relative, FileEvent event);
	std::optional<StatusHint> SuggestedStatus(Manifest const& project) const;
	Manifest ResolveSuggestion(Manifest const& project, StatusHint const& hint, bool accept);
	ScanState Scan(std::string const& project_id) const;
	std::vector<FileEntry> Files(std::string const& project_id, int offset = 0, int count = 50, FileView view = FileView::All,
	                             FileOrder order = FileOrder::Default, bool descending = false, std::string const& filter = {}) const;
	// Renames through workbench::RenameEntry, refusing paths an unfinished registration still reads, then
	// moves the indexed, recent and registered paths along with it.
	Manifest RenameEntry(Manifest const& project, Path const& relative, std::string const& name,
	                     std::function<bool(Path const&)> const& in_use = {});
	void RecordImported(Manifest const& project, std::vector<FileEntry> const& files);
	EntryResult CopyEntry(Manifest const& project, Path const& relative, Path const& folder, NameConflict conflict,
	                      std::stop_token stop = {});
	MoveOutcome MoveEntry(Manifest const& project, Path const& relative, Path const& folder, NameConflict conflict,
	                      std::function<bool(Path const&)> const& in_use = {}, std::stop_token stop = {},
	                      CopyProgress const& progress = {});
	RemovalOutcome RemoveEntry(Manifest const& project, Path const& relative, EntryRemoval mode,
	                           std::function<void(Path const&)> const& dispose = {},
	                           std::function<bool(Path const&)> const& in_use = {});
	UndoOutcome UndoFileOperation(Manifest const& project, std::string const& event_id,
	                              std::function<bool(Path const&)> const& in_use = {});
	std::vector<InterruptedOperation> ResumeFileOperations(Manifest const& project);
	void DismissFileOperation(Manifest const& project, std::string const& id);
	void RebuildFiles(Manifest const& project, std::stop_token stop = {});
	// Matches the text anywhere in the searched fields after both are brought to SearchKey form, so % and _ are
	// ordinary characters. Projects and series come first, then tasks, then files; within each, a match at the
	// start of a name before one inside it. Stopping interrupts the query.
	std::vector<SearchResult> Search(std::string const& text, std::optional<SearchKind> only = {}, int offset = 0,
	                                 int count = 50, std::stop_token stop = {}) const;
	SearchScope Scope() const;
	// Reads the named project paths again from the disk and updates the index for them and everything under them.
	// False when the project has no complete scan yet to update.
	bool ApplyChanges(Manifest const& project, std::vector<Path> const& changed, std::stop_token stop = {});
	std::string QueueRegistration(Manifest const& project, std::vector<Path> const& files, std::stop_token stop = {});
	std::vector<RegistrationTask> Tasks(TaskView view, int offset, int count, std::string const& project_id = {}) const;
	std::vector<RegistrationTask> Registrations(int offset = 0, int count = 50) const { return Tasks(TaskView::Registrations, offset, count); }
	int64_t UnfinishedRegistrations() const;
	std::vector<RegistrationOutput> Outputs(std::string const& task_id, int offset = 0, int count = 50) const;
	void RunRegistration(std::string const& task_id, std::stop_token stop = {});
	void CancelRegistration(std::string const& task_id);
	void RecoverInterrupted();

	// Accounts for the supported sites. A credential is a site's cookies only; a session one lives in this
	// process, a remembered one in the system keychain, and neither is ever written in plain text.
	Account CreateAccount(std::string const& site, std::string const& name);
	Account GetAccount(std::string const& id) const;
	std::vector<Account> Accounts(std::string const& site = {}) const;
	void RenameAccount(std::string const& id, std::string const& name);
	// Keeps the site's cookies as the account's next credential revision, state unknown until checked. The old
	// revision is removed once no unfinished attempt reads it. Throws when a remembered credential cannot be
	// saved and read back from the keychain intact, or when there are no cookies of the site.
	Account StoreCredential(std::string const& id, std::vector<Cookie> const& cookies, AuthSource source,
	                        Persistence persistence, std::string const& browser, SecretKeeper const& keeper);
	// The cookie file of the current credential. Nothing, with the account set to needs_reauth, when it was
	// for an earlier run, another machine or user account, or the keychain no longer has it.
	std::optional<std::string> LoadCredential(std::string const& id, SecretKeeper const& keeper);
	// Records a check of that credential revision; ignored when the credential changed meanwhile.
	void SetAccountState(std::string const& id, int64_t revision, AccountState state);
	// Unfinished tasks naming the account, shown before it is cleared.
	std::vector<std::pair<std::string, std::string>> AccountTasks(std::string const& id) const;
	// Stops the credential being used at once and removes it; false when removing it from the keychain failed,
	// which is tried again later. Clearing here does not sign the account out on the site.
	bool ClearCredential(std::string const& id, SecretKeeper const& keeper);
	// Refused while a task names the account.
	void RemoveAccount(std::string const& id, SecretKeeper const& keeper);
	// Removes old and cleared credentials no unfinished attempt reads; returns how many are still waiting.
	int64_t RetryCredentialCleanup(SecretKeeper const& keeper);
	// Cookie files the user imported from: never registered, listed or backed up by the workbench.
	void MarkSensitiveFile(Path const& path);
	bool SensitiveFile(Path const& path) const;
	// Q07: reading a browser profile asks first unless the user chose not to be asked again for it.
	bool BrowserConsent(std::string const& browser, Path const& profile, std::string const& container) const;
	void RememberBrowserConsent(std::string const& browser, Path const& profile, std::string const& container);
	std::vector<BrowserConsentEntry> BrowserConsents() const;
	void RevokeBrowserConsent(std::string const& browser, Path const& profile, std::string const& container);

	// Downloads. Each runs as attempts that a scheduler claims; the file then goes to the project or the Inbox,
	// and is registered as the project's asset.
	std::string QueueDownload(DownloadRequest const& request);
	std::vector<DownloadTask> Downloads(int offset = 0, int count = 50, std::string const& project_id = {}) const;
	DownloadTask GetDownload(std::string const& id) const;
	// Queued downloads whose wait has passed, oldest first, and those to archive.
	std::vector<std::string> ReadyDownloads(int64_t now) const;
	// Takes a queued download for an attempt; nothing when it was taken, cancelled or is still waiting.
	std::optional<DownloadClaim> ClaimDownload(std::string const& id, int64_t now);
	void SetDownloadPhase(DownloadClaim const& claim, std::string const& state);
	void RecordDownloadInfo(std::string const& id, std::string const& extractor, std::string const& source_id,
	                        std::string const& title, std::string const& ext);
	void RecordDownloadProgress(std::string const& id, int64_t downloaded, int64_t total);
	// Ends the attempt. A file goes on to archiving, or to the Inbox when there is no project.
	DownloadTask FinishDownload(DownloadClaim const& claim, DownloadEnd const& end);
	// Puts the downloaded file in the project by the task's rule and registers it. Safe to run again after an
	// interruption: a file already archived is checked and registered, not copied twice.
	DownloadTask ArchiveDownload(std::string const& id, std::stop_token stop = {});
	// Gives a download waiting in the Inbox its project and rule.
	void AssignDownload(std::string const& id, std::string const& project_id, std::string const& rule);
	// A queued or waiting download is cancelled at once; a running one when its attempt ends. Files already in a
	// project stay. A downloaded file in the Inbox is removed with the cancellation.
	DownloadTask CancelDownload(std::string const& id);
	// Starts a failed, cancelled or interrupted download again; a downloaded file is archived, not downloaded again.
	void RetryDownload(std::string const& id);
	// After a crash: attempts that were running become interrupted; archiving continues. Needs no other instance
	// to be running downloads.
	void RecoverDownloads();
	// Removes the download folders of downloads that finished or no longer exist; returns how many.
	int64_t CleanDownloadFolders();
	Path DownloadFolder(std::string const& id) const; // where an attempt downloads to
	Path InboxFolder(std::string const& id) const;    // where a download without a project waits

	// ---- Backups (workbench_backup.h) ----
	// A consistent copy of the library in backups/ beside it, with tokens taken out of download addresses. The
	// library holds no credential, only references to them.
	LibraryBackup BackupLibrary(std::string const& kind = "manual");
	// The first start of a day makes a backup; the newest 7 of them are kept. Empty when there is one for today
	// already, or another instance is making it.
	std::optional<LibraryBackup> DailyBackup();
	std::vector<LibraryBackup> LibraryBackups() const;
	// Replaces the library with a backup after backing the current one up. Accounts must be checked or authorized
	// again afterwards. The downloads of this library must not be running.
	void RestoreLibrary(Path const& backup);
	// Why a backup cannot be restored with its own IDs: a folder with one of them is still registered and present.
	std::string OriginalIdentityBlocker(BackupInfo const& info) const;
	// Restores a project or series backup into a new folder and registers it.
	Manifest RestoreBackup(Path const& package, Path const& parent, std::string const& folder_name, RestoreIdentity identity,
	                       std::stop_token stop = {}, CopyProgress const& progress = {});
};
}
