// Tests of the FIND/REPLACE edit blocks of brownfield references
// (bench/ai/edits.hpp).

#include <optional>
#include <string>
#include <string_view>

#include <doctest.h>

#include "ai/edits.hpp"

namespace {

using azri::ai::apply_edits;

const std::string text = "alpha\nbeta\ngamma\n";

// The reason `edits` are refused on `text`.
std::string refused(std::string_view edits) {
    std::string error;
    const std::optional<std::string> edited = apply_edits(text, edits, &error);
    CHECK_FALSE(edited.has_value());
    CHECK_FALSE(error.empty());
    return error;
}

}  // namespace

TEST_CASE("an edit block replaces the exact FIND lines") {
    std::string error;
    const std::optional<std::string> edited = apply_edits(text,
                                                          "<<<<<<< FIND\n"
                                                          "beta\n"
                                                          "=======\n"
                                                          "BETA 1\n"
                                                          "BETA 2\n"
                                                          ">>>>>>> REPLACE\n",
                                                          &error);
    REQUIRE_MESSAGE(edited.has_value(), error);
    CHECK(*edited == "alpha\nBETA 1\nBETA 2\ngamma\n");
}

TEST_CASE("blocks apply in order, separated by empty lines; an empty REPLACE deletes") {
    std::string error;
    const std::optional<std::string> edited = apply_edits(text,
                                                          "\n"
                                                          "<<<<<<< FIND\n"
                                                          "alpha\n"
                                                          "beta\n"
                                                          "=======\n"
                                                          "first\n"
                                                          ">>>>>>> REPLACE\n"
                                                          "\n"
                                                          "\n"
                                                          "<<<<<<< FIND\n"
                                                          "first\n"
                                                          "=======\n"
                                                          ">>>>>>> REPLACE\n",
                                                          &error);
    REQUIRE_MESSAGE(edited.has_value(), error);
    CHECK(*edited == "gamma\n");
}

TEST_CASE("a FIND text that is missing or present twice is refused") {
    CHECK(refused("<<<<<<< FIND\ndelta\n=======\nx\n>>>>>>> REPLACE\n") ==
          "block 1 (line 1): FIND text not found");
    // A FIND is whole lines: `alph` without its line end does not match `alpha\n`.
    CHECK(refused("<<<<<<< FIND\nalph\n=======\nx\n>>>>>>> REPLACE\n") ==
          "block 1 (line 1): FIND text not found");
    std::string error;
    const std::optional<std::string> twice =
        apply_edits("same\nsame\n", "<<<<<<< FIND\nsame\n=======\nx\n>>>>>>> REPLACE\n", &error);
    CHECK_FALSE(twice.has_value());
    CHECK(error == "block 1 (line 1): FIND text occurs more than once");
    // The second block sees the result of the first.
    CHECK(refused("<<<<<<< FIND\nbeta\n=======\nalpha\n>>>>>>> REPLACE\n"
                  "<<<<<<< FIND\nalpha\n=======\nx\n>>>>>>> REPLACE\n") ==
          "block 2 (line 6): FIND text occurs more than once");
}

TEST_CASE("bad markers and text between blocks are refused") {
    CHECK(refused("<<<<<<< FIN\nbeta\n=======\nx\n>>>>>>> REPLACE\n").find("line 1: expected") == 0);
    CHECK(refused("<<<<<<< FIND \nbeta\n=======\nx\n>>>>>>> REPLACE\n").find("line 1: expected") ==
          0);
    CHECK(refused("<<<<<<< FIND\nbeta\n======\nx\n>>>>>>> REPLACE\n").find("unexpected marker") !=
          std::string::npos);
    CHECK(refused("<<<<<<< FIND\nbeta\n=======\nx\n") ==
          "missing '>>>>>>> REPLACE' at the end of the edits");
    CHECK(refused("<<<<<<< FIND\nbeta\n=======\nx\n>>>>>>> REPLACE\nnote\n") ==
          "line 6: expected '<<<<<<< FIND' or an empty line");
    CHECK(refused("<<<<<<< FIND\r\nbeta\r\n=======\r\nx\r\n>>>>>>> REPLACE\r\n").find("line 1") == 0);
    CHECK(refused("<<<<<<< FIND\n=======\nx\n>>>>>>> REPLACE\n") ==
          "line 1: the FIND part is empty");
    CHECK(refused("") == "no edit block");
    CHECK(refused("\n\n") == "no edit block");
}

TEST_CASE("a FIND matches whole lines only, never inside a line") {
    // `pha` occurs only inside `alpha`, so it is not found.
    CHECK(refused("<<<<<<< FIND\npha\n=======\nx\n>>>>>>> REPLACE\n") ==
          "block 1 (line 1): FIND text not found");
    // `beta` also ends the line `alphabeta`; only the whole line counts.
    std::string error;
    const std::optional<std::string> edited = apply_edits(
        "alphabeta\nbeta\n", "<<<<<<< FIND\nbeta\n=======\nx\n>>>>>>> REPLACE\n", &error);
    REQUIRE_MESSAGE(edited.has_value(), error);
    CHECK(*edited == "alphabeta\nx\n");
}
