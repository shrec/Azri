// Process runner (process.hpp) on top of the operating-system layer (process_os.hpp).

#include "process.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include "process_os.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t max_captured_bytes = std::size_t{64} << 20;
constexpr std::size_t max_stderr_tail = std::size_t{64} << 10;
constexpr std::size_t read_chunk = std::size_t{64} << 10;

// argv[0] with a directory part becomes absolute against the parent's cwd, so
// Windows (which resolves it before the chdir) and POSIX (after it) agree.
std::vector<std::string> prepare_argv(std::vector<std::string> argv) {
    if (!argv.empty() && argv.front().find_first_of("/\\") != std::string::npos) {
        std::error_code ignored;
        fs::path absolute = fs::absolute(utf8_path(argv.front()), ignored);
        if (!absolute.empty()) {
            absolute.make_preferred();
            argv.front() = path_utf8(absolute);
        }
    }
    return argv;
}

// Reads `pipe` to its end, keeping at most max_captured_bytes in `sink`.
void drain(os::Pipe pipe, std::string& sink) {
    std::vector<char> buffer(read_chunk);
    while (true) {
        const std::size_t got = os::read_some(pipe, buffer.data(), buffer.size());
        if (got == 0) {
            return;
        }
        const std::size_t room = max_captured_bytes - std::min(max_captured_bytes, sink.size());
        sink.append(buffer.data(), std::min(got, room));
    }
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

std::string path_utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

fs::path utf8_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

ProcessResult run_process(const std::vector<std::string>& argv, const fs::path& cwd,
                          std::string_view stdin_text, std::chrono::milliseconds timeout,
                          const Environment& environment) {
    const auto start = std::chrono::steady_clock::now();
    ProcessResult result;
    std::string error;
    std::optional<os::Spawned> spawned = os::spawn(prepare_argv(argv), cwd, &error, environment);
    if (!spawned) {
        result.err = error;
        result.seconds = seconds_since(start);
        return result;
    }
    os::Spawned& child = *spawned;
    // Both output pipes drain concurrently with the stdin writer, so a child
    // that floods stdout and stderr, or reads stdin late, never deadlocks.
    std::thread out_reader([&child, &result] { drain(child.out, result.out); });
    std::thread err_reader([&child, &result] { drain(child.err, result.err); });
    std::thread writer([&child, stdin_text] {
        os::write_all(child.in, stdin_text);
        os::close_pipe(child.in);
    });
    const std::optional<int> code = os::wait_exit(child, timeout);
    // On a timeout this kills the tree; after an exit it ends leftover
    // descendants, which would otherwise keep the pipes open.
    os::kill_tree(child);
    writer.join();
    out_reader.join();
    err_reader.join();
    os::close_pipe(child.out);
    os::close_pipe(child.err);
    os::release(child);
    result.timed_out = !code.has_value();
    result.exit_code = code.value_or(-1);
    result.seconds = seconds_since(start);
    return result;
}

struct Child::State {
    os::Spawned process;
    mutable std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::string> lines;  // complete stdout lines not read yet
    std::string partial;            // stdout bytes after the last LF
    bool out_done = false;
    std::string err_tail;
    std::thread out_reader;
    std::thread err_reader;
    bool finished = false;  // threads joined and process released (caller thread only)
    int exit_code = -1;

    void read_out();
    void read_err();
    void finish();
};

void Child::State::read_out() {
    std::vector<char> buffer(read_chunk);
    while (true) {
        const std::size_t got = os::read_some(process.out, buffer.data(), buffer.size());
        const std::lock_guard<std::mutex> lock(mutex);
        if (got == 0) {
            if (!partial.empty()) {
                lines.push_back(std::move(partial));
                partial.clear();
            }
            out_done = true;
            ready.notify_all();
            return;
        }
        const std::size_t scanned = partial.size();
        partial.append(buffer.data(), got);
        std::size_t begin = 0;
        for (std::size_t end = partial.find('\n', scanned); end != std::string::npos;
             end = partial.find('\n', begin)) {
            lines.emplace_back(partial, begin, end - begin);
            begin = end + 1;
        }
        partial.erase(0, begin);
        ready.notify_all();
    }
}

void Child::State::read_err() {
    std::vector<char> buffer(read_chunk);
    while (true) {
        const std::size_t got = os::read_some(process.err, buffer.data(), buffer.size());
        if (got == 0) {
            return;
        }
        const std::lock_guard<std::mutex> lock(mutex);
        err_tail.append(buffer.data(), got);
        if (err_tail.size() > max_stderr_tail) {
            err_tail.erase(0, err_tail.size() - max_stderr_tail);
        }
    }
}

// Closes stdin, kills what is left of the tree, joins the readers and frees
// the process. Lines already read stay available to read_line.
void Child::State::finish() {
    if (finished) {
        return;
    }
    os::close_pipe(process.in);
    os::kill_tree(process);
    if (out_reader.joinable()) {
        out_reader.join();
    }
    if (err_reader.joinable()) {
        err_reader.join();
    }
    os::close_pipe(process.out);
    os::close_pipe(process.err);
    os::release(process);
    finished = true;
}

std::optional<Child> Child::start(const std::vector<std::string>& argv, const fs::path& cwd,
                                  std::string* error, const Environment& environment) {
    std::string reason;
    std::optional<os::Spawned> spawned =
        os::spawn(prepare_argv(argv), cwd, &reason, environment);
    if (!spawned) {
        if (error != nullptr) {
            *error = reason;
        }
        return std::nullopt;
    }
    auto state = std::make_unique<State>();
    state->process = *spawned;
    State* raw = state.get();
    state->out_reader = std::thread([raw] { raw->read_out(); });
    state->err_reader = std::thread([raw] { raw->read_err(); });
    return Child(std::move(state));
}

Child::Child(std::unique_ptr<State> state) : state_(std::move(state)) {}

Child::Child(Child&& other) noexcept = default;

Child& Child::operator=(Child&& other) noexcept {
    if (this != &other) {
        kill();
        state_ = std::move(other.state_);
    }
    return *this;
}

Child::~Child() {
    kill();
}

bool Child::write(std::string_view bytes) {
    return state_ != nullptr && !state_->finished && os::write_all(state_->process.in, bytes);
}

void Child::close_stdin() {
    if (state_ != nullptr) {
        os::close_pipe(state_->process.in);
    }
}

std::optional<std::string> Child::read_line(std::chrono::milliseconds timeout) {
    if (state_ == nullptr) {
        return std::nullopt;
    }
    State& state = *state_;
    std::unique_lock<std::mutex> lock(state.mutex);
    state.ready.wait_for(lock, timeout, [&state] { return !state.lines.empty() || state.out_done; });
    if (state.lines.empty()) {
        return std::nullopt;
    }
    std::string line = std::move(state.lines.front());
    state.lines.pop_front();
    return line;
}

bool Child::eof() const {
    if (state_ == nullptr) {
        return true;
    }
    const std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->out_done && state_->lines.empty();
}

std::string Child::stderr_tail(std::size_t max_bytes) const {
    if (state_ == nullptr) {
        return {};
    }
    const std::lock_guard<std::mutex> lock(state_->mutex);
    const std::string& tail = state_->err_tail;
    return tail.substr(tail.size() - std::min(max_bytes, tail.size()));
}

int Child::wait(std::chrono::milliseconds timeout) {
    if (state_ == nullptr) {
        return -1;
    }
    if (state_->finished) {
        return state_->exit_code;
    }
    const std::optional<int> code = os::wait_exit(state_->process, timeout);
    if (!code) {
        kill();
        return -1;
    }
    state_->exit_code = *code;
    state_->finish();
    return *code;
}

void Child::kill() {
    if (state_ == nullptr || state_->finished) {
        return;
    }
    state_->exit_code = -1;
    state_->finish();
}

}  // namespace azri::ai
