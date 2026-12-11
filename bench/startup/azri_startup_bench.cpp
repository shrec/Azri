// azri_startup_bench: the start-up benchmark of D12 (Docs/specs/2026-12-08-azri-modules-m1.md
// §7; the cache contract is Docs/reference/azri-toolchain.md §8.6). It generates,
// deterministically and in a scratch directory, a program of 10 modules and about
// 5,000 lines whose `entry main` returns at once, in AZRI and the same program in
// Python, and prints the median time of N runs of
//   azri run cold         `azri run main.azr` with no cache,
//   azri run warm         the same with the cache the cold run wrote,
//   azri run (partial, one private body edited)
//                         ahead of each run one private function body of one module is
//                         flipped between two texts of the same behaviour, so the run
//                         re-checks that module and lowers the program again,
//   python main.py warm   `python main.py` with its `__pycache__`,
// each from starting the command to its exit (the work of `main` is none).
//
// A warm or partial run counts only when it exits 0 and writes nothing to stderr; the
// warm row also needs the files under `.azri/cache` unchanged (bytes and time of
// writing) after every run, the partial row needs them changed, else the tool fails
// with the reason and prints no table.
//
//   azri_startup_bench [--runs N] [--work DIR] [--azri EXE] [--python EXE] [--keep]
//
// The generated AZRI is formatter output (AZ-E0007), each module is under 800 lines,
// each function has three statements, every `use` is named (AZ-E0210), and no
// program text holds a list type. Exit code 0 when the runs complete; 1 when a
// run of azri fails (a malformed generator is caught here); 2 on a usage error.

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "ai/process.hpp"

namespace {

namespace fs = std::filesystem;

constexpr std::size_t default_runs = 5;
constexpr std::size_t max_runs = 1000;
constexpr std::size_t functions_per_module = 70;
constexpr std::chrono::seconds run_timeout{120};

// Nine library modules, each using the one before it, and the root `Main` that
// uses the last: 10 modules in all.
const std::vector<std::string> library_names{"Alpha", "Bravo", "Charlie", "Delta", "Echo",
                                             "Foxtrot", "Golf", "Hotel", "India"};

// The module whose private function body the partial row flips; Echo is used by the
// modules after it, so a re-check of Echo alone is the cheapest edit the cache allows.
constexpr std::string_view edited_module = "Echo";

constexpr std::string_view usage =
    "usage: azri_startup_bench [--runs N] [--work DIR] [--azri EXE] [--python EXE] [--keep]\n";

struct Options {
    std::size_t runs = default_runs;
    fs::path work = fs::path(AZRI_SOURCE_DIR) / ".scratch" / "azri_startup";
    std::string azri = AZRI_STARTUP_AZRI;
    std::string python = AZRI_STARTUP_PYTHON;
    bool keep = false;
};

// The reason of a usage error, or nothing.
std::optional<std::string> parse_options(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view name = argv[i];
        if (name == "--keep") {
            options.keep = true;
            continue;
        }
        if (name != "--runs" && name != "--work" && name != "--azri" && name != "--python") {
            return "unknown argument '" + std::string(name) + "'";
        }
        if (i + 1 == argc) {
            return std::string(name) + " needs a value";
        }
        const std::string_view value = argv[++i];
        if (name == "--runs") {
            std::size_t runs = 0;
            const char* end = value.data() + value.size();
            const auto [stop, error] = std::from_chars(value.data(), end, runs);
            if (error != std::errc() || stop != end || runs == 0 || runs > max_runs) {
                return "--runs needs a number from 1 to " + std::to_string(max_runs);
            }
            options.runs = runs;
        } else if (name == "--work") {
            options.work = fs::path(std::string(value));
        } else if (name == "--azri") {
            options.azri = std::string(value);
        } else {
            options.python = std::string(value);
        }
    }
    return std::nullopt;
}

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

// Two letters name function `index` (below 676): aa, ab, ..., ba, ...
std::string letters(std::size_t index) {
    return std::string{static_cast<char>('a' + index / 26), static_cast<char>('a' + index % 26)};
}

std::string join(const std::vector<std::string>& items, const std::string& separator) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        out += (i == 0 ? "" : separator) + items[i];
    }
    return out;
}

// One `pub fn` of three statements, as `azri fmt` lays it out.
std::string azri_function(std::size_t index) {
    return "pub fn calc_" + letters(index) + "(amount: Int64) -> Int64\neffects: none\n{\n" +
           "    let scaled: Int64 = amount + " + std::to_string(index + 1) + "\n" +
           "    let shifted: Int64 = scaled * 2\n" + "    return shifted - " +
           std::to_string(index + 3) + "\n}\n";
}

// The private function of the edited module, and the `pub` function that calls it (an
// unused private function would draw a warning, and a warning writes no cache). The two
// variants of its body behave alike: the partial row flips between them.
std::string azri_private(std::size_t variant) {
    return std::string("fn tune(amount: Int64) -> Int64\neffects: none\n{\n    return amount") +
           (variant == 0 ? "" : " + 0") +
           "\n}\n\npub fn tuned(amount: Int64) -> Int64\neffects: none\n{\n"
           "    return tune(amount: amount)\n}\n";
}

// The library module `name`; `previous` (empty for the first) is the module it uses
// and names in `link`. The edited module also holds the private function in `variant`.
std::string azri_library(const std::string& name, const std::string& previous,
                         std::size_t variant) {
    std::string text = "module " + name + "\n\n";
    if (!previous.empty()) {
        text += "use " + previous + "\n\n";
    }
    std::vector<std::string> items;
    for (std::size_t i = 0; i < functions_per_module; ++i) {
        items.push_back(azri_function(i));
    }
    if (!previous.empty()) {
        items.push_back("pub fn link(amount: Int64) -> Int64\neffects: none\n{\n    return " +
                        previous + ".calc_aa(amount: amount)\n}\n");
    }
    if (name == edited_module) {
        items.push_back(azri_private(variant));
    }
    return text + join(items, "\n");
}

// The root: `linked` names the module it uses, and `main` calls it once (an unreached
// private function draws AZ-W0001, and a warning writes no cache) and returns at once.
std::string azri_root(const std::string& used) {
    return "module Main\n\nuse " + used +
           "\n\nfn linked(amount: Int64) -> Int64\neffects: none\n{\n    return " + used +
           ".link(amount: amount)\n}\n\nentry main() -> ExitCode\neffects: none\n{\n"
           "    let total: Int64 = linked(amount: 1)\n    return ExitCode.Success\n}\n";
}

std::string python_function(std::size_t index) {
    return "def calc_" + letters(index) + "(amount):\n    scaled = amount + " +
           std::to_string(index + 1) + "\n    shifted = scaled * 2\n    return shifted - " +
           std::to_string(index + 3) + "\n";
}

std::string python_library(const std::string& name, const std::string& previous) {
    std::string text;
    if (!previous.empty()) {
        text += "import " + lower(previous) + "\n\n\n";
    }
    std::vector<std::string> items;
    for (std::size_t i = 0; i < functions_per_module; ++i) {
        items.push_back(python_function(i));
    }
    if (!previous.empty()) {
        items.push_back("def link(amount):\n    return " + lower(previous) +
                        ".calc_aa(amount)\n");
    }
    if (name == edited_module) {
        items.push_back("def tune(amount):\n    return amount\n");
        items.push_back("def tuned(amount):\n    return tune(amount)\n");
    }
    return text + join(items, "\n\n");
}

std::string python_root(const std::string& used) {
    return "import " + lower(used) +
           "\n\n\ndef main():\n    linked(1)\n    return 0\n\n\ndef linked(amount):\n" +
           "    return " + lower(used) + ".link(amount)\n\n\nif __name__ == \"__main__\":\n" +
           "    main()\n";
}

std::size_t count_lines(const std::string& text) {
    return static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
}

bool write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    return static_cast<bool>(out);
}

struct Program {
    fs::path azri_dir;
    fs::path python_dir;
    std::size_t azri_lines = 0;
    std::size_t python_lines = 0;
};

// The module `library_names[index]` uses the one before it.
std::string previous_of(std::size_t index) {
    return index == 0 ? std::string() : library_names[index - 1];
}

// Writes the edited module of the AZRI program with its private body in `variant`
// (0 or 1); the partial row flips it ahead of each run. False when the write fails.
bool write_edited_module(const Program& program, std::size_t variant) {
    for (std::size_t i = 0; i < library_names.size(); ++i) {
        if (library_names[i] == edited_module) {
            return write_text(program.azri_dir / (lower(library_names[i]) + ".azr"),
                              azri_library(library_names[i], previous_of(i), variant));
        }
    }
    return false;
}

// Writes both programs under `work`; nothing when a file cannot be written.
std::optional<Program> generate(const fs::path& work) {
    Program program;
    program.azri_dir = work / "azri";
    program.python_dir = work / "python";
    std::error_code error;
    fs::remove_all(work, error);
    fs::create_directories(program.azri_dir, error);
    fs::create_directories(program.python_dir, error);
    if (error) {
        return std::nullopt;
    }
    bool ok = true;
    for (std::size_t i = 0; i < library_names.size(); ++i) {
        const std::string previous = previous_of(i);
        const std::string azri_text = azri_library(library_names[i], previous, 0);
        const std::string python_text = python_library(library_names[i], previous);
        const std::string stem = lower(library_names[i]);
        ok = write_text(program.azri_dir / (stem + ".azr"), azri_text) && ok;
        ok = write_text(program.python_dir / (stem + ".py"), python_text) && ok;
        program.azri_lines += count_lines(azri_text);
        program.python_lines += count_lines(python_text);
    }
    const std::string azri_main = azri_root(library_names.back());
    const std::string python_main = python_root(library_names.back());
    ok = write_text(program.azri_dir / "main.azr", azri_main) && ok;
    ok = write_text(program.python_dir / "main.py", python_main) && ok;
    program.azri_lines += count_lines(azri_main);
    program.python_lines += count_lines(python_main);
    if (!ok) {
        return std::nullopt;
    }
    return program;
}

// The seconds of one run of `argv` in `cwd`; nothing, with `reason`, when it fails: a
// timeout, a non-zero exit, anything on stdout or anything on stderr.
std::optional<double> time_run(const std::vector<std::string>& argv, const fs::path& cwd,
                               std::string& reason) {
    const azri::ai::ProcessResult result =
        azri::ai::run_process(argv, cwd, "", run_timeout);
    if (result.timed_out) {
        reason = "timed out";
    } else if (result.exit_code != 0) {
        reason = "exit code " + std::to_string(result.exit_code) + ": " + result.err;
    } else if (!result.out.empty()) {
        reason = "unexpected output: " + result.out;
    } else if (!result.err.empty()) {
        reason = "unexpected output on stderr: " + result.err;
    } else {
        return result.seconds;
    }
    return std::nullopt;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

void print_row(std::string_view label, const std::string& value) {
    std::string padded(label);
    padded.resize(std::max<std::size_t>(44, padded.size()), ' ');
    std::cout << padded << ' ' << value << '\n';
}

std::string seconds_text(double seconds) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.4f", seconds);
    return std::string(buffer) + " s";
}

// `runs` timed runs of `argv`; the directory `clear` (when not empty) is removed ahead
// of each (the cold azri run removes the cache). Nothing, with `reason`, when a run
// fails.
std::optional<double> measure(const std::vector<std::string>& argv, const fs::path& cwd,
                              std::size_t runs, const fs::path& clear, std::string& reason) {
    std::vector<double> times;
    for (std::size_t i = 0; i < runs; ++i) {
        if (!clear.empty()) {
            std::error_code ignored;
            fs::remove_all(clear, ignored);
        }
        const std::optional<double> seconds = time_run(argv, cwd, reason);
        if (!seconds) {
            return std::nullopt;
        }
        times.push_back(*seconds);
    }
    return median(times);
}

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Every file under the cache directory: its bytes and its time of writing. A run that
// rewrote a file with the very bytes it had (what a cold run does) still changes the
// time, so equal snapshots mean the run did not touch the cache.
struct FileState {
    std::string bytes;
    fs::file_time_type written;
    bool operator==(const FileState&) const = default;
};
using CacheState = std::map<std::string, FileState>;

CacheState snapshot(const fs::path& directory) {
    CacheState state;
    std::error_code error;
    for (fs::recursive_directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error)) {
        std::error_code status;
        if (!it->is_regular_file(status)) {
            continue;
        }
        const fs::file_time_type written = fs::last_write_time(it->path(), status);
        state[fs::relative(it->path(), directory).generic_string()] =
            FileState{read_text(it->path()), written};
    }
    return state;
}

// The warm row: `runs` runs against the cache the warm-up run left. Every run must
// exit 0 with nothing on stderr (time_run) and leave the cache exactly as it found
// it; otherwise the run was not warm and no number is given.
std::optional<double> measure_warm(const std::vector<std::string>& argv, const fs::path& cwd,
                                   std::size_t runs, const fs::path& cache,
                                   std::string& reason) {
    const CacheState before = snapshot(cache);
    if (before.empty()) {
        reason = "the cold and warm-up runs wrote no cache under " + cache.string();
        return std::nullopt;
    }
    std::vector<double> times;
    for (std::size_t i = 0; i < runs; ++i) {
        const std::optional<double> seconds = time_run(argv, cwd, reason);
        if (!seconds) {
            return std::nullopt;
        }
        if (snapshot(cache) != before) {
            reason = "run " + std::to_string(i + 1) + " changed the cache, so it was not warm";
            return std::nullopt;
        }
        times.push_back(*seconds);
    }
    return median(times);
}

// The partial row: ahead of each run one private function body of one module is
// flipped between two texts of the same behaviour, so the run checks that module
// again and lowers the program again. Every run must exit 0 with nothing on stderr
// and must change the cache (it writes the new one).
std::optional<double> measure_partial(const std::vector<std::string>& argv,
                                      const Program& program, std::size_t runs,
                                      const fs::path& cache, std::string& reason) {
    std::vector<double> times;
    for (std::size_t i = 0; i < runs; ++i) {
        // The cache holds variant 0 (generate) or the one the run before wrote.
        if (!write_edited_module(program, (i + 1) % 2)) {
            reason = "cannot write the edited module";
            return std::nullopt;
        }
        const CacheState before = snapshot(cache);
        const std::optional<double> seconds = time_run(argv, program.azri_dir, reason);
        if (!seconds) {
            return std::nullopt;
        }
        if (snapshot(cache) == before) {
            reason = "run " + std::to_string(i + 1) + " left the cache unchanged, so it re-checked nothing";
            return std::nullopt;
        }
        times.push_back(*seconds);
    }
    return median(times);
}

int fail(const std::string& what, const std::string& reason) {
    std::cerr << "azri_startup_bench: " << what << " failed: " << reason << '\n';
    return 1;
}

// The python row: the first run compiles the modules into `__pycache__` and is not timed.
std::string python_row(const Options& options, const Program& program) {
    if (options.python.empty()) {
        return "n/a (no python given)";
    }
    const std::vector<std::string> argv{options.python, "main.py"};
    std::string reason;
    if (!time_run(argv, program.python_dir, reason)) {
        return "n/a (" + reason + ")";
    }
    const std::optional<double> python = measure(argv, program.python_dir, options.runs, fs::path(), reason);
    return python ? seconds_text(*python) : "n/a (" + reason + ")";
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (const std::optional<std::string> reason = parse_options(argc, argv, options)) {
        std::cerr << "azri_startup_bench: " << *reason << '\n' << usage;
        return 2;
    }
    // The work directory is removed on every exit, a failure included, unless --keep.
    struct Cleanup {
        const Options& options;
        ~Cleanup() {
            if (!options.keep) {
                std::error_code ignored;
                fs::remove_all(options.work, ignored);
            }
        }
    } cleanup{options};
    const std::optional<Program> program = generate(options.work);
    if (!program) {
        std::cerr << "azri_startup_bench: cannot write the programs under " << options.work.string()
                  << '\n';
        return 1;
    }
    const std::vector<std::string> azri_argv{
        options.azri, "run", (fs::absolute(program->azri_dir) / "main.azr").string()};
    const fs::path cache = program->azri_dir / ".azri";
    std::string reason;
    const std::optional<double> cold =
        measure(azri_argv, program->azri_dir, options.runs, cache, reason);
    if (!cold) {
        return fail("azri run (cold)", reason);
    }
    // The last cold run wrote the cache; one more run, not timed, makes sure of it.
    if (!time_run(azri_argv, program->azri_dir, reason)) {
        return fail("azri run (warm-up)", reason);
    }
    const std::optional<double> warm =
        measure_warm(azri_argv, program->azri_dir, options.runs, cache, reason);
    if (!warm) {
        return fail("azri run (warm)", reason);
    }
    const std::optional<double> partial = measure_partial(azri_argv, *program, options.runs, cache, reason);
    if (!partial) {
        return fail("azri run (partial)", reason);
    }
    const std::string python_value = python_row(options, *program);
    std::cout << "azri start-up benchmark: 10 modules, " << program->azri_lines
              << " AZRI lines, " << program->python_lines << " Python lines, median of "
              << options.runs << " runs\n";
    print_row("azri run cold", seconds_text(*cold));
    print_row("azri run warm", seconds_text(*warm));
    print_row("azri run (partial, one private body edited)", seconds_text(*partial));
    print_row("python main.py warm", python_value);
    return 0;
}
