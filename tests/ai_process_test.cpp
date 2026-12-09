// Tests of the AI benchmark's process runner (bench/ai/process.hpp). The
// children are cmake (CMAKE_COMMAND_PATH) and azri (AZRI_EXE), always started
// from an argv vector. Files a test writes live under `.scratch/ai_process_test/`
// of the source tree and are removed when the test ends.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <doctest.h>

#include "ai/cases.hpp"
#include "ai/files.hpp"
#include "ai/process.hpp"
#include "ai/process_os.hpp"
#include "azri/json.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using azri::ai::Child;
using azri::ai::Environment;
using azri::ai::ProcessResult;
using azri::ai::normalize_newlines;
using azri::ai::run_process;

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp).
class Scratch {
public:
    Scratch() : dir_("ai_process_test", azri::ai::utf8_path(AZRI_SOURCE_DIR)) {}

    const fs::path& directory() const { return dir_.path(); }

    fs::path write(const std::string& name, const std::string& text) const {
        const fs::path path = directory() / name;
        REQUIRE(azri::ai::write_file(path, text));
        return path;
    }

private:
    azri_test::ScratchDir dir_;
};

// Arguments that a naive Windows command line would split or change.
const std::vector<std::string> tricky_arguments = {
    "plain",
    "two words",
    "say \"hi\"",
    "trailing\\",
    "space and trailing\\",
    "inner\\\\\"quote",
    "back\\slash in middle",
    "\\\\server\\share\\",
};

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

TEST_CASE("Windows argument quoting follows the MSVCRT rules") {
    using azri::ai::os::quote_windows_argument;
    CHECK(quote_windows_argument("plain") == "plain");
    CHECK(quote_windows_argument("trailing\\") == "trailing\\");
    CHECK(quote_windows_argument("") == "\"\"");
    CHECK(quote_windows_argument("a b") == "\"a b\"");
    CHECK(quote_windows_argument("a b\\") == "\"a b\\\\\"");
    CHECK(quote_windows_argument("say \"hi\"") == "\"say \\\"hi\\\"\"");
    CHECK(quote_windows_argument("x\\\"y") == "\"x\\\\\\\"y\"");
}

TEST_CASE("run_process passes arguments with spaces, quotes and trailing backslashes through cmake -E echo") {
    for (const std::string& argument : tricky_arguments) {
        CAPTURE(argument);
        const ProcessResult result =
            run_process({CMAKE_COMMAND_PATH, "-E", "echo", argument}, {}, {}, 30s);
        CHECK_FALSE(result.timed_out);
        CHECK(result.exit_code == 0);
        CHECK(normalize_newlines(result.out) == argument + "\n");
    }
}

TEST_CASE("run_process keeps argument boundaries: azri run sees every argument whole") {
    const Scratch scratch;
    const fs::path program = scratch.write("args.azr",
                                           "module Args\n"
                                           "\n"
                                           "entry main() -> ExitCode\n"
                                           "effects: io.stdout, process\n"
                                           "{\n"
                                           "    let given: Vector<String> = args()\n"
                                           "    print(text: given.length().to_string())\n"
                                           "    for argument: Ref<String> in given {\n"
                                           "        print(text: argument.clone())\n"
                                           "    }\n"
                                           "    return ExitCode.Success\n"
                                           "}\n");
    std::vector<std::string> argv{AZRI_EXE, "run", azri::ai::path_utf8(program)};
    argv.insert(argv.end(), tricky_arguments.begin(), tricky_arguments.end());
    argv.push_back("");
    const ProcessResult result = run_process(argv, {}, {}, 30s);
    CHECK(result.exit_code == 0);
    std::string expected = std::to_string(tricky_arguments.size() + 1) + "\n";
    for (const std::string& argument : tricky_arguments) {
        expected += argument + "\n";
    }
    expected += "\n";
    CHECK(normalize_newlines(result.out) == expected);
}

TEST_CASE("run_process writes stdin, closes it, and reads the replies of azri mcp") {
    const std::string request =
        R"({"jsonrpc":"2.0","id":7,"method":"initialize","params":{"protocolVersion":"2025-11-25",)"
        R"("capabilities":{},"clientInfo":{"name":"ai_process_test","version":"1"}}})"
        "\n";
    const ProcessResult result =
        run_process({AZRI_EXE, "mcp", AZRI_SOURCE_DIR "/examples"}, {}, request, 30s);
    CHECK_FALSE(result.timed_out);
    CHECK(result.exit_code == 0);
    REQUIRE(result.out.ends_with("\n"));
    const std::optional<azri::Json> reply =
        azri::parse_json(result.out.substr(0, result.out.find('\n')));
    REQUIRE(reply.has_value());
    const azri::Json* id = reply->find("id");
    REQUIRE(id != nullptr);
    CHECK(id->as_int64() == 7);
    CHECK(reply->find("result") != nullptr);
}

TEST_CASE("run_process reports a program that cannot start without throwing") {
    const Scratch scratch;
    const ProcessResult missing =
        run_process({azri::ai::path_utf8(scratch.directory() / "no-such-program.exe")}, {},
                    "ignored", 10s);
    CHECK(missing.exit_code == -1);
    CHECK_FALSE(missing.timed_out);
    CHECK_FALSE(missing.err.empty());
}

TEST_CASE("a timeout kills the child within 2 s") {
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result =
        run_process({CMAKE_COMMAND_PATH, "-E", "sleep", "30"}, {}, {}, 300ms);
    CHECK(result.timed_out);
    CHECK(result.exit_code == -1);
    CHECK(seconds_since(start) < 2.0);
}

TEST_CASE("a timeout kills the whole tree: a grandchild holding stdout dies with its parent") {
    // `cmake -E env` starts the sleeping cmake as its own child, which inherits
    // the stdout pipe; run_process returns only once that grandchild is gone.
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result = run_process(
        {CMAKE_COMMAND_PATH, "-E", "env", CMAKE_COMMAND_PATH, "-E", "sleep", "30"}, {}, {}, 300ms);
    CHECK(result.timed_out);
    CHECK(result.exit_code == -1);
    CHECK(seconds_since(start) < 2.0);
}

TEST_CASE("1 MB of stdout from cmake -E cat arrives whole") {
    const Scratch scratch;
    std::string payload;
    const std::size_t size = std::size_t{1} << 20;
    payload.reserve(size);
    for (std::size_t index = 0; payload.size() < size; ++index) {
        payload += static_cast<char>('a' + index % 26);  // no newline: no text-mode translation
    }
    const fs::path file = scratch.write("payload.txt", payload);
    const ProcessResult result =
        run_process({CMAKE_COMMAND_PATH, "-E", "cat", azri::ai::path_utf8(file)}, {}, {}, 60s);
    CHECK(result.exit_code == 0);
    CHECK(result.out.size() == payload.size());
    CHECK(result.out == payload);
}

TEST_CASE("a child flooding stdout and stderr at once does not deadlock") {
    const Scratch scratch;
    const fs::path script = scratch.write("flood.cmake",
                                          "string(REPEAT \"x\" 1000 line)\n"
                                          "foreach(index RANGE 1 300)\n"
                                          "  message(STATUS \"${line}\")\n"
                                          "  message(NOTICE \"${line}\")\n"
                                          "endforeach()\n");
    const ProcessResult result =
        run_process({CMAKE_COMMAND_PATH, "-P", azri::ai::path_utf8(script)}, {}, {}, 60s);
    CHECK_FALSE(result.timed_out);
    CHECK(result.exit_code == 0);
    CHECK(result.out.size() >= 300 * 1000);
    CHECK(result.err.size() >= 300 * 1000);
}

TEST_CASE("Child talks to azri mcp line by line and sees exit 0 after close_stdin") {
    std::string error;
    std::optional<Child> child =
        Child::start({AZRI_EXE, "mcp", AZRI_SOURCE_DIR "/examples"}, {}, &error);
    REQUIRE_MESSAGE(child.has_value(), error);
    const std::string request =
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25",)"
        R"("capabilities":{},"clientInfo":{"name":"ai_process_test","version":"1"}}})";
    REQUIRE(child->write(request + "\n"));
    const std::optional<std::string> line = child->read_line(30s);
    REQUIRE(line.has_value());
    const std::optional<azri::Json> reply = azri::parse_json(*line);
    REQUIRE(reply.has_value());
    const azri::Json* id = reply->find("id");
    REQUIRE(id != nullptr);
    CHECK(id->as_int64() == 1);
    CHECK(reply->find("result") != nullptr);
    child->close_stdin();
    CHECK(child->wait(30s) == 0);
    CHECK(child->eof());
    CHECK_FALSE(child->read_line(10ms).has_value());
}

TEST_CASE("Child keeps the stderr tail and delivers stdout lines") {
    const Scratch scratch;
    const fs::path script = scratch.write("lines.cmake",
                                          "message(STATUS \"to stdout\")\n"
                                          "message(NOTICE \"to stderr\")\n");
    std::string error;
    std::optional<Child> child =
        Child::start({CMAKE_COMMAND_PATH, "-P", azri::ai::path_utf8(script)}, {}, &error);
    REQUIRE_MESSAGE(child.has_value(), error);
    const std::optional<std::string> line = child->read_line(30s);
    REQUIRE(line.has_value());
    CHECK(line->starts_with("-- to stdout"));
    CHECK(child->wait(30s) == 0);
    CHECK(normalize_newlines(child->stderr_tail(1000)) == "to stderr\n");
    const std::string last = child->stderr_tail(3);  // the bound holds whatever the line ending
    CHECK(last.size() == 3);
    CHECK(last.back() == '\n');
}

TEST_CASE("a Child that outlives its wait is killed with its tree and reports -1") {
    std::string error;
    std::optional<Child> child =
        Child::start({CMAKE_COMMAND_PATH, "-E", "env", CMAKE_COMMAND_PATH, "-E", "sleep", "30"}, {},
                     &error);
    REQUIRE_MESSAGE(child.has_value(), error);
    const auto start = std::chrono::steady_clock::now();
    CHECK(child->wait(200ms) == -1);
    CHECK(seconds_since(start) < 2.0);
    CHECK(child->eof());
    CHECK(child->wait(10ms) == -1);
}

TEST_CASE("run_process sets the overrides in the child only and replaces a variable of the same name") {
    const Environment overrides{{"PATH", "r12-replaced"}, {"AZRI_R12_VARIABLE", "kept"}};
    const ProcessResult result =
        run_process({CMAKE_COMMAND_PATH, "-E", "environment"}, {}, {}, 30s, overrides);
    REQUIRE(result.exit_code == 0);
    std::size_t path_entries = 0;
    std::string path_value;
    bool kept = false;
    std::size_t begin = 0;
    const std::string text = normalize_newlines(result.out);
    while (begin < text.size()) {
        const std::size_t end = std::min(text.find('\n', begin), text.size());
        const std::string line = text.substr(begin, end - begin);
        begin = end + 1;
        const std::size_t equals = line.find('=', 1);  // a name may start with '=' ("=C:")
        if (equals == std::string::npos) {
            continue;
        }
        std::string name = line.substr(0, equals);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (name == "PATH") {
            ++path_entries;
            path_value = line.substr(equals + 1);
        }
        kept = kept || line == "AZRI_R12_VARIABLE=kept";
    }
    CHECK((path_entries == 1));
    CHECK(path_value == "r12-replaced");
    CHECK(kept);
    // The bench's own environment is never changed.
    CHECK((std::getenv("AZRI_R12_VARIABLE") == nullptr));
}

TEST_CASE("run_process refuses an environment variable it cannot pass") {
    for (const Environment& bad : {Environment{{"", "x"}}, Environment{{"A=B", "x"}}}) {
        const ProcessResult result =
            run_process({CMAKE_COMMAND_PATH, "-E", "true"}, {}, {}, 30s, bad);
        CHECK(result.exit_code == -1);
        CHECK_FALSE(result.timed_out);
        CHECK((result.err.find("environment variable") != std::string::npos));
    }
}
