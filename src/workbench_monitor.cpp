// SPDX-License-Identifier: ISC
#include "workbench_monitor.h"

#include <libaegisub/exception.h>

#include <optional>
#include <utility>

namespace workbench {
FileIndexer::FileIndexer(Path database, Manifest project, std::function<void()> changed, size_t limit)
: database(std::move(database)), project(std::move(project)), changed(std::move(changed)), limit(limit ? limit : 1) {
	status.working = status.scanning = true;
	thread = std::jthread([this](std::stop_token stop) { Run(stop); });
}

FileIndexer::~FileIndexer() {
	thread.request_stop();
	wake.notify_all();
}

void FileIndexer::Changed(Path const& relative) {
	{
		std::lock_guard guard(lock);
		// After a failure only a full scan can tell what the index missed.
		if (retry) rescan = true;
		else if (!rescan) {
			waiting.insert(relative);
			if (waiting.size() > limit) {
				waiting.clear();
				rescan = true;
			}
		}
	}
	wake.notify_all();
}

void FileIndexer::Rescan() {
	{
		std::lock_guard guard(lock);
		waiting.clear();
		rescan = true;
	}
	wake.notify_all();
}

FileIndexer::Status FileIndexer::Current() const {
	std::lock_guard guard(lock);
	auto current = status;
	if (rescan) current.scanning = true;
	if (rescan || !waiting.empty()) current.working = true;
	return current;
}

bool FileIndexer::Idle() const {
	std::lock_guard guard(lock);
	return !status.working && !rescan && waiting.empty();
}

void FileIndexer::Run(std::stop_token stop) {
	std::optional<Index> index;
	while (!stop.stop_requested()) {
		bool full;
		std::vector<Path> paths;
		{
			std::unique_lock guard(lock);
			wake.wait(guard, stop, [&] { return rescan || !waiting.empty(); });
			if (stop.stop_requested()) return;
			// Notices that arrive during a full scan wait for it and are read again after it is published.
			full = std::exchange(rescan, false);
			if (full) waiting.clear();
			paths.assign(waiting.begin(), waiting.end());
			waiting.clear();
			status.working = true;
			status.scanning = full;
		}
		if (changed) changed();
		std::string error;
		bool needs_scan = false;
		try {
			if (!index) index.emplace(database);
			if (full) index->RebuildFiles(project, stop);
			else needs_scan = !index->ApplyChanges(project, paths, stop);
		}
		catch (agi::UserCancelException const&) { return; }
		catch (agi::Exception const& e) { error = e.GetMessage(); }
		catch (std::exception const& e) { error = e.what(); }
		if (stop.stop_requested()) return;
		{
			std::lock_guard guard(lock);
			if (needs_scan) rescan = true;
			// A failure is not retried on its own, so a folder that went away is not read again and again;
			// the next notice or a rescan request starts a full scan.
			retry = !error.empty();
			if (retry) waiting.clear();
			status.working = status.scanning = false;
			status.complete = error.empty() && !needs_scan;
			status.error = std::move(error);
		}
		if (changed) changed();
	}
}
}
