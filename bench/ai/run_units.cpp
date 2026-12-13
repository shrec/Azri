// The units of `run`: resume and the worker threads (run_units.hpp). Moved unchanged from
// azri_ai_bench.cpp so that task, chain and suite units share them.

#include "run_units.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include "files.hpp"
#include "sanitize.hpp"
#include "tasks.hpp"

namespace azri::ai {

std::optional<RecordedRuns> read_run_results(const std::filesystem::path& results,
                                             std::ostream& err) {
    const std::string shown = display_path(results);
    std::error_code error;
    std::string text;
    if (std::filesystem::exists(results, error)) {
        const std::optional<std::string> bytes = read_file(results);
        if (!bytes) {
            err << "invalid " << shown << ": cannot read the file\n";
            return std::nullopt;
        }
        text = *bytes;
    }
    RecordedRuns recorded = read_recorded(text);
    for (const std::string& line : recorded.errors) {
        err << "invalid " << shown << ": " << line << '\n';
    }
    if (!recorded.errors.empty()) {
        return std::nullopt;
    }
    if (recorded.torn_line) {
        err << "note " << shown << ": line " << *recorded.torn_line
            << " has no final LF (an interrupted append) and is run again\n";
        std::filesystem::resize_file(results, recorded.keep_bytes, error);
        if (error) {
            err << "invalid " << shown << ": cannot cut the torn line: " << error.message() << '\n';
            return std::nullopt;
        }
    }
    if (results.has_parent_path()) {
        std::filesystem::create_directories(results.parent_path(), error);
    }
    return recorded;
}

bool run_units(std::size_t count, const std::filesystem::path& results, std::size_t jobs,
               const UnitWork& unit, std::ostream& out, std::ostream& err) {
    std::ofstream file(results, std::ios::binary | std::ios::app);
    if (!file) {
        err << "invalid " << display_path(results) << ": cannot open for appending\n";
        return false;
    }
    std::mutex mutex;
    bool ok = true;
    std::atomic<std::size_t> next{0};
    const Emit emit = [&](const RunRecord& record) {
        const std::string line = sanitized_record_json(record) + "\n";
        const std::lock_guard<std::mutex> lock(mutex);
        file.write(line.data(), static_cast<std::streamsize>(line.size()));
        file.flush();
        if (!file) {
            ok = false;
            err << "invalid " << display_path(results) << ": cannot append " << record.key << '\n';
        }
        out << progress_line(record) << std::flush;
    };
    const auto work = [&] {
        for (std::size_t index = next.fetch_add(1); index < count; index = next.fetch_add(1)) {
            if (const std::optional<std::string> reason = unit(index, emit)) {
                const std::lock_guard<std::mutex> lock(mutex);
                ok = false;
                err << "invalid " << *reason << '\n';
            }
        }
    };
    {
        const std::size_t threads = std::min(jobs, count);
        std::vector<std::jthread> helpers;
        for (std::size_t helper = 1; helper < threads; ++helper) {
            helpers.emplace_back(work);
        }
        work();
    }  // the helpers join here
    return ok;
}

}  // namespace azri::ai
