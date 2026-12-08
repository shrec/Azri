// azri_ai_fake_opencode: a stand-in for the opencode CLI in the tests of
// `azri_ai_bench run --opencode` (Docs/measurements/2026-12-07-p3.md, section
// "opencode driver").
//
// Unlike claude, opencode is a new process per round, so this fake keeps the
// number of finished rounds in `.fake_opencode_rounds` in its cwd (the workspace).
//
//   run --standalone --format json --model <m> [--session ses_fake]
//     Exits 1 with the reason on stderr unless its argv is exactly that (no
//     positional message; `--session ses_fake` from round 2 on and never in round
//     1), its cwd holds `.git` and `opencode.json`, XDG_CONFIG_HOME names an empty
//     directory called opencode-config, and stdin holds a message. Then it copies
//     every regular file of $AZRI_AI_FAKE_DIR/round<k>/ into its cwd and prints
//     the JSON lines of round k (step_start, text, tool_use, step_finish).
//   session export --standalone ses_fake
//     Prints the cumulative tokens after the rounds done so far.

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr std::string_view session_id = "ses_fake";
constexpr std::string_view counter_file = ".fake_opencode_rounds";
constexpr std::size_t known_rounds = 2;

struct Tokens {
    long input, output, reasoning, cache_read, cache_write;
};

// Cumulative `info.tokens` after round 1 and 2 (the first numbers are the
// measured ones of the evidence, 9610 -> 9752 and 35776 -> 48384; the deltas are
// not proportional to anything, so a cumulative-as-delta bug shows).
constexpr Tokens cumulative[known_rounds] = {{9610, 421, 1006, 35776, 2000},
                                             {9752, 424, 1029, 48384, 2500}};

int fail(const std::string& reason) {
    std::cerr << "azri_ai_fake_opencode: " << reason << '\n';
    return 1;
}

std::size_t rounds_done() {
    std::ifstream in{fs::path(counter_file)};
    std::size_t done = 0;
    in >> done;
    return done;
}

void copy_round(const char* fake_dir, std::size_t round) {
    if (fake_dir == nullptr || *fake_dir == '\0') {
        return;
    }
    const fs::path source = fs::path(fake_dir) / ("round" + std::to_string(round));
    std::error_code error;
    if (!fs::is_directory(source, error)) {
        return;
    }
    const fs::path target = fs::current_path(error);
    for (fs::directory_iterator entry(source, error), end; !error && entry != end;
         entry.increment(error)) {
        std::error_code ignored;
        if (entry->is_regular_file(ignored)) {
            fs::copy_file(entry->path(), target / entry->path().filename(),
                          fs::copy_options::overwrite_existing, ignored);
        }
    }
}

// The workspace and the environment the driver must have prepared.
std::string check_environment() {
    std::error_code error;
    if (!fs::exists(".git", error)) {
        return "no .git in the workspace (opencode's project root must be the workspace)";
    }
    if (!fs::exists("opencode.json", error)) {
        return "no opencode.json in the workspace";
    }
    const char* const xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg == nullptr || fs::path(xdg).filename() != "opencode-config") {
        return "XDG_CONFIG_HOME is not set to an opencode-config directory";
    }
    if (!fs::is_directory(xdg, error) ||
        fs::directory_iterator(xdg, error) != fs::directory_iterator()) {
        return "XDG_CONFIG_HOME is not an empty directory";
    }
    return {};
}

void print_line(std::string_view type, std::string_view part) {
    static int stamp = 0;
    std::cout << R"({"type":")" << type << R"(","timestamp":)" << ++stamp << R"(,"sessionID":")"
              << session_id << R"(","part":)" << part << "}\n";
}

void print_round(std::size_t round) {
    print_line("step_start", R"({"type":"step-start"})");
    if (round == 1) {
        // The model's own text: its AZ-code must not be counted.
        print_line("text", R"({"type":"text","text":"AZ-E9999 is only the model's text"})");
        print_line("tool_use",
                   R"({"tool":"shell","state":{"status":"completed","input":{"command":)"
                   R"("bash test.sh"},"output":"build failed AZ-E0301\n"}})");
        print_line("step_start", R"({"type":"step-start"})");
        print_line("tool_use",
                   R"({"tool":"shell","state":{"status":"error","input":{"command":"ls"},)"
                   R"("error":"Permission denied: shell"}})");
    } else {
        print_line("tool_use",
                   R"({"tool":"execute","state":{"status":"completed","input":{"code":)"
                   R"("const r = await tools.azri.test({});"},"output":"AZ-W0001 warning"}})");
    }
    print_line("step_finish", R"({"type":"step-finish"})");
    std::cout << std::flush;
}

int run_round(const std::vector<std::string>& args) {
    const std::size_t done = rounds_done();
    const std::vector<std::string> head{"run", "--standalone", "--format", "json", "--model"};
    if (args.size() < head.size() + 1 ||
        !std::equal(head.begin(), head.end(), args.begin()) || args[head.size()].empty()) {
        return fail("argv is not run --standalone --format json --model <m> [--session <id>]");
    }
    const std::vector<std::string> rest(args.begin() + head.size() + 1, args.end());
    const std::vector<std::string> want =
        done == 0 ? std::vector<std::string>{}
                  : std::vector<std::string>{"--session", std::string(session_id)};
    if (rest != want) {
        return fail(done == 0 ? "round 1 must not get --session"
                              : "later rounds must get --session " + std::string(session_id));
    }
    if (done >= known_rounds) {
        return fail("more rounds than this fake knows");
    }
    const std::string problem = check_environment();
    if (!problem.empty()) {
        return fail(problem);
    }
    // Reads stdin to its end: the driver must have closed it.
    const std::string message{std::istreambuf_iterator<char>(std::cin),
                              std::istreambuf_iterator<char>()};
    if (message.empty()) {
        return fail("empty message on stdin");
    }
    const std::size_t round = done + 1;
    copy_round(std::getenv("AZRI_AI_FAKE_DIR"), round);
    std::ofstream(fs::path(counter_file), std::ios::trunc) << round << '\n';
    print_round(round);
    return 0;
}

int export_session(const std::vector<std::string>& args) {
    const std::vector<std::string> want{"session", "export", "--standalone",
                                        std::string(session_id)};
    if (args != want) {
        return fail("argv is not session export --standalone " + std::string(session_id));
    }
    const std::size_t done = rounds_done();
    if (done == 0 || done > known_rounds) {
        return fail("no round has run");
    }
    const Tokens& now = cumulative[done - 1];
    std::cout << R"({"info":{"id":")" << session_id << R"(","tokens":{"input":)" << now.input
              << R"(,"output":)" << now.output << R"(,"reasoning":)" << now.reasoning
              << R"(,"cache":{"read":)" << now.cache_read << R"(,"write":)" << now.cache_write
              << R"(}},"cost":0},"messages":[]})" << '\n'
              << std::flush;
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // LF only, like the real CLI's lines.
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (!args.empty() && args.front() == "session") {
        return export_session(args);
    }
    return run_round(args);
}
