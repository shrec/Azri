#pragma once

// Internal operating-system layer of the process runner (process.cpp). Windows:
// CreateProcessW with MSVCRT argument quoting, three pipes and a Job object with
// JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE. POSIX: posix_spawnp into the child's own
// process group. No shell is involved on either side.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "process.hpp"  // Environment

namespace azri::ai::os {

#ifdef _WIN32
using Pipe = void*;  // HANDLE
inline const Pipe no_pipe = nullptr;
#else
using Pipe = int;
inline constexpr Pipe no_pipe = -1;
#endif

// One started child: the parent's ends of its three pipes and its process.
struct Spawned {
    Pipe in = no_pipe;   // write end of the child's stdin
    Pipe out = no_pipe;  // read end of the child's stdout
    Pipe err = no_pipe;  // read end of the child's stderr
#ifdef _WIN32
    void* process = nullptr;  // HANDLE
    void* job = nullptr;      // HANDLE of the Job object holding the whole tree
#else
    int pid = -1;  // also the process group id
    bool reaped = false;
#endif
};

// Starts argv[0] (an executable path, never a shell command line) with `argv`,
// in `cwd` (the parent's directory when empty). On failure returns nullopt and
// stores the reason in `error`. `environment` is set for this child only, on top of
// the parent's environment (an override replaces a variable of the same name:
// case-insensitively on Windows, exactly on POSIX); the parent's own environment is
// never changed, so runs in parallel threads do not see each other's variables.
std::optional<Spawned> spawn(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                             std::string* error, const Environment& environment = {});

// Blocks until bytes arrive; returns their count, or 0 at end of file or on error.
std::size_t read_some(Pipe pipe, char* buffer, std::size_t size);

// Writes every byte; false when the pipe is closed or broken.
bool write_all(Pipe pipe, std::string_view bytes);

// Closes the pipe once; later calls do nothing.
void close_pipe(Pipe& pipe);

// The exit code once the child has exited (the child is not reaped yet, so its
// process group stays valid), or nullopt when it still runs after `timeout`.
std::optional<int> wait_exit(Spawned& child, std::chrono::milliseconds timeout);

// Kills the child and every descendant; harmless after the child has exited.
void kill_tree(Spawned& child);

// Reaps the child and frees its process handles; call after wait_exit returned
// a code or after kill_tree. Pipes are closed separately with close_pipe.
void release(Spawned& child);

// MSVCRT quoting of one argument (CommandLineToArgvW reads it back unchanged).
// Exposed for the Windows command line only; UTF-8 in, UTF-8 out.
std::string quote_windows_argument(std::string_view argument);

}  // namespace azri::ai::os
