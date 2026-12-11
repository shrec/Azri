// azri_ai_fake_claude: a stand-in for the claude CLI in the tests of
// `azri_ai_bench run` (Docs/plans/2026-12-07-azri-p3.md, card P3-02).
//
// It ignores its arguments. For the k-th non-empty stdin line (one stream-json
// user message) it copies every regular file of $AZRI_AI_FAKE_DIR/round<k>/
// into its cwd, when that directory exists, and then prints one `result` event
// with fixed usage (10 + 20 + 30 input tokens, 5 output tokens). With
// $AZRI_AI_FAKE_FIRST_MESSAGE set, it first writes the first stdin line to that file, so a
// test can read the first message of the run.
// It exits 0 at stdin EOF.

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr std::string_view result_event =
    R"({"type":"result","is_error":false,"num_turns":1,"result":"ok",)"
    R"("usage":{"input_tokens":10,"cache_creation_input_tokens":20,)"
    R"("cache_read_input_tokens":30,"output_tokens":5}})";

// With AZRI_AI_FAKE_STEPS set, the fake is the claude of one step of a chain unit:
// every step is a new process in the same workspace, so the fake counts its
// processes in a file of its cwd and reads $AZRI_AI_FAKE_DIR/step<k>/round<n>/
// for the k-th one. Without it the files are $AZRI_AI_FAKE_DIR/round<n>/.
std::size_t process_number() {
    std::error_code error;
    const fs::path marker = fs::current_path(error) / ".fake_claude_processes";
    std::size_t count = 0;
    {
        std::ifstream in(marker);
        in >> count;
    }
    ++count;
    std::ofstream out(marker, std::ios::trunc);
    out << count << '\n';
    return count;
}

void copy_round(const fs::path& base, std::size_t round) {
    if (base.empty()) {
        return;
    }
    const fs::path source = base / ("round" + std::to_string(round));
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

}  // namespace

int main() {
#ifdef _WIN32
    // LF only, like the real CLI's stream-json lines.
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const char* const fake_dir = std::getenv("AZRI_AI_FAKE_DIR");
    const char* const steps = std::getenv("AZRI_AI_FAKE_STEPS");
    const char* const first_message = std::getenv("AZRI_AI_FAKE_FIRST_MESSAGE");
    // With AZRI_AI_FAKE_EXPECT_INFER set, the fake checks the environment of its own process, the
    // model's: `on` needs AZRI_INFER=on, `absent` needs AZRI_INFER unset. It exits 1 without
    // reading a message otherwise, so the run ends as an error and the test fails.
    const char* const expect_infer = std::getenv("AZRI_AI_FAKE_EXPECT_INFER");
    if (expect_infer != nullptr && *expect_infer != '\0') {
        const char* const infer = std::getenv("AZRI_INFER");
        const bool wanted_on = std::string_view(expect_infer) == "on";
        const bool ok = wanted_on ? infer != nullptr && std::string_view(infer) == "on"
                                  : infer == nullptr;
        if (!ok) {
            std::cerr << "azri_ai_fake_claude: expected AZRI_INFER " << (wanted_on ? "on" : "unset")
                      << ", got " << (infer == nullptr ? "unset" : infer) << '\n';
            return 1;
        }
    }
    fs::path base = fake_dir == nullptr ? fs::path() : fs::path(fake_dir);
    if (!base.empty() && steps != nullptr && *steps != '\0') {
        base /= "step" + std::to_string(process_number());
    }
    std::string line;
    std::size_t round = 0;
    while (std::getline(std::cin, line)) {
        if (line.empty() || line == "\r") {
            continue;
        }
        ++round;
        if (round == 1 && first_message != nullptr && *first_message != '\0') {
            std::ofstream(first_message, std::ios::binary | std::ios::trunc) << line << '\n';
        }
        copy_round(base, round);
        std::cout << result_event << '\n' << std::flush;
    }
    return 0;
}
