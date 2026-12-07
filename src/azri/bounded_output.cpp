#include "azri/bounded_output.hpp"

#include <algorithm>

namespace azri {

namespace {

bool is_continuation(unsigned char byte) { return (byte & 0xC0u) == 0x80u; }

// The length of the UTF-8 sequence `lead` starts; 1 for ASCII and invalid bytes.
std::size_t sequence_length(unsigned char lead) {
    if ((lead & 0xE0u) == 0xC0u) {
        return 2;
    }
    if ((lead & 0xF0u) == 0xE0u) {
        return 3;
    }
    if ((lead & 0xF8u) == 0xF0u) {
        return 4;
    }
    return 1;
}

// The size of `text` cut back so it does not end inside a multi-byte sequence.
std::size_t utf8_boundary(const std::string& text) {
    const std::size_t size = text.size();
    std::size_t lead = size;
    while (lead > 0 && size - lead < 4) {
        --lead;
        const auto byte = static_cast<unsigned char>(text[lead]);
        if (!is_continuation(byte)) {
            return lead + sequence_length(byte) > size ? lead : size;
        }
    }
    return size;
}

}  // namespace

namespace bounded_output_detail {

void CappedBuffer::store(const char* data, std::size_t count) {
    total_ += count;
    const std::size_t kept = std::min(cap_ - kept_.size(), count);
    if (kept == 0) {
        return;
    }
    if (kept_.capacity() < cap_) {
        kept_.reserve(cap_);
    }
    kept_.append(data, kept);
}

CappedBuffer::int_type CappedBuffer::overflow(int_type ch) {
    if (!traits_type::eq_int_type(ch, traits_type::eof())) {
        const char byte = traits_type::to_char_type(ch);
        store(&byte, 1);
    }
    return traits_type::not_eof(ch);
}

std::streamsize CappedBuffer::xsputn(const char* data, std::streamsize count) {
    if (count <= 0) {
        return 0;
    }
    store(data, static_cast<std::size_t>(count));
    return count;
}

}  // namespace bounded_output_detail

std::string BoundedOutput::text() const {
    const std::string& kept = buffer_.kept();
    if (buffer_.total() == kept.size()) {
        return kept;
    }
    const std::size_t shown = utf8_boundary(kept);
    std::string out = kept.substr(0, shown);
    if (!out.empty() && out.back() != '\n') {
        out += '\n';
    }
    out += "... " + std::to_string(buffer_.total() - shown) + " more bytes not shown\n";
    return out;
}

}  // namespace azri
