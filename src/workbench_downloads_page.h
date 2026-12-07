// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_download.h"

#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

class wxWindow;
namespace agi { struct Context; }
namespace workbench::detail { class WriteLock; }

// Runs the downloads of one library in the background: a few at a time, each claimed, run, archived and registered
// in turn, retried after a network failure as its task says. Only one Aegisub instance runs a library's downloads;
// the others leave them queued.
class WorkbenchDownloadQueue {
	struct Worker;
	workbench::Path database;
	std::unique_ptr<workbench::detail::WriteLock> owner; // the library's downloads lock, while this instance runs them
	mutable std::mutex mutex;
	std::map<std::string, workbench::DownloadProgress> progress;
	std::map<std::string, std::unique_ptr<Worker>> running;
	std::set<std::string> finished; // ended since the last Take
	class Timer;
	std::unique_ptr<Timer> timer;
	void Start(std::string const& id);
	void Ended(std::string const& id);
public:
	explicit WorkbenchDownloadQueue(workbench::Path const& database);
	~WorkbenchDownloadQueue();
	static WorkbenchDownloadQueue& For(workbench::Path const& database);
	// Stops every running download and waits for its tools to end; for when the application closes.
	static void ShutdownAll();
	bool Owner() const { return static_cast<bool>(owner); }
	// Looks for downloads to start now rather than at the next tick.
	void Pump();
	// Ends a running attempt; the task records the cancellation.
	void Stop(std::string const& id);
	bool Running(std::string const& id) const;
	std::map<std::string, workbench::DownloadProgress> Progress() const;
	// The tasks whose attempt or archiving ended since the last call.
	std::set<std::string> TakeFinished();
	// Called on the main thread when a task ended a run.
	std::function<void(std::string const&)> on_change;
};

// The download center: the queue with live progress, adding addresses for a project or the Inbox, cancelling,
// retrying, choosing a project for a file in the Inbox, and opening a finished download in the editor.
void ShowWorkbenchDownloads(wxWindow* parent, agi::Context* context, workbench::Path const& database,
                            std::optional<workbench::Manifest> const& project = std::nullopt);
wxWindow* CreateWorkbenchDownloads(wxWindow* parent, agi::Context* context, workbench::Path const& database,
                            std::optional<workbench::Manifest> const& project = std::nullopt);
