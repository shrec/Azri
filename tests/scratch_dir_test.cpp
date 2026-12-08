// Tests of the shared scratch-directory helper (tests/scratch_dir.hpp): every fixture
// instance owns its own directory, so a directory still pending deletion from an
// earlier fixture can never fail the next one's creation.

#include <filesystem>
#include <fstream>
#include <string>

#include <doctest.h>

#include "scratch_dir.hpp"

namespace fs = std::filesystem;

TEST_CASE("two scratch directories of the same test name differ, both exist, both vanish") {
    fs::path first_path;
    fs::path second_path;
    {
        const azri_test::ScratchDir first("scratch_dir_test");
        const azri_test::ScratchDir second("scratch_dir_test");
        first_path = first.path();
        second_path = second.path();
        CHECK(first_path != second_path);
        CHECK(fs::is_directory(first_path));
        CHECK(fs::is_directory(second_path));
        CHECK(first_path.parent_path() == second_path.parent_path());
        CHECK(first_path.parent_path().filename() == ".scratch");
        // Files in one do not appear in the other.
        std::ofstream(first_path / "only-here.txt") << "x";
        CHECK(fs::exists(first_path / "only-here.txt"));
        CHECK_FALSE(fs::exists(second_path / "only-here.txt"));
    }
    CHECK_FALSE(fs::exists(first_path));
    CHECK_FALSE(fs::exists(second_path));
}

TEST_CASE("a scratch directory name is the test name, the process id and a counter") {
    const azri_test::ScratchDir scratch("scratch_dir_test");
    const std::string name = scratch.path().filename().string();
    CHECK(name.starts_with("scratch_dir_test-"));
    // `<test>-<pid>-<counter>`: two dashes after the test name's own none.
    CHECK(name.find('-') != name.rfind('-'));
}

TEST_CASE("a later scratch directory is created again after an earlier one was removed") {
    fs::path earlier;
    {
        const azri_test::ScratchDir scratch("scratch_dir_test");
        earlier = scratch.path();
    }
    const azri_test::ScratchDir later("scratch_dir_test");
    CHECK(later.path() != earlier);  // a removed name is never reused in this process
    CHECK(fs::is_directory(later.path()));
}
