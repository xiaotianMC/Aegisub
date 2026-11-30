// SPDX-License-Identifier: ISC
#include "workbench_process.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace workbench {
namespace {
using Error = std::runtime_error;
using Clock = std::chrono::steady_clock;

// Splits one output into lines, keeping only the last ones.
class Lines {
	ProcessOptions const& options;
	bool error;
	std::string partial;
	bool cut = false;
public:
	std::deque<std::string> kept;
	bool truncated = false;
	Lines(ProcessOptions const& options, bool error) : options(options), error(error) {}
	void Emit() {
		if (options.on_line) options.on_line(error, partial);
		kept.push_back(std::move(partial));
		if (kept.size() > options.keep_lines) { kept.pop_front(); truncated = true; }
		partial.clear();
		cut = false;
	}
	void Add(char const* data, size_t size) {
		for (size_t i = 0; i < size; ++i) {
			char c = data[i];
			if (c == '\n' || c == '\r') {
				// "\r\n" ends one line, and a lone "\r" ends a progress line.
				if (c == '\n' && partial.empty() && last_cr) { last_cr = false; continue; }
				last_cr = c == '\r';
				Emit();
				continue;
			}
			last_cr = false;
			if (partial.size() >= options.max_line) { cut = truncated = true; continue; }
			partial.push_back(c);
		}
	}
	void Finish() { if (!partial.empty() || cut) Emit(); }
	bool last_cr = false;
};

std::vector<std::pair<std::string, std::string>> Environment(ProcessOptions const& options) {
	std::vector<std::pair<std::string, std::string>> env;
#ifdef _WIN32
	for (auto name : {"PATH", "SYSTEMROOT", "WINDIR", "SYSTEMDRIVE", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
	                  "PATHEXT", "COMSPEC", "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE", "TEMP", "TMP"}) {
#else
	for (auto name : {"PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "LC_CTYPE", "TMPDIR"}) {
#endif
		if (auto value = std::getenv(name)) env.emplace_back(name, value);
	}
	env.emplace_back("PYTHONIOENCODING", "utf-8");
	env.emplace_back("PYTHONUTF8", "1");
	env.emplace_back("PYTHONUNBUFFERED", "1");
	for (auto const& [name, value] : options.environment) {
		auto same = [&](auto const& item) {
#ifdef _WIN32
			return _stricmp(item.first.c_str(), name.c_str()) == 0;
#else
			return item.first == name;
#endif
		};
		env.erase(std::remove_if(env.begin(), env.end(), same), env.end());
		env.emplace_back(name, value);
	}
	return env;
}

#ifndef _WIN32
void SetNonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

// Whether any process of the group is left.
bool GroupAlive(pid_t group) { return kill(-group, 0) == 0 || errno == EPERM; }

ProcessResult Run(ProcessOptions const& options, std::stop_token stop) {
	if (options.argv.empty() || !Path(options.argv[0]).is_absolute()) throw Error("The tool's full path is needed to run it.");
	std::vector<std::string> env_text;
	for (auto const& [name, value] : Environment(options)) env_text.push_back(name + "=" + value);
	std::vector<char*> argv, envp;
	for (auto const& arg : options.argv) argv.push_back(const_cast<char*>(arg.c_str()));
	argv.push_back(nullptr);
	for (auto& item : env_text) envp.push_back(item.data());
	envp.push_back(nullptr);
	auto folder = options.folder.string();

	int in[2], out[2], err[2], report[2];
	if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC) || pipe2(err, O_CLOEXEC) || pipe2(report, O_CLOEXEC))
		throw Error("Cannot create pipes for the tool.");
	pid_t pid = fork();
	if (pid < 0) throw Error("Cannot start the tool.");
	if (pid == 0) {
		// Only async-signal-safe calls until exec.
		setpgid(0, 0);
		dup2(in[0], 0); dup2(out[1], 1); dup2(err[1], 2);
		int keep = report[1];
		if (keep != 3) { dup2(keep, 3); keep = 3; }
		fcntl(keep, F_SETFD, FD_CLOEXEC);
#ifdef SYS_close_range
		syscall(SYS_close_range, 4u, ~0u, 0u);
#else
		for (int fd = 4; fd < 1024; ++fd) close(fd);
#endif
		signal(SIGPIPE, SIG_DFL);
		if (chdir(folder.c_str()) == 0) execve(argv[0], argv.data(), envp.data());
		int code = errno;
		(void)!write(keep, &code, sizeof code);
		_exit(127);
	}
	setpgid(pid, pid);
	for (int fd : {in[0], out[1], err[1], report[1]}) close(fd);
	int start_error = 0;
	auto got = read(report[0], &start_error, sizeof start_error);
	close(report[0]);
	if (got == sizeof start_error) {
		close(in[1]); close(out[0]); close(err[0]);
		waitpid(pid, nullptr, 0);
		throw Error("Cannot start " + options.argv[0] + ": " + std::strerror(start_error));
	}

	ProcessResult result;
	Lines lines_out(options, false), lines_err(options, true);
	SetNonBlocking(in[1]); SetNonBlocking(out[0]); SetNonBlocking(err[0]);
	size_t written = 0;
	int input = in[1];
	if (options.input.empty()) { close(input); input = -1; }
	int fds[2] = {out[0], err[0]};
	auto deadline = options.timeout.count() ? Clock::now() + options.timeout : Clock::time_point::max();
	bool ended = false, reaped = false;
	int status = 0;
	auto end_group = [&] {
		kill(-pid, SIGTERM);
		auto grace = Clock::now() + std::chrono::seconds(2);
		while (GroupAlive(pid) && Clock::now() < grace) {
			if (!reaped && waitpid(pid, &status, WNOHANG) == pid) reaped = true;
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		if (GroupAlive(pid)) kill(-pid, SIGKILL);
		ended = true;
	};
	char buffer[16384];
	// Until the tool has ended, even one that closed its outputs early still answers to cancel and the timeout.
	while (fds[0] >= 0 || fds[1] >= 0 || input >= 0 || !reaped) {
		if (!ended && stop.stop_requested()) { result.cancelled = true; end_group(); }
		if (!ended && Clock::now() >= deadline) { result.timed_out = true; end_group(); }
		pollfd wait[3];
		int n = 0;
		for (int fd : fds) if (fd >= 0) wait[n++] = {fd, POLLIN, 0};
		if (input >= 0) wait[n++] = {input, POLLOUT, 0};
		if (poll(wait, static_cast<nfds_t>(n), 50) < 0 && errno != EINTR) break;
		for (int i = 0; i < 2; ++i) {
			if (fds[i] < 0) continue;
			while (true) {
				auto count = read(fds[i], buffer, sizeof buffer);
				if (count > 0) { (i ? lines_err : lines_out).Add(buffer, static_cast<size_t>(count)); continue; }
				if (count == 0) { close(fds[i]); fds[i] = -1; }
				else if (errno != EAGAIN && errno != EINTR) { close(fds[i]); fds[i] = -1; }
				break;
			}
		}
		if (input >= 0) {
			auto count = write(input, options.input.data() + written, options.input.size() - written);
			if (count > 0) written += static_cast<size_t>(count);
			if (written == options.input.size() || (count < 0 && errno != EAGAIN && errno != EINTR)) { close(input); input = -1; }
		}
		// A process that ended leaves its pipes to whatever it started; those are ended with it.
		if (!reaped && waitpid(pid, &status, WNOHANG) == pid) {
			reaped = true;
			if (GroupAlive(pid)) end_group();
		}
		if (ended && reaped && !GroupAlive(pid)) {
			// Whatever is still buffered can be read; nothing will write more.
			for (int& fd : fds) {
				if (fd < 0) continue;
				ssize_t count;
				while ((count = read(fd, buffer, sizeof buffer)) > 0) (&fd == &fds[1] ? lines_err : lines_out).Add(buffer, static_cast<size_t>(count));
				close(fd); fd = -1;
			}
			if (input >= 0) { close(input); input = -1; }
		}
	}
	if (!reaped) waitpid(pid, &status, 0);
	auto settle = Clock::now() + std::chrono::seconds(5);
	while (GroupAlive(pid) && Clock::now() < settle) { kill(-pid, SIGKILL); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
	if (GroupAlive(pid)) throw Error("Processes the tool started did not end.");
	lines_out.Finish(); lines_err.Finish();
	if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
	else if (WIFSIGNALED(status)) { result.signaled = true; result.exit_code = WTERMSIG(status); }
	result.output.assign(lines_out.kept.begin(), lines_out.kept.end());
	result.errors.assign(lines_err.kept.begin(), lines_err.kept.end());
	result.truncated = lines_out.truncated || lines_err.truncated;
	return result;
}
#else
std::wstring Wide(std::string const& text) {
	if (text.empty()) return {};
	int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
	if (size <= 0) throw Error("Invalid text for the tool's command line");
	std::wstring result(static_cast<size_t>(size), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), size);
	return result;
}
// Quotes one argument the way CommandLineToArgvW and the C runtime read it back.
void Quote(std::wstring& line, std::wstring const& arg) {
	if (!line.empty()) line += L' ';
	if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == arg.npos) { line += arg; return; }
	line += L'"';
	for (auto it = arg.begin();; ++it) {
		size_t slashes = 0;
		while (it != arg.end() && *it == L'\\') { ++it; ++slashes; }
		if (it == arg.end()) { line.append(slashes * 2, L'\\'); break; }
		if (*it == L'"') line.append(slashes * 2 + 1, L'\\');
		else line.append(slashes, L'\\');
		line += *it;
	}
	line += L'"';
}
struct Handle {
	HANDLE h = nullptr;
	Handle() = default;
	explicit Handle(HANDLE h) : h(h) {}
	Handle(Handle const&) = delete;
	~Handle() { Close(); }
	void Close() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = nullptr; }
};
// Reads one pipe on its own thread until it ends.
void Pump(HANDLE pipe, Lines& lines, std::mutex& lock) {
	char buffer[16384];
	DWORD count = 0;
	while (ReadFile(pipe, buffer, sizeof buffer, &count, nullptr) && count) {
		std::lock_guard guard(lock);
		lines.Add(buffer, count);
	}
}
DWORD ActiveProcesses(HANDLE job) {
	JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
	if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof info, nullptr)) return 0;
	return info.ActiveProcesses;
}

ProcessResult Run(ProcessOptions const& options, std::stop_token stop) {
	if (options.argv.empty() || !Path(options.argv[0]).is_absolute()) throw Error("The tool's full path is needed to run it.");
	std::wstring line;
	for (auto const& arg : options.argv) Quote(line, Wide(arg));
	std::wstring block;
	auto env = Environment(options);
	std::sort(env.begin(), env.end(), [](auto const& a, auto const& b) { return _stricmp(a.first.c_str(), b.first.c_str()) < 0; });
	for (auto const& [name, value] : env) { block += Wide(name) + L"=" + Wide(value); block.push_back(L'\0'); }
	block.push_back(L'\0');

	SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
	HANDLE raw[6] = {};
	if (!CreatePipe(&raw[0], &raw[1], &inherit, 0) || !CreatePipe(&raw[2], &raw[3], &inherit, 0) || !CreatePipe(&raw[4], &raw[5], &inherit, 0))
		throw Error("Cannot create pipes for the tool.");
	Handle in_read(raw[0]), in_write(raw[1]), out_read(raw[2]), out_write(raw[3]), err_read(raw[4]), err_write(raw[5]);
	for (auto h : {in_write.h, out_read.h, err_read.h}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);

	// Only the three pipe ends go to the tool.
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
	std::vector<char> attributes(size);
	auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
	if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) throw Error("Cannot prepare the tool's start.");
	HANDLE handles[3] = {in_read.h, out_write.h, err_write.h};
	if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr)) {
		DeleteProcThreadAttributeList(list);
		throw Error("Cannot prepare the tool's start.");
	}
	STARTUPINFOEXW info{};
	info.StartupInfo.cb = sizeof info;
	info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	info.StartupInfo.hStdInput = in_read.h;
	info.StartupInfo.hStdOutput = out_write.h;
	info.StartupInfo.hStdError = err_write.h;
	info.lpAttributeList = list;

	Handle job(CreateJobObjectW(nullptr, nullptr));
	if (!job.h) { DeleteProcThreadAttributeList(list); throw Error("Cannot create a job for the tool."); }
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
	// Everything it starts ends when the job's last handle closes, also if this application ends first.
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits);

	PROCESS_INFORMATION started{};
	auto program = Wide(options.argv[0]);
	auto folder = options.folder.wstring();
	BOOL ok = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
	                         CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
	                         block.data(), folder.c_str(), &info.StartupInfo, &started);
	DeleteProcThreadAttributeList(list);
	if (!ok) throw Error("Cannot start " + options.argv[0] + " (error " + std::to_string(GetLastError()) + ").");
	Handle process(started.hProcess), thread(started.hThread);
	// It joins the job before it runs, so nothing it starts can escape the job.
	if (!AssignProcessToJobObject(job.h, process.h)) {
		TerminateProcess(process.h, 1);
		throw Error("Cannot place the tool in a job.");
	}
	ResumeThread(thread.h);
	in_read.Close(); out_write.Close(); err_write.Close();

	ProcessResult result;
	Lines lines_out(options, false), lines_err(options, true);
	std::mutex lock;
	std::thread out_reader([&] { Pump(out_read.h, lines_out, lock); });
	std::thread err_reader([&] { Pump(err_read.h, lines_err, lock); });
	std::thread writer([&] {
		DWORD count = 0;
		size_t done = 0;
		while (done < options.input.size() &&
		       WriteFile(in_write.h, options.input.data() + done, static_cast<DWORD>(std::min<size_t>(options.input.size() - done, 1 << 20)), &count, nullptr))
			done += count;
		in_write.Close();
	});
	auto deadline = options.timeout.count() ? Clock::now() + options.timeout : Clock::time_point::max();
	while (WaitForSingleObject(process.h, 50) == WAIT_TIMEOUT) {
		if (stop.stop_requested()) { result.cancelled = true; break; }
		if (Clock::now() >= deadline) { result.timed_out = true; break; }
	}
	// The whole tree ends with the run, including what the tool left running.
	TerminateJobObject(job.h, 1);
	auto settle = Clock::now() + std::chrono::seconds(5);
	while (ActiveProcesses(job.h) && Clock::now() < settle) Sleep(20);
	bool left = ActiveProcesses(job.h) != 0;
	writer.join();
	out_reader.join();
	err_reader.join();
	if (left) throw Error("Processes the tool started did not end.");
	DWORD code = 0;
	GetExitCodeProcess(process.h, &code);
	result.exit_code = static_cast<int>(code);
	lines_out.Finish(); lines_err.Finish();
	result.output.assign(lines_out.kept.begin(), lines_out.kept.end());
	result.errors.assign(lines_err.kept.begin(), lines_err.kept.end());
	result.truncated = lines_out.truncated || lines_err.truncated;
	return result;
}
#endif
}

ProcessResult RunProcess(ProcessOptions const& options, std::stop_token stop) {
	return Run(options, stop);
}
}
