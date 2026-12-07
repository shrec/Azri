// azri_ai_fake_claude: a stand-in for the claude CLI in the tests of
// `azri_ai_bench run` (Docs/plans/2026-12-07-azri-p3.md, card P3-02).
//
// It ignores its arguments. For the k-th non-empty stdin line (one stream-json
// user message) it copies every regular file of $AZRI_AI_FAKE_DIR/round<k>/
// into its cwd, when that directory exists, and then prints one `result` event
// with fixed usage (10 + 20 + 30 input tokens, 5 output tokens). It exits 0 at
// stdin EOF.

#include <cstddef>
#include <cstdlib>
#include <filesystem>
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

}  // namespace

int main() {
#ifdef _WIN32
    // LF only, like the real CLI's stream-json lines.
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const char* const fake_dir = std::getenv("AZRI_AI_FAKE_DIR");
    std::string line;
    std::size_t round = 0;
    while (std::getline(std::cin, line)) {
        if (line.empty() || line == "\r") {
            continue;
        }
        ++round;
        copy_round(fake_dir, round);
        std::cout << result_event << '\n' << std::flush;
    }
    return 0;
}
