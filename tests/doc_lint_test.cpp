#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <doctest.h>

#include "doc_lint.hpp"

using azri::test::lint_manifesto;

TEST_CASE("lint accepts a clean minimal manifesto") {
    CHECK(lint_manifesto("# AZRI v0.2\n").empty());
}

TEST_CASE("lint flags Rust as a word") {
    const std::vector<std::string> problems = lint_manifesto("# AZRI v0.2\nlike Rust, RUST and rust\n");
    REQUIRE(problems.size() == 1);
    CHECK(problems[0] == "line 2: mentions Rust");
}

TEST_CASE("lint ignores rust inside words") {
    CHECK(lint_manifesto("# AZRI v0.2\ntrust frustrate\n").empty());
}

TEST_CASE("lint requires azri or text fences") {
    const std::vector<std::string> expected{"line 2: code fence must be azri or text"};
    CHECK(lint_manifesto("# AZRI v0.2\n```cpp\nx\n```\n") == expected);
    CHECK(lint_manifesto("# AZRI v0.2\n```\nx\n```\n") == expected);
    CHECK(lint_manifesto("# AZRI v0.2\n```azri\nx\n```\n").empty());
    CHECK(lint_manifesto("# AZRI v0.2\n```text\nx\n```\n").empty());
}

TEST_CASE("lint reports unclosed fence") {
    const std::vector<std::string> expected{"line 2: unclosed code fence"};
    CHECK(lint_manifesto("# AZRI v0.2\n```azri\nx\n") == expected);
}

TEST_CASE("lint requires v0.2") {
    const std::vector<std::string> expected{"manifesto version must be v0.2"};
    CHECK(lint_manifesto("# AZRI v0.1\n") == expected);
}

TEST_CASE("lint accepts CRLF and BOM") {
    CHECK(lint_manifesto("\xEF\xBB\xBF# AZRI v0.2\r\n```azri\r\nx\r\n```\r\n").empty());
}

TEST_CASE("the repository manifesto is clean") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/AZRI_MANIFESTO.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::vector<std::string> problems = lint_manifesto(content);
    CHECK(problems.empty());
    for (const std::string& problem : problems) {
        MESSAGE(problem);
    }
}

TEST_CASE("the English manifesto is clean") {
    std::ifstream in(AZRI_SOURCE_DIR "/Docs/AZRI_MANIFESTO.en.md", std::ios::binary);
    REQUIRE(in.is_open());
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::vector<std::string> problems = lint_manifesto(content);
    CHECK(problems.empty());
    for (const std::string& problem : problems) {
        MESSAGE(problem);
    }
}
