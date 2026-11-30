// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"
#include <libaegisub/io.h>

namespace workbench::detail {
std::string NewId();
int64_t Now();
bool Linked(Path const& path);
bool ValidId(std::string const& id);
bool ValidDisplayName(std::string const& name);
std::string ReadBytes(Path const& file);

class WriteLock {
	intptr_t handle = -1;
public:
	explicit WriteLock(Path const& path, bool allow_busy = false);
	~WriteLock();
	WriteLock(WriteLock const&) = delete;
	bool Acquired() const { return handle != -1; }
};

struct FileStamp {
	int64_t bytes;
	std::string identity;
	int64_t modified;
	int32_t nanoseconds = 0;
	bool operator==(FileStamp const&) const = default;
};
struct Fingerprint {
	FileStamp stamp;
	std::string sha256;
};
Path ProjectFile(Manifest const& project, Path const& relative);
Fingerprint HashFile(Manifest const& project, Path const& relative, std::stop_token stop);
FileStamp InspectFile(Manifest const& project, Path const& relative);
bool InternalDirectoryName(Path const& name);
// The form names and search text are compared in: Unicode compatibility normalization with case folding, so
// composed and decomposed letters, full and half width forms and letter case all match.
std::string SearchKey(std::string_view text);
// Files and folders the workbench writes before moving them to their final names.
bool WorkingFile(Path const& name);
struct RemovalScope {
	int64_t files;
	std::string identity, digest;
};
RemovalScope InspectRemovalScope(Path const& root);
std::string InspectRemovalIdentity(Path const& root);
bool ContainsPath(Path const& parent, Path const& child);
bool PathOccupied(Path const& path);
// "volume:identity" of an ordinary file or folder. Renames on its volume, including into the system trash, keep it.
std::string EntryIdentity(Path const& path);
// Copies a file in pieces so a long copy can stop between them, then keeps the source's modification time.
void CopyContents(Path const& from, Path const& to, std::stop_token const& stop);
// Tests replace the volume check to take the move-between-volumes path, and stop at named steps of a file
// operation to leave it as an interrupted process would.
struct FileOperationHooks {
	std::function<bool(Path const&, Path const&)> same_volume;
	std::function<void(std::string_view)> step;
};
extern FileOperationHooks file_operation_hooks;
Path ProjectWriteLock(Path const& root);
void CreateRemovalStage(Path const& directory);
void MoveRemovalFolder(Path const& source, Path const& destination);
// Renames without replacing an existing entry; false when the destination exists.
bool MoveNoReplace(Path const& source, Path const& destination);
void CheckPortableName(std::string const& name);
// "name (n).ext" for files, "name (n)" for folders; n of 1 is the name itself.
std::string Numbered(std::string const& name, bool directory, int n);
// Whether the manifest records an asset at this project path.
bool RegisteredPath(Manifest const& project, Path const& relative);
// An existing directory inside the project, empty for its root, outside any nested project.
Path ProjectDirectory(Manifest const& project, Path const& relative);
std::optional<Manifest> ParentSeries(Manifest const& project);
std::string EpisodeMembership(Manifest const& series, std::string const& project_id, Path const& relative);
std::unique_ptr<agi::io::Save> PrepareEpisodeRemoval(Manifest const& series, std::string const& project_id,
                                                    Path const& relative);
void CommitEpisodeRemoval(Manifest const& series, agi::io::Save& output);
void CheckStop(std::stop_token const& stop);
Manifest LinkEpisode(Manifest const& series, Manifest const& child, std::string const& label);
bool PublishAsset(Manifest const& project, std::string const& task, RegistrationOutput const& output,
                  FileStamp const& verified, bool existing_only);
bool ContainsOutput(Manifest const& project, std::string const& task, RegistrationOutput const& output);
}
