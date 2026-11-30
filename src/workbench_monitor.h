// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>

namespace workbench {
// Keeps one project's file index in step with its folder on a thread of its own. It starts with a full scan;
// later notices name the paths that may have changed and only those are read again. When more paths wait
// than the limit allows, or notices were lost, they become one more full scan. A failed or stopped scan keeps
// the last complete one. Nothing here removes or changes a file.
class FileIndexer {
public:
	struct Status {
		bool working = false;  // a scan or an update is running
		bool scanning = false; // that is a full scan
		bool complete = false; // the index matched the folder after the last pass
		std::string error;     // why the last pass failed; the last complete scan is still shown
	};
	FileIndexer(Path database, Manifest project, std::function<void()> changed, size_t limit = 2048);
	~FileIndexer();
	FileIndexer(FileIndexer const&) = delete;
	// A path relative to the project that may have been added, removed, renamed or modified.
	void Changed(Path const& relative);
	// Notices were lost or the user asked for it.
	void Rescan();
	Status Current() const;
	// No pass is running and none is waiting.
	bool Idle() const;

private:
	void Run(std::stop_token stop);
	Path database;
	Manifest project;
	std::function<void()> changed;
	size_t limit;
	mutable std::mutex lock;
	std::condition_variable_any wake;
	std::set<Path> waiting;
	bool rescan = true, retry = false;
	Status status;
	std::jthread thread;
};
}
