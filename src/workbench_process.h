// SPDX-License-Identifier: ISC
#pragma once
#include "workbench_store.h"

#include <chrono>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace workbench {
// One run of an external tool for downloads: started from an argument list without a shell, with only the
// environment it is given, its input written and closed, both outputs read line by line with bounded memory,
// and every process it started ended before the run returns.
struct ProcessOptions {
	std::vector<std::string> argv;  // argv[0] is the program's full path
	Path folder;                    // the working folder
	// Added to the few variables a tool needs to run (the search path, the home and user folders, the language
	// and, on Windows, the system folders); nothing else of this process's environment is passed on.
	std::vector<std::pair<std::string, std::string>> environment;
	std::string input;              // written to the standard input, which is then closed
	std::chrono::milliseconds timeout{0}; // zero for none
	size_t keep_lines = 200;        // the last lines of each output kept in the result
	size_t max_line = 64 * 1024;    // longer lines are cut, and the result says so
	// Each complete line, without its end, as it arrives, on a thread of the run (one at a time). A carriage
	// return also ends a line, as progress output uses it.
	std::function<void(bool error, std::string_view line)> on_line;
};
struct ProcessResult {
	int exit_code = -1;      // the exit status, or the signal number when signaled
	bool signaled = false;   // ended by a signal (on Windows, never)
	bool timed_out = false;
	bool cancelled = false;
	bool truncated = false;  // lines were cut or dropped from the kept ones
	std::vector<std::string> output, errors; // the last kept lines of each output
	bool Succeeded() const { return !signaled && !timed_out && !cancelled && exit_code == 0; }
};
// Runs the process to its end, or until `stop` is requested or the timeout passes, which end it and everything it
// started. Throws when it cannot be started or its processes cannot be confirmed ended.
ProcessResult RunProcess(ProcessOptions const& options, std::stop_token stop = {});
}
