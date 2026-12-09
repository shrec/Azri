#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/vm.hpp"

// The host file built-ins of reference §4.6: read_text_file and write_text_file.
namespace azri::vm_detail {

namespace {

bool is_valid_utf8(std::string_view text) {
    static constexpr std::array<std::uint32_t, 5> kSmallest{0, 0, 0x80, 0x800, 0x10000};
    std::size_t index = 0;
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        std::size_t length = 1;
        std::uint32_t code = lead;
        if (lead >= 0x80U) {
            if ((lead & 0xE0U) == 0xC0U) {
                length = 2;
                code = lead & 0x1FU;
            } else if ((lead & 0xF0U) == 0xE0U) {
                length = 3;
                code = lead & 0x0FU;
            } else if ((lead & 0xF8U) == 0xF0U) {
                length = 4;
                code = lead & 0x07U;
            } else {
                return false;
            }
            if (index + length > text.size()) {
                return false;
            }
            for (std::size_t k = 1; k < length; ++k) {
                const auto next = static_cast<unsigned char>(text[index + k]);
                if ((next & 0xC0U) != 0x80U) {
                    return false;
                }
                code = (code << 6U) | (next & 0x3FU);
            }
            if (code < kSmallest[length] || code > 0x10FFFFU ||
                (code >= 0xD800U && code <= 0xDFFFU)) {
                return false;
            }
        }
        index += length;
    }
    return true;
}

// Paths are UTF-8 on every platform; std::filesystem converts them on Windows.
std::filesystem::path to_path(const std::string& text) {
    std::u8string bytes;
    bytes.reserve(text.size());
    for (const char c : text) {
        bytes.push_back(static_cast<char8_t>(c));
    }
    return std::filesystem::path(bytes);
}

Value io_error(std::uint32_t tag) {
    std::vector<Value> payload;
    payload.push_back(make_aggregate(tag, {}));
    return make_aggregate(ir::kErrorTag, std::move(payload));
}

// The failed open reports its cause through errno on every supported C library.
std::uint32_t io_error_tag(int code) {
    if (code == ENOENT || code == ENOTDIR) {
        return ir::kIoNotFoundTag;
    }
    if (code == EACCES || code == EPERM) {
        return ir::kIoPermissionDeniedTag;
    }
    return ir::kIoOtherTag;
}

Value ok_value(Value value) {
    std::vector<Value> payload;
    payload.push_back(std::move(value));
    return make_aggregate(ir::kOkTag, std::move(payload));
}

}  // namespace

Value read_text_file(const std::string& path) {
    const std::filesystem::path file = to_path(path);
    std::error_code ignored;
    if (std::filesystem::is_directory(file, ignored)) {
        return io_error(ir::kIoOtherTag);
    }
    errno = 0;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return io_error(io_error_tag(errno));
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return io_error(ir::kIoOtherTag);
    }
    if (!is_valid_utf8(text)) {
        return io_error(ir::kIoInvalidUtf8Tag);
    }
    return ok_value(make_string(std::move(text)));
}

Value write_text_file(const std::string& path, const std::string& text) {
    errno = 0;
    std::ofstream out(to_path(path), std::ios::binary | std::ios::trunc);
    if (!out) {
        return io_error(io_error_tag(errno));
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return io_error(ir::kIoOtherTag);
    }
    return ok_value(make_unit());
}

}  // namespace azri::vm_detail
