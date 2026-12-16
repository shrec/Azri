// STD-3 (reference §4.6): run_process, the one built-in that starts another program. It is
// a host built-in like the io.fs ones (Machine::host_builtin hands it to stdlib_builtin,
// which hands it here), outside the fused loop. No shell is involved: POSIX starts the
// program with posix_spawnp, Windows with CreateProcessW after its own PATH search. Both
// feed the input and read stdout and stderr at once (POSIX: poll over a non-blocking input
// end; Windows: a writer and a reader thread beside the calling one), so a child that fills
// both streams before it reads its input never deadlocks. The child inherits only its three
// pipe ends: every descriptor made here is close-on-exec, glibc 2.34 and later close the
// others at spawn (on another POSIX libc a descriptor the host opened without close-on-exec
// stays open in the child), Windows passes an explicit handle list.

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/ir.hpp"
#include "azri/vm.hpp"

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

#include <exception>
#include <filesystem>
#include <limits>
#include <system_error>
#include <thread>
#else
#include <csignal>
#include <ctime>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace azri::vm_detail {

namespace {

constexpr std::size_t kChunk = 65536;  // bytes per read, and at most per write

// How a child ended and what it wrote, before it becomes a ProcessResult.
struct Outcome {
    std::optional<std::int64_t> exit_code;
    std::optional<std::int64_t> signal_number;
    std::string out;
    std::string err;
};

bool holds_nul(std::string_view text) {
    return text.find('\0') != std::string_view::npos;
}

Value optional_int(const std::optional<std::int64_t>& value) {
    if (!value) {
        return make_aggregate(ir::kNoneTag, {});
    }
    return make_single(ir::kSomeTag, make_signed(ir::Num::int64, *value));
}

// Ok(ProcessResult), its fields in the order of process_result_fields (typecheck.cpp).
Value process_result(Outcome outcome) {
    std::vector<Value> fields;
    fields.reserve(4);
    fields.push_back(optional_int(outcome.exit_code));
    fields.push_back(optional_int(outcome.signal_number));
    fields.push_back(make_string(std::move(outcome.out)));
    fields.push_back(make_string(std::move(outcome.err)));
    return make_single(ir::kOkTag, make_aggregate(0, std::move(fields)));
}

#ifndef _WIN32

// One file descriptor, closed with its owner.
class Descriptor {
public:
    Descriptor() = default;
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() { reset(); }

    int get() const { return fd_; }
    bool open() const { return fd_ >= 0; }
    void adopt(int fd) {
        reset();
        fd_ = fd;
    }
    void reset() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
};

// `fd` moved to a close-on-exec descriptor of 3 or above (`fd` closed), when it is 0, 1 or
// 2: the child's dup2 onto 0, 1 and 2 then always makes a new descriptor, and that clears
// close-on-exec on it alone.
int above_standard(int fd) {
    if (fd < 0 || fd > 2) {
        return fd;
    }
    const int moved = ::fcntl(fd, F_DUPFD_CLOEXEC, 3);
    ::close(fd);
    return moved;
}

// A pipe whose two ends are close-on-exec (atomically on Linux), at descriptor 3 or above.
bool make_pipe(Descriptor& read_end, Descriptor& write_end) {
    std::array<int, 2> ends{-1, -1};
#ifdef __linux__
    if (::pipe2(ends.data(), O_CLOEXEC) != 0) {
        return false;
    }
#else
    if (::pipe(ends.data()) != 0) {
        return false;
    }
    for (const int end : ends) {
        ::fcntl(end, F_SETFD, FD_CLOEXEC);
    }
#endif
    read_end.adopt(above_standard(ends[0]));
    write_end.adopt(above_standard(ends[1]));
    return read_end.open() && write_end.open();
}

// SIGPIPE blocked in this thread while it feeds a child, so a child that stops reading makes
// write fail with EPIPE instead of ending azri. A SIGPIPE raised meanwhile is taken off
// before the old mask returns, unless one was pending already.
class PipeSignalBlock {
public:
    PipeSignalBlock() {
        sigemptyset(&pipe_);
        sigaddset(&pipe_, SIGPIPE);
        was_pending_ = pending();
        pthread_sigmask(SIG_BLOCK, &pipe_, &old_);
    }
    PipeSignalBlock(const PipeSignalBlock&) = delete;
    PipeSignalBlock& operator=(const PipeSignalBlock&) = delete;
    ~PipeSignalBlock() {
        if (!was_pending_ && pending()) {
            const timespec zero{};
            while (sigtimedwait(&pipe_, nullptr, &zero) < 0 && errno == EINTR) {
            }
        }
        pthread_sigmask(SIG_SETMASK, &old_, nullptr);
    }

private:
    static bool pending() {
        sigset_t set;
        sigemptyset(&set);
        return sigpending(&set) == 0 && sigismember(&set, SIGPIPE) == 1;
    }

    sigset_t pipe_{};
    sigset_t old_{};
    bool was_pending_ = false;
};

// posix_spawnp of `program` with `args`, the descriptors `ends` as its 0, 1 and 2, an empty
// signal mask and SIGPIPE's default action. Its error number, 0 once the child runs.
int spawn_child(const std::string& program, const std::vector<std::string>& args,
                const std::array<int, 3>& ends, pid_t& pid) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const std::string& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    if (const int error = posix_spawn_file_actions_init(&actions); error != 0) {
        return error;
    }
    posix_spawnattr_t attributes;
    if (const int error = posix_spawnattr_init(&attributes); error != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return error;
    }
    int error = 0;
    for (int target = 0; target < 3 && error == 0; ++target) {
        error = posix_spawn_file_actions_adddup2(&actions, ends[static_cast<std::size_t>(target)],
                                                 target);
    }
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    if (error == 0) {
        error = posix_spawn_file_actions_addclosefrom_np(&actions, 3);  // every other one
    }
#endif
    sigset_t empty;
    sigemptyset(&empty);
    sigset_t pipe_signal;
    sigemptyset(&pipe_signal);
    sigaddset(&pipe_signal, SIGPIPE);
    if (error == 0) {
        error = posix_spawnattr_setsigmask(&attributes, &empty);
    }
    if (error == 0) {
        error = posix_spawnattr_setsigdefault(&attributes, &pipe_signal);
    }
    if (error == 0) {
        error = posix_spawnattr_setflags(
            &attributes, static_cast<short>(POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF));
    }
    if (error == 0) {
        error = posix_spawnp(&pid, program.c_str(), &actions, &attributes, argv.data(), environ);
    }
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

// The parent's ends of the three pipes.
struct Ends {
    Descriptor in;
    Descriptor out;
    Descriptor err;
};

// Feeds the rest of `input` to `in`, as much as the pipe takes now. A child that closed its
// input (EPIPE), or any other write failure, ends the feeding: no failure of the run.
void feed(Descriptor& in, const std::string& input, std::size_t& written) {
    const std::size_t left = std::min(input.size() - written, kChunk);
    const ssize_t count = ::write(in.get(), input.data() + written, left);
    if (count > 0) {
        written += static_cast<std::size_t>(count);
    } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return;
    } else {
        written = input.size();
    }
    if (written == input.size()) {
        in.reset();  // the end of the child's input
    }
}

// Appends what `from` holds to `sink`, closing it at its end. False when reading fails.
bool drain(Descriptor& from, std::string& sink, std::array<char, kChunk>& buffer) {
    const ssize_t count = ::read(from.get(), buffer.data(), buffer.size());
    if (count > 0) {
        sink.append(buffer.data(), static_cast<std::size_t>(count));
        return true;
    }
    if (count < 0 && (errno == EINTR || errno == EAGAIN)) {
        return true;
    }
    from.reset();
    return count == 0;
}

// Feeds `input` and reads stdout and stderr to their ends, all three at once through poll.
bool pump(Ends& ends, const std::string& input, Outcome& outcome) {
    std::size_t written = 0;
    if (input.empty()) {
        ends.in.reset();
    } else {
        const int flags = ::fcntl(ends.in.get(), F_GETFL);
        if (flags < 0 || ::fcntl(ends.in.get(), F_SETFL, flags | O_NONBLOCK) < 0) {
            return false;
        }
    }
    std::array<char, kChunk> buffer{};
    while (ends.in.open() || ends.out.open() || ends.err.open()) {
        std::array<pollfd, 3> watched{};  // a closed end is -1, which poll skips
        watched[0].fd = ends.in.get();
        watched[0].events = POLLOUT;
        watched[1].fd = ends.out.get();
        watched[1].events = POLLIN;
        watched[2].fd = ends.err.get();
        watched[2].events = POLLIN;
        if (::poll(watched.data(), watched.size(), -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (watched[0].revents != 0) {
            feed(ends.in, input, written);
        }
        if (watched[1].revents != 0 && !drain(ends.out, outcome.out, buffer)) {
            return false;
        }
        if (watched[2].revents != 0 && !drain(ends.err, outcome.err, buffer)) {
            return false;
        }
    }
    return true;
}

// Waits for `pid` and records how it ended: an exit code, or the signal that ended it.
bool reap(pid_t pid, Outcome& outcome) {
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    if (WIFEXITED(status)) {
        outcome.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        outcome.signal_number = WTERMSIG(status);
    }
    return true;
}

// Runs the child to its end. False with the IoError tag in `failure` when it did not start
// (ENOENT or ENOTDIR: NotFound) or could not be followed (Other; it is killed and reaped).
bool run_child(const std::string& program, const std::vector<std::string>& args,
               const std::string& input, Outcome& outcome, std::uint32_t& failure) {
    failure = ir::kIoOtherTag;
    Ends ends;
    Descriptor child_in;
    Descriptor child_out;
    Descriptor child_err;
    if (!make_pipe(child_in, ends.in) || !make_pipe(ends.out, child_out) ||
        !make_pipe(ends.err, child_err)) {
        return false;
    }
    pid_t pid = 0;
    const int error = spawn_child(program, args, {child_in.get(), child_out.get(), child_err.get()},
                                  pid);
    child_in.reset();
    child_out.reset();
    child_err.reset();
    if (error != 0) {
        if (error == ENOENT || error == ENOTDIR) {
            failure = ir::kIoNotFoundTag;
        }
        return false;
    }
    const PipeSignalBlock block;
    bool exchanged = false;
    try {
        exchanged = pump(ends, input, outcome);
    } catch (const std::exception&) {
        exchanged = false;  // its output did not fit in memory: ended and reaped, as on Windows
    }
    if (!exchanged) {
        ::kill(pid, SIGKILL);
    }
    ends.in.reset();
    ends.out.reset();
    ends.err.reset();
    const bool reaped = reap(pid, outcome);
    return exchanged && reaped;
}

#else  // _WIN32

namespace fs = std::filesystem;

void close_handle(HANDLE& handle) {
    if (handle != nullptr) {
        CloseHandle(handle);
        handle = nullptr;
    }
}

// The UTF-16 of the UTF-8 `text`; nullopt when it is no UTF-8 or too long.
std::optional<std::wstring> widen(std::string_view text) {
    if (text.empty()) {
        return std::wstring();
    }
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::nullopt;
    }
    const int size = static_cast<int>(text.size());
    const int length =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (length <= 0) {
        return std::nullopt;
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(),
                            length) != length) {
        return std::nullopt;
    }
    return wide;
}

// `argument` as the MSVCRT command-line parser reads it back: bare when it is not empty and
// holds no space, tab, newline, vertical tab or quote; else in quotes, every quote escaped,
// and the backslashes before a quote or the closing quote doubled (others stay literal).
std::string quote_argument(std::string_view argument) {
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
        quoted.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        quoted += c;
        backslashes = 0;
    }
    quoted.append(backslashes * 2, '\\');
    quoted += '"';
    return quoted;
}

// The command line: the program as given, in quotes (MSVCRT reads argv[0] up to the next
// quote, without escapes, so it may hold no quote), then each argument quoted.
std::string command_line(const std::string& program, const std::vector<std::string>& args) {
    std::string line = "\"" + program + "\"";
    for (const std::string& arg : args) {
        line += ' ';
        line += quote_argument(arg);
    }
    return line;
}

// A file CreateProcessW would hand to cmd.exe, a shell, so never run: a `.bat` or `.cmd`
// file. Windows drops the trailing dots and spaces of a name, so `x.bat.` and `x.bat ` open
// x.bat and count as it; a name holding `:` (a file stream, `x.bat::$DATA`) is refused too.
bool is_batch(const fs::path& file) {
    std::wstring name = file.filename().wstring();
    if (name.find(L':') != std::wstring::npos) {
        return true;
    }
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) {
        name.pop_back();
    }
    if (name.size() < 4) {
        return false;
    }
    std::wstring extension = name.substr(name.size() - 4);
    for (wchar_t& c : extension) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return extension == L".bat" || extension == L".cmd";
}

// The directories of PATH in order; an entry may be in quotes.
std::vector<std::wstring> path_directories() {
    std::vector<std::wstring> out;
    const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (size == 0) {
        return out;
    }
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"PATH", value.data(), size);
    if (length == 0 || length >= size) {
        return out;
    }
    value.resize(length);
    std::size_t start = 0;
    while (start <= value.size()) {
        const std::size_t end = std::min(value.find(L';', start), value.size());
        std::wstring entry = value.substr(start, end - start);
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"') {
            entry = entry.substr(1, entry.size() - 2);
        }
        if (!entry.empty()) {
            out.push_back(std::move(entry));
        }
        start = end + 1;
    }
    return out;
}

// The file `program` names: itself when it holds a path separator (or a drive), else the
// first PATH directory holding it; as written when it has an extension, else with `.exe`
// added, as CreateProcessW's own search does, so an extensionless file beside a tool (a
// shell script) never shadows the .exe. The current directory is never searched. nullopt
// when there is none.
std::optional<fs::path> find_program(const std::wstring& program) {
    std::vector<fs::path> bases;
    if (program.find_first_of(L"/\\:") != std::wstring::npos) {
        bases.emplace_back(program);
    } else {
        for (const std::wstring& directory : path_directories()) {
            bases.push_back(fs::path(directory) / program);
        }
    }
    for (const fs::path& base : bases) {
        const fs::path candidate = base.has_extension() ? base : fs::path(base).concat(L".exe");
        std::error_code ignored;
        if (fs::is_regular_file(candidate, ignored)) {
            return candidate;
        }
    }
    return std::nullopt;
}

// The six ends of the three pipes; only the child's are inheritable.
struct Pipes {
    HANDLE child_in = nullptr;
    HANDLE parent_in = nullptr;
    HANDLE parent_out = nullptr;
    HANDLE child_out = nullptr;
    HANDLE parent_err = nullptr;
    HANDLE child_err = nullptr;

    Pipes() = default;
    Pipes(const Pipes&) = delete;
    Pipes& operator=(const Pipes&) = delete;
    ~Pipes() {
        close_child_ends();
        close_handle(parent_in);
        close_handle(parent_out);
        close_handle(parent_err);
    }
    void close_child_ends() {
        close_handle(child_in);
        close_handle(child_out);
        close_handle(child_err);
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

// CreateProcessW of `file` with `line`, inheriting exactly the child's three pipe ends.
// The Windows error, 0 once the child runs.
DWORD create_child(const fs::path& file, std::wstring& line, Pipes& pipes,
                   PROCESS_INFORMATION& info) {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        return GetLastError();
    }
    std::array<HANDLE, 3> inherited{pipes.child_in, pipes.child_out, pipes.child_err};
    DWORD error = 0;
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited.data(), sizeof(HANDLE) * inherited.size(), nullptr,
                                   nullptr)) {
        error = GetLastError();
    } else {
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = pipes.child_in;
        startup.StartupInfo.hStdOutput = pipes.child_out;
        startup.StartupInfo.hStdError = pipes.child_err;
        startup.lpAttributeList = attributes;
        const std::wstring application = file.wstring();
        if (!CreateProcessW(application.c_str(), line.data(), nullptr, nullptr, TRUE,
                            EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo,
                            &info)) {
            error = GetLastError();
        }
    }
    DeleteProcThreadAttributeList(attributes);
    return error;
}

// Reads `pipe` to its end into `sink`. Any failure but the end sets `failed` and ends
// `process`, so that no other side waits for it.
void read_all(HANDLE pipe, HANDLE process, std::string& sink, bool& failed) {
    std::array<char, kChunk> buffer{};
    for (;;) {
        DWORD count = 0;
        if (ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) == 0) {
            if (GetLastError() != ERROR_BROKEN_PIPE) {
                failed = true;
                TerminateProcess(process, 1);
            }
            return;
        }
        try {
            sink.append(buffer.data(), count);
        } catch (const std::exception&) {
            failed = true;
            TerminateProcess(process, 1);
            return;
        }
    }
}

// Writes `input` to `pipe`, then closes it. A child that stops reading ends the writing.
void write_all(HANDLE& pipe, const std::string& input) {
    std::size_t written = 0;
    while (written < input.size()) {
        const auto chunk = static_cast<DWORD>(std::min(input.size() - written, kChunk));
        DWORD count = 0;
        if (WriteFile(pipe, input.data() + written, chunk, &count, nullptr) == 0) {
            break;
        }
        written += count;
    }
    close_handle(pipe);
}

// Feeds `input` on one thread and reads stderr on another while this one reads stdout.
bool pump(Pipes& pipes, HANDLE process, const std::string& input, Outcome& outcome) {
    bool out_failed = false;
    bool err_failed = false;
    bool started = true;
    std::thread writer;
    std::thread err_reader;
    try {
        writer = std::thread([&pipes, &input] { write_all(pipes.parent_in, input); });
        err_reader = std::thread([&pipes, process, &outcome, &err_failed] {
            read_all(pipes.parent_err, process, outcome.err, err_failed);
        });
    } catch (const std::system_error&) {
        started = false;
        TerminateProcess(process, 1);  // ends the writer, if it started
    }
    if (started) {
        read_all(pipes.parent_out, process, outcome.out, out_failed);
    }
    if (writer.joinable()) {
        writer.join();
    }
    if (err_reader.joinable()) {
        err_reader.join();
    }
    return started && !out_failed && !err_failed;
}

// Runs the child to its end. False with the IoError tag in `failure` when it did not start
// (no such file: NotFound) or could not be followed (Other; it is ended and waited for).
bool run_child(const std::string& program, const std::vector<std::string>& args,
               const std::string& input, Outcome& outcome, std::uint32_t& failure) {
    failure = ir::kIoOtherTag;
    const std::optional<std::wstring> name = widen(program);
    if (!name || program.find('"') != std::string::npos) {
        return false;
    }
    const std::optional<fs::path> file = find_program(*name);
    if (!file) {
        failure = ir::kIoNotFoundTag;
        return false;
    }
    std::optional<std::wstring> line = widen(command_line(program, args));
    if (is_batch(*file) || !line) {
        return false;
    }
    Pipes pipes;
    if (!make_pipe(pipes.child_in, pipes.parent_in, false) ||
        !make_pipe(pipes.parent_out, pipes.child_out, true) ||
        !make_pipe(pipes.parent_err, pipes.child_err, true)) {
        return false;
    }
    PROCESS_INFORMATION info{};
    const DWORD error = create_child(*file, *line, pipes, info);
    pipes.close_child_ends();
    if (error != 0) {
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            failure = ir::kIoNotFoundTag;
        }
        return false;
    }
    CloseHandle(info.hThread);
    const bool exchanged = pump(pipes, info.hProcess, input, outcome);
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    const bool ended = GetExitCodeProcess(info.hProcess, &code) != 0;
    CloseHandle(info.hProcess);
    if (!exchanged || !ended) {
        return false;
    }
    outcome.exit_code = static_cast<std::int64_t>(code);  // a DWORD: 0..4294967295
    return true;
}

#endif

}  // namespace

Value run_process(const std::string& program, const std::vector<std::string>& args,
                  const std::string& input) {
    // A NUL ends the name or argument the system sees, so the child would run with another
    // than the one given: refused before any system call, as vm_files.cpp refuses such a path.
    bool nul = holds_nul(program);
    for (const std::string& arg : args) {
        nul = nul || holds_nul(arg);
    }
    if (nul) {
        return io_error_result(ir::kIoOtherTag);
    }
    if (program.empty()) {
        return io_error_result(ir::kIoNotFoundTag);  // names no program, on every platform
    }
    Outcome outcome;
    std::uint32_t failure = ir::kIoOtherTag;
    if (!run_child(program, args, input, outcome, failure)) {
        return io_error_result(failure);
    }
    return process_result(std::move(outcome));
}

Value process_builtin(const Value& arguments) {
    const std::vector<Value>& packed = view(arguments).items();
    if (packed.size() != 3) {
        fault("run_process without its program, args and input");
    }
    const std::vector<Value>& list = view(packed[1]).items();
    std::vector<std::string> args;
    args.reserve(list.size());
    for (const Value& arg : list) {
        args.push_back(view(arg).text());
    }
    return run_process(view(packed[0]).text(), args, view(packed[2]).text());
}

}  // namespace azri::vm_detail
