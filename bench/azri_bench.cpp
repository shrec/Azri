// azri_bench: the edit latency of the Workspace API on a synthetic project
// (Docs/plans/2026-12-07-azri-p2a.md, card P2a-07; method in
// Docs/measurements/2026-12-07-p2a.md; the module layout in
// Docs/measurements/2026-12-09-m1-4-edit-check.md).
//
// It writes `--files` files of 87 functions each (784 lines per file, 10,192
// lines for the default 13) into `.scratch/azri_bench` of the source tree through
// the same `create` edit a host uses, so every file is canonical and error-free.
// Then it performs `--edits` auto-committed `replace` edits of function items,
// round-robin over files and functions, and times only the `edit` call, which is
// edit + check + commit. Timing never changes the exit code: only an edit that is
// not committed does (exit 1). A usage error exits 2. The scratch directory is
// removed first and at the end.
//
// `--modules 1` (M1-4) makes the files one program: f01.azr declares every
// function `pub`, and every other file has `use F01` and calls the function of
// its own index there (786 lines per such file). An edit of f01.azr then passes
// the D6 gate over all the other files; an edit changes a body only, so the
// incremental check re-checks one module. The report adds the module check count.

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/workspace.hpp"

namespace {

namespace fs = std::filesystem;

constexpr int kFunctionsPerFile = 87;
constexpr int kMaxFiles = 99;
constexpr int kMaxEdits = 1000000;
constexpr double kTargetMs = 100.0;

struct Options {
    int files = 13;
    int edits = 200;
    bool modules = false;  // `--modules 1`: one program, f01.azr used by every other file
};

// A directory of the source tree's `.scratch/`, removed with its files.
class Scratch {
public:
    Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
        fs::create_directories(directory());
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
    }

    static fs::path directory() { return fs::path(AZRI_SOURCE_DIR "/.scratch/azri_bench"); }
};

bool parse_count(std::string_view text, int low, int high, int& out) {
    int value = 0;
    const char* end = text.data() + text.size();
    const auto [pointer, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || pointer != end || value < low || value > high) {
        return false;
    }
    out = value;
    return true;
}

std::optional<Options> parse_args(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc) {
            return std::nullopt;
        }
        const std::string_view flag = argv[i];
        const std::string_view value = argv[i + 1];
        int modules = 0;
        if (flag == "--files") {
            if (!parse_count(value, 1, kMaxFiles, options.files)) {
                return std::nullopt;
            }
        } else if (flag == "--edits") {
            if (!parse_count(value, 1, kMaxEdits, options.edits)) {
                return std::nullopt;
            }
        } else if (flag == "--modules") {
            if (!parse_count(value, 0, 1, modules)) {
                return std::nullopt;
            }
            options.modules = modules == 1;
        } else {
            return std::nullopt;
        }
    }
    return options;
}

std::string padded(int value, std::size_t width) {
    std::string digits = std::to_string(value);
    if (digits.size() < width) {
        digits.insert(0, width - digits.size(), '0');
    }
    return digits;
}

std::string file_name(int file) { return "f" + padded(file, 2) + ".azr"; }

std::string function_name(int index) { return "g" + padded(index, 3); }

// One `fn` item of file `file` in canonical layout; `constant` is the only part an
// edit changes, so every function is 8 lines whatever the edit. With modules,
// f01.azr's functions are `pub` and every other file's call F01's of their index.
std::string function_text(const Options& options, int file, int index, int constant) {
    const bool exported = options.modules && file == 1;
    const std::string operand =
        options.modules && file != 1 ? "F01." + function_name(index) + "(x: x)" : "x";
    return std::string(exported ? "pub " : "") + "fn " + function_name(index) +
           "(x: Int64) -> Int64\neffects: none\n{\n" + "    let a: Int64 = " + operand + " + " +
           std::to_string(constant) + "\n" +
           "    let b: Int64 = a * 2\n    let c: Int64 = b - x\n    return c + a\n}";
}

// `module F01` (the stem capitalized), a blank line, with modules `use F01` and a
// blank line in every other file, then the functions separated by one blank
// line; the file ends in exactly one LF.
std::string file_text(const Options& options, int file) {
    std::string text = "module F" + padded(file, 2) + "\n";
    if (options.modules && file != 1) {
        text += "\nuse F01\n";
    }
    for (int index = 1; index <= kFunctionsPerFile; ++index) {
        text += "\n" + function_text(options, file, index, index) + "\n";
    }
    return text;
}

std::size_t count_lines(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return static_cast<std::size_t>(
        std::count(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>(), '\n'));
}

bool committed(const azri::Reply& reply) {
    return reply.ok && reply.text.starts_with("committed r");
}

// Creates every file through the Workspace and returns the line count on disk, or
// nothing after printing the refusal of the first file that was not committed.
std::optional<std::size_t> generate(azri::Workspace& workspace, const Options& options) {
    std::size_t lines = 0;
    for (int file = 1; file <= options.files; ++file) {
        azri::EditRequest request;
        request.file = file_name(file);
        request.op = "create";
        request.text = file_text(options, file);
        const azri::Reply reply = workspace.edit(request);
        if (!committed(reply)) {
            std::cerr << reply.text;
            return std::nullopt;
        }
        lines += count_lines(Scratch::directory() / request.file);
    }
    return lines;
}

// The hash16 ending the outline line that `read` with a symbol answers.
std::optional<std::string> item_hash(azri::Workspace& workspace, const std::string& file,
                                     const std::string& symbol) {
    const azri::Reply reply = workspace.read(file, std::string_view(symbol), std::nullopt);
    if (!reply.ok) {
        std::cerr << reply.text;
        return std::nullopt;
    }
    std::string_view text = reply.text;
    while (text.starts_with("reloaded ")) {
        const std::size_t newline = text.find('\n');
        if (newline == std::string_view::npos) {
            return std::nullopt;
        }
        text.remove_prefix(newline + 1);
    }
    const std::string_view line = text.substr(0, text.find('\n'));
    const std::size_t space = line.rfind(' ');
    if (space == std::string_view::npos) {
        return std::nullopt;
    }
    return std::string(line.substr(space + 1));
}

// Milliseconds of each `edit` call, or nothing after printing the first reply that
// was not `committed r<N>`.
std::optional<std::vector<double>> run_edits(azri::Workspace& workspace, const Options& options) {
    std::vector<double> times;
    times.reserve(static_cast<std::size_t>(options.edits));
    for (int edit = 0; edit < options.edits; ++edit) {
        const int index = (edit / options.files) % kFunctionsPerFile + 1;
        const int file = edit % options.files + 1;
        azri::EditRequest request;
        request.file = file_name(file);
        request.op = "replace";
        request.symbol = "fn " + function_name(index);
        request.text = function_text(options, file, index, 1000 + edit);
        const std::optional<std::string> hash = item_hash(workspace, request.file, request.symbol);
        if (!hash) {
            return std::nullopt;
        }
        request.hash = *hash;
        const auto start = std::chrono::steady_clock::now();
        const azri::Reply reply = workspace.edit(request);
        const auto stop = std::chrono::steady_clock::now();
        if (!committed(reply)) {
            std::cerr << reply.text;
            return std::nullopt;
        }
        times.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    return times;
}

// Nearest rank: the value at 1-based rank ceil(q * n) of the sorted samples.
double percentile(const std::vector<double>& sorted, double q) {
    const auto rank = static_cast<std::size_t>(std::ceil(q * static_cast<double>(sorted.size())));
    return sorted[std::max<std::size_t>(rank, 1) - 1];
}

// `checks`: the workspace's module checks during the edits (M1-4), zero without modules.
void report(const Options& options, std::size_t lines, std::vector<double> times,
            std::uint64_t checks) {
    std::sort(times.begin(), times.end());
    const double p95 = percentile(times, 0.95);
    std::cout << "files " << options.files << " lines " << lines << " edits " << options.edits
              << " layout " << (options.modules ? "modules" : "files") << "\n";
    std::cout << std::fixed << std::setprecision(3) << "edit+check+commit ms: p50 "
              << percentile(times, 0.50) << " p95 " << p95 << " max " << times.back() << "\n";
    std::cout << "module checks during the edits: " << checks << "\n";
    std::cout << "target p95 < 100 ms: " << (p95 < kTargetMs ? "PASS" : "FAIL") << "\n";
}

int run_bench(const Options& options) {
    // The guard is declared first, so the workspace is destroyed before it.
    const Scratch scratch;
    azri::Workspace workspace{Scratch::directory()};
    const std::optional<std::size_t> lines = generate(workspace, options);
    if (!lines) {
        return 1;
    }
    const std::uint64_t checks_before = workspace.module_checks();
    std::optional<std::vector<double>> times = run_edits(workspace, options);
    if (!times) {
        return 1;
    }
    report(options, *lines, std::move(*times), workspace.module_checks() - checks_before);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::optional<Options> options = parse_args(argc, argv);
    if (!options) {
        std::cerr << "usage: azri_bench [--files N] [--edits M] [--modules 0|1]\n";
        return 2;
    }
    return run_bench(*options);
}
