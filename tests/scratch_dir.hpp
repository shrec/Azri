// Shared test helper: one unique scratch directory per fixture instance.
//
// A fixed `.scratch/<test>` directory can still be pending deletion on Windows
// (from the previous fixture or run) when the next fixture creates it, which makes
// `create_directories` throw `Access is denied`. Each ScratchDir therefore owns
// `<source>/.scratch/<test>-<process id>-<counter>`: the counter is atomic per
// process and the process id separates concurrently running test processes, so no
// two instances ever share a directory. The directory is created on construction
// and removed with its files on destruction (removal errors ignored, never thrown).

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace azri_test {

class ScratchDir {
public:
    // `test` names the test file; `source_dir` is the source tree root.
    explicit ScratchDir(std::string_view test,
                        std::filesystem::path source_dir = std::filesystem::path(AZRI_SOURCE_DIR))
        : path_(make_path(test, std::move(source_dir))) {
        std::filesystem::create_directories(path_);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    ~ScratchDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    const std::filesystem::path& path() const { return path_; }

private:
    static std::uint64_t process_id() {
#ifdef _WIN32
        return static_cast<std::uint64_t>(_getpid());
#else
        return static_cast<std::uint64_t>(::getpid());
#endif
    }

    static std::filesystem::path make_path(std::string_view test, std::filesystem::path root) {
        static std::atomic<std::uint64_t> counter{0};
        const std::uint64_t id = counter.fetch_add(1);
        return root / ".scratch" /
               (std::string(test) + "-" + std::to_string(process_id()) + "-" + std::to_string(id));
    }

    std::filesystem::path path_;
};

}  // namespace azri_test
