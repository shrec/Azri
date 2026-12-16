#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "azri/vm.hpp"
#include "azri/vm_internal.hpp"

// The host built-ins of reference §4.6: read_text_file, write_text_file and
// read_stdin, and Machine::host_builtin, which runs every host built-in.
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

Value stdin_result(std::optional<std::string> bytes) {
    if (!bytes) {
        return io_error(ir::kIoOtherTag);
    }
    if (!is_valid_utf8(*bytes)) {
        return io_error(ir::kIoInvalidUtf8Tag);
    }
    return ok_value(make_string(std::move(*bytes)));
}

constexpr std::int64_t kMaxExitCode = 255;  // `exit(code:)`, reference §6.1

// The host built-ins, `print` and the ones after it (Machine::step sends them here;
// moved from vm.cpp in VM-10 to keep it within the size limit). They take their
// operands through Machine::pop and top, which stop at the frame's base. wide_from
// is value-level but last in ir::Builtin (image numbering), so it runs here too.
void Machine::host_builtin(const ir::Instruction& in) {
    using ir::Builtin;
    switch (in.builtin) {
        case Builtin::print:
        case Builtin::print_error: {
            const Value text = pop();
            (in.builtin == Builtin::print ? out_ : err_) << view(text).text() << '\n';
            return push(make_unit());
        }
        case Builtin::read_text_file: {
            const Value path = pop();
            return push(read_text_file(view(path).text()));
        }
        case Builtin::write_text_file: {
            const Value text = pop();
            const Value path = pop();
            return push(write_text_file(view(path).text(), view(text).text()));
        }
        case Builtin::args: {
            std::vector<Value> list;
            list.reserve(args_.size());
            for (const std::string_view arg : args_) {
                list.push_back(make_string(std::string(arg)));
            }
            return push(make_vector(std::move(list)));
        }
        case Builtin::panic: {
            const Value message = pop();
            throw Panic{"AZ-P0006", view(message).text(), in.span};
        }
        case Builtin::exit: {
            const Value& code = view(top());
            if (code.kind() != Value::Kind::int32) {
                fault("exit needs an Int32 code");
            }
            if (code.integer() < 0 || code.integer() > kMaxExitCode) {
                raise_panic("AZ-P0014", in.span);
            }
            throw Exit{static_cast<int>(code.integer())};
        }
        case Builtin::read_stdin: {
            // Only the first call reads the input; a later one, or a run without a
            // reader (a test case, an embedding), reads an empty one (§4.6).
            std::optional<std::string> bytes = std::string();
            if (!std::exchange(stdin_read_, true) && hooks_.read_stdin) {
                bytes = hooks_.read_stdin();
            }
            return push(stdin_result(std::move(bytes)));
        }
        case Builtin::wide_from: {  // Int256.from, UInt256.from (vm_wide.cpp)
            const Value value = pop();
            return push(wide_builtin(in, &value));
        }
        default:
            fault("not a host built-in");
    }
}

}  // namespace azri::vm_detail

namespace azri {

std::optional<std::string> read_process_stdin() {
#ifdef _WIN32
    const int descriptor = _fileno(stdin);
    if (descriptor < 0) {
        return std::string();  // a process started without a standard input
    }
    // Binary mode, as read_text_file opens a file: the C runtime neither turns CRLF
    // into LF nor ends the input at Ctrl-Z.
    if (_setmode(descriptor, _O_BINARY) == -1) {
        return errno == EBADF ? std::optional<std::string>(std::string()) : std::nullopt;
    }
#endif
    std::string bytes;
    std::array<char, 65536> buffer{};
    errno = 0;
    for (;;) {
        const std::size_t count = std::fread(buffer.data(), 1, buffer.size(), stdin);
        bytes.append(buffer.data(), count);
        if (count < buffer.size()) {
            break;  // fread fills the whole buffer unless the input ended or failed
        }
    }
    if (std::ferror(stdin) != 0) {
        // A closed descriptor is an empty standard input; any other failure is reported.
        return errno == EBADF ? std::optional<std::string>(std::string()) : std::nullopt;
    }
    return bytes;
}

}  // namespace azri
