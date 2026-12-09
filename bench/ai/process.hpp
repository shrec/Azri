#pragma once

// Process runner of the AI benchmark harness (Docs/plans/2026-12-07-azri-p3.md,
// "Module interfaces"). Every child starts from an argv vector, never through a
// shell; argv[0] is an executable path (made absolute when it contains a
// directory separator, so it never depends on the child's cwd). A timeout or
// kill() ends the whole process tree: a Job object on Windows, the child's own
// process group on POSIX.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace azri::ai {

// Variables (name, value) set in one child only, on top of the parent's environment: an
// override replaces a variable of the same name (case-insensitively on Windows). The
// parent's own environment is never changed. Empty: the child inherits it unchanged.
using Environment = std::vector<std::pair<std::string, std::string>>;

struct ProcessResult {
    int exit_code = -1;  // -1 when the child could not start or was killed on timeout
    std::string out;
    std::string err;  // on a start failure: the reason
    bool timed_out = false;
    double seconds = 0;
};

// Runs argv in `cwd` (the current directory when empty), writes `stdin_text` to
// its stdin and closes it, and drains stdout and stderr concurrently. Each
// captured stream keeps at most its first 64 MiB; the rest is read and dropped.
ProcessResult run_process(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                          std::string_view stdin_text, std::chrono::milliseconds timeout,
                          const Environment& environment = {});

class Child {  // long-lived child with line-oriented stdout (stream-json)
public:
    static std::optional<Child> start(const std::vector<std::string>& argv,
                                      const std::filesystem::path& cwd, std::string* error,
                                      const Environment& environment = {});

    Child(Child&& other) noexcept;
    Child& operator=(Child&& other) noexcept;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child();  // kills when still running

    bool write(std::string_view bytes);  // to stdin
    void close_stdin();
    // One stdout line without its LF; nullopt on timeout or at EOF (see eof()).
    // A last line without a final LF is delivered as a line at EOF.
    std::optional<std::string> read_line(std::chrono::milliseconds timeout);
    bool eof() const;
    // The last `max_bytes` of stderr (at most the last 64 KiB are kept).
    std::string stderr_tail(std::size_t max_bytes) const;
    int wait(std::chrono::milliseconds timeout);  // exit code; -1 after killing the tree
    void kill();                                  // kills the whole tree

private:
    struct State;
    explicit Child(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

// UTF-8 text of a path, and a path from UTF-8 text, on every platform.
std::string path_utf8(const std::filesystem::path& path);
std::filesystem::path utf8_path(std::string_view text);

}  // namespace azri::ai
