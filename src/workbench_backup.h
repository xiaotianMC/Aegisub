// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

#include <stop_token>
#include <string>
#include <vector>

namespace workbench {
// ---- Project and series backups --------------------------------------------------------------------------------
//
// A backup is one zip file in a folder the user chose, outside the project. Its entries are the project's files
// stored as they are, under their paths relative to the project or series folder, and a last entry,
// .aeg/aegisub-backup.json, which lists every file with its size and SHA-256, what was left out and why, and
// the revisions of the manifests it holds. Format 1 backups with a root-level list remain readable.

struct BackupOptions {
	bool light = false;         // only the manifests, covers and subtitle and text files
	bool include_video = false; // a full backup leaves video files out unless asked (Q04)
};
struct BackupFile {
	std::string path; // relative to the project or series folder, with '/'
	int64_t size = 0;
};
struct BackupExclusion {
	std::string path;
	// video, light, snapshots, unfinished, internal, link, other_project
	std::string reason;
	int64_t size = 0;
};
struct BackupPlan {
	Manifest folder;
	BackupOptions options;
	std::vector<BackupFile> files;
	std::vector<std::string> directories; // so empty folders come back too
	std::vector<BackupExclusion> excluded;
	int64_t bytes = 0, excluded_bytes = 0;
};
// What a backup of the project or series would hold. Throws while a file operation in it is unfinished.
BackupPlan PlanBackup(Manifest const& folder, BackupOptions const& options, std::stop_token stop = {});

struct BackupResult {
	Path package;
	int64_t files = 0, bytes = 0;
};
// Writes the backup into `destination`, which must be outside the folder, under a name that is new there. Every
// file is read once while it is written and once more from the finished package to check it. When a file changes
// while it is copied the backup starts over once; when it changes again nothing is kept. Earlier packages are never
// touched. `progress` gets bytes written of the total.
BackupResult WriteBackup(Manifest const& folder, BackupOptions const& options, Path const& destination,
                         std::stop_token stop = {}, CopyProgress const& progress = {});

struct BackupInfo {
	Kind kind = Kind::Project;
	std::string id, name;
	int64_t revision = 0, created_at = 0;
	bool light = false, video = false;
	std::string folder_name;                 // of the folder that was backed up
	int64_t files = 0, bytes = 0;
	std::vector<std::string> episode_ids;    // of a series
	std::vector<BackupExclusion> excluded;
};
// Reads a package's directory and its list without extracting anything, and refuses one that is damaged, not a
// workbench backup, or holds paths that would land outside the folder.
BackupInfo InspectBackup(Path const& package);

enum class RestoreIdentity {
	NewCopy,  // the project, or the series and each of its episodes, get new IDs: a separate copy
	Original, // keeps the IDs; only for bringing back a folder that is gone
};
// Extracts the package into a new folder `parent`/`folder_name`, which must not exist, checking every file against
// the list first. Nothing is placed until all of it has been checked.
Manifest RestoreBackup(Path const& package, Path const& parent, std::string const& folder_name, RestoreIdentity identity,
                       std::stop_token stop = {}, CopyProgress const& progress = {});

// ---- Library backups --------------------------------------------------------------------------------------------

struct LibraryBackup {
	Path file;          // the workbench.sqlite3 copy
	std::string kind;   // daily, manual, before-restore or migration
	int64_t created_at = 0;
	int64_t bytes = 0;
};

namespace detail {
// Removes automatic configuration snapshots beyond the newest 20, keeping the newest of each day for 30 days.
void PruneConfigSnapshots(Path const& directory, int64_t now);
// "YYYYMMDD-HHMMSS" and "YYYYMMDD" of a Unix time, in local time.
std::string LocalStamp(int64_t time);
std::string LocalDay(int64_t time);
// When a file was last written, as a Unix time; -1 when that cannot be read.
int64_t ModifiedAt(Path const& path);
// The address with the values of query parameters that usually carry a token or signature removed.
std::string RedactSensitiveQuery(std::string const& url);
}
}
