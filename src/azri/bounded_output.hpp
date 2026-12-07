#pragma once

#include <cstddef>
#include <cstdint>
#include <ios>
#include <ostream>
#include <streambuf>
#include <string>

namespace azri {

// [proposal] What `run` and `test` return through `azri mcp` keeps at most this
// many bytes of each of stdout and stderr (Docs/reference/azri-mcp.md §8).
inline constexpr std::size_t kMaxRunOutputBytes = 16'384;

namespace bounded_output_detail {

// Stores the first `cap` bytes written and only counts the rest. A write never
// fails, so the program keeps running and its exit code is unchanged; nothing is
// allocated beyond `cap`.
class CappedBuffer final : public std::streambuf {
public:
    explicit CappedBuffer(std::size_t cap) : cap_(cap) {}

    const std::string& kept() const { return kept_; }
    std::uint64_t total() const { return total_; }

protected:
    int_type overflow(int_type ch) override;
    std::streamsize xsputn(const char* data, std::streamsize count) override;

private:
    void store(const char* data, std::size_t count);

    std::size_t cap_;
    std::string kept_;
    std::uint64_t total_ = 0;
};

}  // namespace bounded_output_detail

// An output stream that keeps at most `cap` bytes and counts the rest.
class BoundedOutput {
public:
    explicit BoundedOutput(std::size_t cap = kMaxRunOutputBytes) : buffer_(cap), stream_(&buffer_) {}
    BoundedOutput(const BoundedOutput&) = delete;
    BoundedOutput& operator=(const BoundedOutput&) = delete;

    std::ostream& stream() { return stream_; }
    bool empty() const { return buffer_.total() == 0; }

    // Everything written when it fits. Otherwise the kept bytes cut back to a
    // UTF-8 sequence boundary, an LF when they do not end in one, and the line
    // `... <n> more bytes not shown`, where n counts every byte written but not
    // shown (the cut partial sequence included, the added LF not).
    std::string text() const;

private:
    bounded_output_detail::CappedBuffer buffer_;
    std::ostream stream_;
};

}  // namespace azri
