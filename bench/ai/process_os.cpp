// Operating-system layer of the process runner (process_os.hpp).

#include "process_os.hpp"

#include <algorithm>
#include <array>
#include <cwchar>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _WIN32
// PROC_THREAD_ATTRIBUTE_HANDLE_LIST needs at least the Vista API level.
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace azri::ai::os {

std::string quote_windows_argument(std::string_view argument) {
    if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string_view::npos) {
        return std::string(argument);
    }
    std::string quoted = "\"";
    std::size_t backslashes = 0;
    for (const char c : argument) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        // Backslashes before a quote are doubled and the quote is escaped;
        // backslashes before any other character stay literal.
        quoted.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        quoted += c;
        backslashes = 0;
    }
    // Trailing backslashes are doubled so the closing quote stays a delimiter.
    quoted.append(backslashes * 2, '\\');
    quoted += '"';
    return quoted;
}

namespace {

// Why an environment override cannot be used, or nullopt: a name is not empty and holds no
// '=' or NUL, and a value holds no NUL (neither platform can pass them to a child).
std::optional<std::string> environment_problem(const Environment& environment) {
    for (const auto& [name, value] : environment) {
        if (name.empty() || name.find_first_of(std::string_view("=\0", 2)) != std::string::npos) {
            return "invalid environment variable name '" + name + "'";
        }
        if (value.find('\0') != std::string::npos) {
            return "the value of the environment variable " + name + " holds a NUL byte";
        }
    }
    return std::nullopt;
}

}  // namespace

#ifdef _WIN32

namespace {

// The Windows command line is capped at 32,767 characters including its NUL.
constexpr std::size_t max_command_line = 32767;

std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = static_cast<int>(text.size());
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), size, wide.data(), length);
    return wide;
}

std::string windows_error(const char* what) {
    return std::string(what) + " failed (Windows error " + std::to_string(GetLastError()) + ")";
}

void close_handle(HANDLE& handle) {
    if (handle != nullptr) {
        CloseHandle(handle);
        handle = nullptr;
    }
}

// The six ends of the three pipes. Only the child's ends are inheritable.
struct PipeSet {
    HANDLE child_in = nullptr;
    HANDLE parent_in = nullptr;
    HANDLE parent_out = nullptr;
    HANDLE child_out = nullptr;
    HANDLE parent_err = nullptr;
    HANDLE child_err = nullptr;

    void close_child_ends() {
        close_handle(child_in);
        close_handle(child_out);
        close_handle(child_err);
    }
    void close_all() {
        close_child_ends();
        close_handle(parent_in);
        close_handle(parent_out);
        close_handle(parent_err);
    }
};

bool make_pipe(HANDLE& read_end, HANDLE& write_end, bool parent_reads) {
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    if (!CreatePipe(&read_end, &write_end, &inherit, 0)) {
        return false;
    }
    return SetHandleInformation(parent_reads ? read_end : write_end, HANDLE_FLAG_INHERIT, 0) != 0;
}

// A Job object whose last handle closing kills every process in it.
HANDLE make_job() {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr) {
        return nullptr;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                 sizeof(limits))) {
        CloseHandle(job);
        return nullptr;
    }
    return job;
}

std::wstring command_line(const std::vector<std::string>& argv) {
    std::string line;
    for (std::size_t index = 0; index < argv.size(); ++index) {
        if (index > 0) {
            line += ' ';
        }
        line += quote_windows_argument(argv[index]);
    }
    return widen(line);
}

// Case-insensitive comparison of two environment variable names.
int compare_names(std::wstring_view first, std::wstring_view second) {
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(),
                                static_cast<int>(second.size()), TRUE);
}

// A UTF-16 environment block: the parent's variables except those `overrides` names (an
// override replaces a variable of the same name, compared case-insensitively), then the
// overrides, sorted by name as CreateProcessW documents; each entry ends in NUL and so does
// the block. False when the parent's environment cannot be read.
bool environment_block(const Environment& overrides, std::wstring& block) {
    struct Entry {
        std::wstring name;
        std::wstring text;
    };
    std::vector<Entry> entries;
    std::vector<std::wstring> names;
    for (const auto& item : overrides) {
        names.push_back(widen(item.first));
    }
    wchar_t* const strings = GetEnvironmentStringsW();
    if (strings == nullptr) {
        return false;
    }
    for (const wchar_t* cursor = strings; *cursor != L'\0'; cursor += std::wcslen(cursor) + 1) {
        const std::wstring_view text(cursor);
        // A name may itself start with '=' (the per-drive directories "=C:").
        const std::wstring_view name = text.substr(0, text.find(L'=', 1));
        const bool replaced = std::any_of(names.begin(), names.end(), [name](const std::wstring& other) {
            return compare_names(name, other) == CSTR_EQUAL;
        });
        if (!replaced) {
            entries.push_back(Entry{std::wstring(name), std::wstring(text)});
        }
    }
    FreeEnvironmentStringsW(strings);
    for (std::size_t index = 0; index < overrides.size(); ++index) {
        entries.push_back(Entry{names[index], names[index] + L"=" + widen(overrides[index].second)});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& first, const Entry& second) {
        return compare_names(first.name, second.name) == CSTR_LESS_THAN;
    });
    block.clear();
    for (const Entry& entry : entries) {
        block += entry.text;
        block += L'\0';
    }
    block += L'\0';
    return true;
}

// Starts the child suspended, inheriting exactly its three pipe ends. `environment` is the
// child's whole UTF-16 environment block, or empty for the parent's.
bool create_suspended(std::wstring& line, const std::filesystem::path& cwd, PipeSet& pipes,
                      std::wstring& environment, PROCESS_INFORMATION& info, std::string* reason) {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        *reason = windows_error("InitializeProcThreadAttributeList");
        return false;
    }
    std::array<HANDLE, 3> inherited{pipes.child_in, pipes.child_out, pipes.child_err};
    bool ok = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                        inherited.data(), sizeof(HANDLE) * inherited.size(),
                                        nullptr, nullptr) != 0;
    if (!ok) {
        *reason = windows_error("UpdateProcThreadAttribute");
    } else {
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = pipes.child_in;
        startup.StartupInfo.hStdOutput = pipes.child_out;
        startup.StartupInfo.hStdError = pipes.child_err;
        startup.lpAttributeList = attributes;
        const std::wstring directory = cwd.empty() ? std::wstring() : cwd.wstring();
        DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
        if (!environment.empty()) {
            flags |= CREATE_UNICODE_ENVIRONMENT;
        }
        ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, flags,
                            environment.empty() ? nullptr : environment.data(),
                            directory.empty() ? nullptr : directory.c_str(),
                            &startup.StartupInfo, &info) != 0;
        if (!ok) {
            *reason = windows_error("CreateProcessW");
        }
    }
    DeleteProcThreadAttributeList(attributes);
    return ok;
}

}  // namespace

std::optional<Spawned> spawn(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                             std::string* error, const Environment& environment) {
    PipeSet pipes;
    HANDLE job = nullptr;
    const auto fail = [&](std::string reason) -> std::optional<Spawned> {
        pipes.close_all();
        close_handle(job);
        if (error != nullptr) {
            *error = std::move(reason);
        }
        return std::nullopt;
    };
    if (argv.empty()) {
        return fail("empty argv");
    }
    if (const std::optional<std::string> problem = environment_problem(environment)) {
        return fail(*problem);
    }
    std::wstring line = command_line(argv);
    if (line.size() >= max_command_line) {
        return fail("command line longer than 32,767 characters");
    }
    if (!make_pipe(pipes.child_in, pipes.parent_in, false) ||
        !make_pipe(pipes.parent_out, pipes.child_out, true) ||
        !make_pipe(pipes.parent_err, pipes.child_err, true)) {
        return fail(windows_error("CreatePipe"));
    }
    job = make_job();
    if (job == nullptr) {
        return fail(windows_error("CreateJobObject"));
    }
    std::wstring block;  // empty: the child inherits the parent's environment unchanged
    if (!environment.empty() && !environment_block(environment, block)) {
        return fail(windows_error("GetEnvironmentStringsW"));
    }
    PROCESS_INFORMATION info{};
    std::string reason;
    if (!create_suspended(line, cwd, pipes, block, info, &reason)) {
        return fail("cannot start " + argv.front() + ": " + reason);
    }
    pipes.close_child_ends();
    // Assigned while suspended, so every descendant is born inside the job.
    if (!AssignProcessToJobObject(job, info.hProcess)) {
        reason = windows_error("AssignProcessToJobObject");
        TerminateProcess(info.hProcess, 1);
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        return fail(reason);
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    Spawned child;
    child.in = pipes.parent_in;
    child.out = pipes.parent_out;
    child.err = pipes.parent_err;
    child.process = info.hProcess;
    child.job = job;
    return child;
}

std::size_t read_some(Pipe pipe, char* buffer, std::size_t size) {
    const DWORD request = static_cast<DWORD>(std::min<std::size_t>(size, std::size_t{1} << 20));
    while (true) {
        DWORD got = 0;
        if (!ReadFile(pipe, buffer, request, &got, nullptr)) {
            return 0;  // ERROR_BROKEN_PIPE: every write end is closed
        }
        if (got > 0) {
            return got;
        }
    }
}

bool write_all(Pipe pipe, std::string_view bytes) {
    if (pipe == nullptr) {
        return false;
    }
    while (!bytes.empty()) {
        const DWORD chunk =
            static_cast<DWORD>(std::min<std::size_t>(bytes.size(), std::size_t{1} << 20));
        DWORD written = 0;
        if (!WriteFile(pipe, bytes.data(), chunk, &written, nullptr) || written == 0) {
            return false;
        }
        bytes.remove_prefix(written);
    }
    return true;
}

void close_pipe(Pipe& pipe) {
    close_handle(pipe);
}

std::optional<int> wait_exit(Spawned& child, std::chrono::milliseconds timeout) {
    const long long count = std::clamp<long long>(timeout.count(), 0, 0x7FFFFFFF);
    if (WaitForSingleObject(child.process, static_cast<DWORD>(count)) != WAIT_OBJECT_0) {
        return std::nullopt;
    }
    DWORD code = 0;
    if (!GetExitCodeProcess(child.process, &code)) {
        return -1;
    }
    return static_cast<int>(code);
}

void kill_tree(Spawned& child) {
    if (child.job != nullptr) {
        TerminateJobObject(child.job, 1);
    }
    if (child.process != nullptr) {
        WaitForSingleObject(child.process, 5000);
    }
}

void release(Spawned& child) {
    close_handle(child.process);
    close_handle(child.job);  // KILL_ON_JOB_CLOSE ends any process still in it
}

#else

namespace {

// A child that stops reading its stdin must not kill the harness with SIGPIPE;
// the children themselves get the default action back (POSIX_SPAWN_SETSIGDEF).
void ignore_sigpipe() {
    static std::once_flag once;
    std::call_once(once, [] { std::signal(SIGPIPE, SIG_IGN); });
}

bool make_pipe(int (&fds)[2]) {
#ifdef __linux__
    return pipe2(fds, O_CLOEXEC) == 0;
#else
    if (pipe(fds) != 0) {
        return false;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
#endif
}

void close_fd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

// `environ` without the variables `overrides` names, then the overrides as NAME=value
// (POSIX names are case sensitive). Empty without overrides: the child gets `environ` itself.
std::vector<std::string> merged_environment(const Environment& overrides) {
    std::vector<std::string> merged;
    if (overrides.empty()) {
        return merged;
    }
    for (char* const* entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
        const std::string_view text(*entry);
        const std::string_view name = text.substr(0, text.find('='));
        const bool replaced = std::any_of(overrides.begin(), overrides.end(),
                                          [name](const auto& item) { return item.first == name; });
        if (!replaced) {
            merged.emplace_back(text);
        }
    }
    for (const auto& [name, value] : overrides) {
        merged.push_back(name + "=" + value);
    }
    return merged;
}

}  // namespace

std::optional<Spawned> spawn(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                             std::string* error, const Environment& environment) {
    if (const std::optional<std::string> problem = environment_problem(environment)) {
        if (error != nullptr) {
            *error = *problem;
        }
        return std::nullopt;
    }
    ignore_sigpipe();
    int in_fds[2] = {-1, -1};
    int out_fds[2] = {-1, -1};
    int err_fds[2] = {-1, -1};
    const auto fail = [&](std::string reason) -> std::optional<Spawned> {
        for (int* fd : {&in_fds[0], &in_fds[1], &out_fds[0], &out_fds[1], &err_fds[0], &err_fds[1]}) {
            close_fd(*fd);
        }
        if (error != nullptr) {
            *error = std::move(reason);
        }
        return std::nullopt;
    };
    if (argv.empty()) {
        return fail("empty argv");
    }
    if (!make_pipe(in_fds) || !make_pipe(out_fds) || !make_pipe(err_fds)) {
        return fail(std::string("pipe failed: ") + std::strerror(errno));
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in_fds[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out_fds[1], 1);
    posix_spawn_file_actions_adddup2(&actions, err_fds[1], 2);
    if (!cwd.empty()) {
        posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    sigset_t mask;
    sigemptyset(&mask);
    posix_spawnattr_setsigmask(&attributes, &mask);
    posix_spawnattr_setpgroup(&attributes, 0);  // its own group: kill(-pid) ends the tree
    posix_spawnattr_setflags(&attributes, static_cast<short>(POSIX_SPAWN_SETPGROUP |
                                                             POSIX_SPAWN_SETSIGDEF |
                                                             POSIX_SPAWN_SETSIGMASK));
    std::vector<char*> pointers;
    for (const std::string& argument : argv) {
        pointers.push_back(const_cast<char*>(argument.c_str()));
    }
    pointers.push_back(nullptr);
    // The parent's environment plus the overrides; without overrides `environ` itself.
    const std::vector<std::string> own = merged_environment(environment);
    std::vector<char*> variables;
    for (const std::string& variable : own) {
        variables.push_back(const_cast<char*>(variable.c_str()));
    }
    variables.push_back(nullptr);
    char* const* const child_environment = environment.empty() ? environ : variables.data();
    pid_t pid = -1;
    const int status = posix_spawnp(&pid, pointers.front(), &actions, &attributes,
                                    pointers.data(), child_environment);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (status != 0) {
        return fail("cannot start " + argv.front() + ": " + std::strerror(status));
    }
    close_fd(in_fds[0]);
    close_fd(out_fds[1]);
    close_fd(err_fds[1]);
    Spawned child;
    child.in = in_fds[1];
    child.out = out_fds[0];
    child.err = err_fds[0];
    child.pid = pid;
    return child;
}

std::size_t read_some(Pipe pipe, char* buffer, std::size_t size) {
    while (true) {
        const ssize_t got = ::read(pipe, buffer, size);
        if (got > 0) {
            return static_cast<std::size_t>(got);
        }
        if (got == 0 || errno != EINTR) {
            return 0;
        }
    }
}

bool write_all(Pipe pipe, std::string_view bytes) {
    if (pipe < 0) {
        return false;
    }
    while (!bytes.empty()) {
        const ssize_t written = ::write(pipe, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            return false;  // EPIPE: the child closed its stdin
        }
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
    return true;
}

void close_pipe(Pipe& pipe) {
    close_fd(pipe);
}

std::optional<int> wait_exit(Spawned& child, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        siginfo_t info{};
        // WNOWAIT leaves the child a zombie, so its process group id stays
        // reserved until release() reaps it and kill_tree can still use it.
        const int status =
            waitid(P_PID, static_cast<id_t>(child.pid), &info, WEXITED | WNOHANG | WNOWAIT);
        if (status == 0 && info.si_pid == child.pid) {
            return info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
        }
        if (status != 0 && errno != EINTR) {
            return -1;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return std::nullopt;
        }
        const std::chrono::steady_clock::duration step = std::chrono::milliseconds(5);
        std::this_thread::sleep_for(std::min<std::chrono::steady_clock::duration>(deadline - now, step));
    }
}

void kill_tree(Spawned& child) {
    if (child.pid > 0 && !child.reaped) {
        ::kill(-child.pid, SIGKILL);
    }
}

void release(Spawned& child) {
    if (child.pid <= 0 || child.reaped) {
        return;
    }
    int status = 0;
    while (waitpid(child.pid, &status, 0) < 0 && errno == EINTR) {
    }
    child.reaped = true;
}

#endif

}  // namespace azri::ai::os
