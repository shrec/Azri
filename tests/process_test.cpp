// STD-3 (reference §4.6, §5.3): run_process starts a program with no shell between, feeds
// its input, reads its stdout and stderr whole and reports how it ended; it needs the effect
// `process.spawn`, which `process` does not imply. The child is the azri executable
// (AZRI_EXE) running child.azr from a scratch directory, so every case runs alike on Linux
// and Windows. On Linux the SIGKILL case re-runs this test binary (/proc/self/exe) on one
// hidden case, which kills itself only when AZRI_PROCESS_TEST_KILL is set.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/ir.hpp"
#include "azri/source.hpp"
#include "azri/vm.hpp"
#include "scratch_dir.hpp"

#ifdef __linux__
#include <csignal>
#endif

namespace {

namespace fs = std::filesystem;
namespace ir = azri::ir;
namespace vm = azri::vm_detail;

// The child: its first argument picks what it does. `flood` writes 4 MiB (16 bytes doubled
// 18 times) to stdout and to stderr before it reads its input, then prints the input's size.
constexpr std::string_view kChild =
    "module Child\n"
    "\n"
    "fn flood(doublings: Int64) -> Bytes\n"
    "effects: none\n"
    "{\n"
    "    let seed: String = \"0123456789abcdef\"\n"
    "    let mut data: Bytes = seed.to_bytes()\n"
    "    let mut count: Int64 = 0\n"
    "    while count < doublings {\n"
    "        data = data.concat(other: data)\n"
    "        count = count + 1\n"
    "    }\n"
    "    return data\n"
    "}\n"
    "\n"
    "entry main() -> ExitCode\n"
    "effects: io.stdout, io.stderr, process\n"
    "{\n"
    "    let list: List<String> = args()\n"
    "    if list[0] == \"exit42\" {\n"
    "        exit(code: 42)\n"
    "    } else if list[0] == \"streams\" {\n"
    "        print(text: \"to stdout\")\n"
    "        print_error(text: \"to stderr\")\n"
    "    } else if list[0] == \"echo\" {\n"
    "        let input: Bytes = read_stdin_bytes()\n"
    "        write_stdout(data: input)\n"
    "    } else {\n"
    "        let data: Bytes = flood(doublings: 18)\n"
    "        write_stdout(data: data)\n"
    "        write_stderr(data: data)\n"
    "        let input: Bytes = read_stdin_bytes()\n"
    "        print(text: input.length().to_string())\n"
    "    }\n"
    "    return ExitCode.Success\n"
    "}\n";

std::string utf8(const fs::path& path) {
    const std::u8string bytes = path.generic_u8string();
    return std::string(bytes.begin(), bytes.end());
}

// child.azr in a scratch directory of its own, removed with it.
class Child {
public:
    Child() : script_(utf8(dir_.path() / "child.azr")) {
        std::ofstream(dir_.path() / "child.azr", std::ios::binary) << kChild;
    }

    const std::string& script() const { return script_; }

    // run_process of `azri run child.azr <mode>`, `input` on its stdin.
    vm::Value run(std::string_view mode, const std::string& input = {}) const {
        return vm::run_process(AZRI_EXE, {"run", script_, std::string(mode)}, input);
    }

private:
    azri_test::ScratchDir dir_{"process_test"};
    std::string script_;
};

// A ProcessResult read back.
struct Ran {
    std::optional<std::int64_t> exit_code;
    std::optional<std::int64_t> signal;
    std::string out;
    std::string err;
};

std::optional<std::int64_t> number_of(const vm::Value& option) {
    if (option.tag() == ir::kNoneTag) {
        return std::nullopt;
    }
    return option.items().at(0).integer();
}

// The ProcessResult of an Ok result.
Ran ran(const vm::Value& result) {
    REQUIRE(result.tag() == ir::kOkTag);
    const std::vector<vm::Value>& fields = result.items().at(0).items();
    REQUIRE(fields.size() == 4);
    return Ran{number_of(fields[0]), number_of(fields[1]), fields[2].text(), fields[3].text()};
}

// "ok", or the IoError variant name of a Result.
std::string failure_of(const vm::Value& result) {
    if (result.tag() == ir::kOkTag) {
        return "ok";
    }
    switch (result.items().at(0).tag()) {
        case ir::kIoNotFoundTag:
            return "NotFound";
        case ir::kIoPermissionDeniedTag:
            return "PermissionDenied";
        case ir::kIoInvalidUtf8Tag:
            return "InvalidUtf8";
        default:
            return "Other";
    }
}

struct Outcome {
    int code;
    std::string out;
    std::string err;
};

// `azri <command> spawn.azr` on `text`, read from memory.
Outcome command(azri::Command which, const std::string& text) {
    const azri::SourceFile source("spawn.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(which, source, {}, false, out, err, azri::RunHooks{});
    return Outcome{code, out.str(), err.str()};
}

bool mentions(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `module Spawn`, then `items`, then `entry main` with `effects` running `body`.
std::string program(std::string_view effects, std::string_view body, std::string_view items = {}) {
    return "module Spawn\n\n" + std::string(items) + "entry main() -> ExitCode\neffects: " +
           std::string(effects) + "\n{\n" + std::string(body) + "    return ExitCode.Success\n}\n";
}

// `text` as the body of an AZRI string literal.
std::string literal(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\\' || c == '"') {
            out += '\\';
        }
        out += c;
    }
    return out;
}

}  // namespace

TEST_CASE("run_process reports exit code 0 and 42, and no signal") {
    const Child child;
    const Ran zero = ran(child.run("streams"));
    REQUIRE(zero.exit_code.has_value());
    CHECK(*zero.exit_code == 0);
    CHECK_FALSE(zero.signal.has_value());
    const Ran fortytwo = ran(child.run("exit42"));
    REQUIRE(fortytwo.exit_code.has_value());
    CHECK(*fortytwo.exit_code == 42);
    CHECK_FALSE(fortytwo.signal.has_value());
}

TEST_CASE("run_process collects stdout and stderr apart, bytes unchanged") {
    const Child child;
    const Ran streams = ran(child.run("streams"));
    CHECK(streams.out == "to stdout\n");
    CHECK(streams.err == "to stderr\n");
}

TEST_CASE("run_process writes the input to the child's stdin, then closes it") {
    const Child child;
    std::string input;
    for (int round = 0; round < 3; ++round) {
        for (int byte = 0; byte < 256; ++byte) {
            input.push_back(static_cast<char>(byte));
        }
    }
    input += "\r\nend\x1A";
    const Ran echo = ran(child.run("echo", input));
    CHECK(echo.exit_code.value_or(-1) == 0);
    CHECK((echo.out == input));
    CHECK(echo.err.empty());
    CHECK(ran(child.run("echo")).out.empty());
}

TEST_CASE("4 MiB to stdout and to stderr while 4 MiB of stdin is still fed: no deadlock") {
    const Child child;
    const std::string input(std::size_t{4} << 20U, 'i');
    std::string data;
    data.reserve(std::size_t{4} << 20U);
    for (int block = 0; block < 262144; ++block) {  // 2^18 copies of the 16-byte seed
        data += "0123456789abcdef";
    }
    const Ran flood = ran(child.run("flood", input));
    CHECK(flood.exit_code.value_or(-1) == 0);
    CHECK(flood.err.size() == data.size());
    CHECK((flood.err == data));
    CHECK((flood.out == data + std::to_string(input.size()) + "\n"));
}

TEST_CASE("a program that does not exist is Error(NotFound), on PATH and by path") {
    const azri_test::ScratchDir dir("process_test");
    CHECK(failure_of(vm::run_process("azri-std3-surely-missing-6f2a", {}, "")) == "NotFound");
    CHECK(failure_of(vm::run_process(utf8(dir.path() / "missing" / "program"), {"x"}, "")) ==
          "NotFound");
    CHECK(failure_of(vm::run_process("", {}, "")) == "NotFound");
}

TEST_CASE("a NUL in the program or an argument is Error(Other) before anything starts") {
    const Child child;
    CHECK(failure_of(vm::run_process(AZRI_EXE, {"run", child.script(), std::string("echo\0x", 6)},
                                     "")) == "Other");
    CHECK(failure_of(vm::run_process(std::string(AZRI_EXE) + std::string(1, '\0'), {"run"}, "")) ==
          "Other");
    // A missing program with a NUL is Other too: nothing is looked up.
    CHECK(failure_of(vm::run_process(std::string("azri-std3\0missing", 17), {}, "")) == "Other");
}

#ifdef _WIN32
// cmd.exe would run a batch file, and the MSVCRT-quoted `&` would then start a second
// command: refused whatever trailing dots, spaces or case the name carries.
TEST_CASE("Windows: a .bat file is never run, with trailing dots, spaces or another case") {
    const azri_test::ScratchDir dir("process_test");
    const fs::path marker = dir.path() / "ran.txt";
    std::ofstream(dir.path() / "x.bat", std::ios::binary)
        << "@echo off\r\necho ran> \"" << marker.string() << "\"\r\n";
    const std::string batch = utf8(dir.path() / "x.bat");
    for (const std::string& name :
         {batch, batch + ".", batch + " ", batch + ". .", utf8(dir.path() / "x.BAT")}) {
        CAPTURE(name);
        CHECK(failure_of(vm::run_process(name, {"&", "echo", "injected"}, "")) == "Other");
    }
    CHECK_FALSE(fs::exists(marker));
}

TEST_CASE("Windows: an extensionless name runs name.exe, never the extensionless file beside it") {
    const azri_test::ScratchDir dir("process_test");
    fs::copy_file(fs::path(AZRI_EXE), dir.path() / "tool.exe");
    std::ofstream(dir.path() / "tool", std::ios::binary) << "#!/bin/sh\necho shell\n";
    const Child child;
    const Ran tool =
        ran(vm::run_process(utf8(dir.path() / "tool"), {"run", child.script(), "exit42"}, ""));
    CHECK(tool.exit_code.value_or(-1) == 42);
}
#endif

#ifdef __linux__
// The child of the SIGKILL case; it does nothing unless that case asks for it.
TEST_CASE("process_test child: raises SIGKILL when AZRI_PROCESS_TEST_KILL is set") {
    if (std::getenv("AZRI_PROCESS_TEST_KILL") != nullptr) {
        std::raise(SIGKILL);
    }
}

TEST_CASE("on Linux a child ended by SIGKILL has signal Some(9) and no exit code") {
    REQUIRE(::setenv("AZRI_PROCESS_TEST_KILL", "1", 1) == 0);
    const vm::Value result = vm::run_process(
        "/proc/self/exe",
        {"--test-case=process_test child: raises SIGKILL when AZRI_PROCESS_TEST_KILL is set"}, "");
    ::unsetenv("AZRI_PROCESS_TEST_KILL");
    const Ran killed = ran(result);
    CHECK_FALSE(killed.exit_code.has_value());
    REQUIRE(killed.signal.has_value());
    CHECK(*killed.signal == 9);
}
#endif

TEST_CASE("run_process runs from AZRI source under process.spawn; ProcessResult is a struct") {
    const Child child;
    const std::string items = "fn show(done: ProcessResult) -> Unit\n"
                              "effects: io.stdout\n"
                              "{\n"
                              "    match done.exit_code {\n"
                              "        Some(code) => print(text: code.to_string())\n"
                              "        None => print(text: \"no exit code\")\n"
                              "    }\n"
                              "    match done.signal {\n"
                              "        Some(number) => print(text: number.to_string())\n"
                              "        None => print(text: \"no signal\")\n"
                              "    }\n"
                              "    match done.stdout.to_utf8() {\n"
                              "        Some(text) => print(text: text)\n"
                              "        None => print(text: \"not UTF-8\")\n"
                              "    }\n"
                              "}\n"
                              "\n";
    const std::string body =
        "    let program: String = \"" + literal(AZRI_EXE) + "\"\n"
        "    let script: String = \"" + literal(child.script()) + "\"\n"
        "    let mut list: List<String> = List<String>.empty()\n"
        "    list.add(item: \"run\")\n"
        "    list.add(item: script.clone())\n"
        "    list.add(item: \"streams\")\n"
        "    let input: Bytes = Bytes.empty()\n"
        "    match run_process(program: program, args: list, input: input) {\n"
        "        Ok(done) => show(done: move done)\n"
        "        Error(problem) => print(text: problem.name())\n"
        "    }\n"
        "    show(done: ProcessResult { exit_code: None, signal: Some(9), stdout: Bytes.empty(), "
        "stderr: Bytes.empty() })\n";
    const Outcome run = command(azri::Command::run, program("io.stdout, process.spawn", body, items));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    CHECK(run.out == "0\nno signal\nto stdout\n\nno exit code\n9\n\n");
}

TEST_CASE("run_process needs process.spawn, which process does not imply: AZ-E0501") {
    const std::string call =
        "    let list: List<String> = List<String>.empty()\n"
        "    let input: Bytes = Bytes.empty()\n"
        "    let done: Result<ProcessResult, IoError> = run_process(program: \"azri\", args: list, "
        "input: input)\n";
    const Outcome undeclared = command(azri::Command::check, program("process", call));
    CAPTURE(undeclared.err);
    CHECK(undeclared.code == 3);
    CHECK(mentions(undeclared.err, "AZ-E0501"));
    CHECK(mentions(undeclared.err, "undeclared effect process.spawn (run_process)"));
    CHECK(mentions(undeclared.err, "AZ-E0502"));  // `process` itself is unused

    const Outcome declared = command(azri::Command::check, program("process.spawn", call));
    CAPTURE(declared.err);
    CHECK(declared.code == 0);

    const std::string test_case = "module Spawn\n"
                                  "\n"
                                  "fn twice(x: Int64) -> Int64\n"
                                  "effects: none\n"
                                  "{\n"
                                  "    return x * 2\n"
                                  "}\n"
                                  "\n"
                                  "test twice {\n"
                                  "    case \"starts a program\":\n"
                                  "        let list: List<String> = List<String>.empty()\n"
                                  "        let input: Bytes = Bytes.empty()\n"
                                  "        let done: Result<ProcessResult, IoError> = "
                                  "run_process(program: \"azri\", args: list, input: input)\n"
                                  "        expect twice(x: 2) == 4\n"
                                  "}\n";
    const Outcome tested = command(azri::Command::test, test_case);
    CAPTURE(tested.err);
    CHECK(tested.code == 3);
    CHECK(mentions(tested.err, "AZ-E0501"));
    CHECK(mentions(tested.err, "process.spawn"));
}
