#include <algorithm>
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

// A NUL ends the path the system sees, so the call would act on another file than the
// one named: every file built-in answers such a path Error(Other), file_exists false.
bool holds_nul(const std::string& path) {
    return path.find('\0') != std::string::npos;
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

// read_text_file and read_file_bytes (STD-2): the whole file, checked as UTF-8 only when
// `utf8`; the same path checks and IoError results either way.
Value read_file(const std::string& path, bool utf8) {
    if (holds_nul(path)) {
        return io_error(ir::kIoOtherTag);
    }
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
    if (utf8 && !is_valid_utf8(text)) {
        return io_error(ir::kIoInvalidUtf8Tag);
    }
    return ok_value(make_string(std::move(text)));
}

}  // namespace

Value io_error_result(std::uint32_t tag) {
    return io_error(tag);
}

Value read_text_file(const std::string& path) {
    return read_file(path, true);
}

Value read_file_bytes(const std::string& path) {
    return read_file(path, false);
}

Value write_text_file(const std::string& path, const std::string& text) {
    if (holds_nul(path)) {
        return io_error(ir::kIoOtherTag);
    }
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

bool valid_utf8(std::string_view text) {
    return is_valid_utf8(text);
}

std::uint32_t io_error_tag_of(std::error_code error) {
    if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory) {
        return ir::kIoNotFoundTag;
    }
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted) {
        return ir::kIoPermissionDeniedTag;
    }
    return ir::kIoOtherTag;
}

// The io.fs built-ins of STD-1 (reference §4.6). Each looks at its path first, so a
// missing one is NotFound and an existing directory where a file belongs Other on every
// platform, whatever the system call would report; only the call itself maps its error.
namespace {

namespace fs = std::filesystem;

Value unit_result(std::error_code error) {
    return error ? io_error(io_error_tag_of(error)) : ok_value(make_unit());
}

// The Error of a lookup (symlink_status or status) of type `type`: NotFound when nothing
// is there, the mapped `error` when the lookup failed; nullopt when something is there.
std::optional<Value> lookup_failure(fs::file_type type, std::error_code error) {
    if (type == fs::file_type::not_found) {
        return io_error(ir::kIoNotFoundTag);
    }
    if (type == fs::file_type::none) {
        return io_error(io_error_tag_of(error));
    }
    return std::nullopt;
}

Value file_exists(const fs::path& file) {
    std::error_code ignored;  // a failed lookup is no file
    return make_bool(fs::exists(file, ignored));
}

Value remove_file(const fs::path& file) {
    std::error_code error;
    const fs::file_type type = fs::symlink_status(file, error).type();
    if (std::optional<Value> failure = lookup_failure(type, error)) {
        return std::move(*failure);
    }
    if (type == fs::file_type::directory) {
        return io_error(ir::kIoOtherTag);
    }
    error.clear();
    fs::remove(file, error);
    return unit_result(error);
}

// Replaces an existing file `to`: rename(2) does on POSIX, MoveFileExW with
// MOVEFILE_REPLACE_EXISTING on Windows.
Value rename_file(const fs::path& from, const fs::path& to) {
    std::error_code error;
    const fs::file_type type = fs::symlink_status(from, error).type();
    if (std::optional<Value> failure = lookup_failure(type, error)) {
        return std::move(*failure);
    }
    error.clear();
    fs::rename(from, to, error);
    return unit_result(error);
}

Value append_text_file(const fs::path& file, const std::string& text) {
    std::error_code ignored;
    if (fs::is_directory(file, ignored)) {
        return io_error(ir::kIoOtherTag);
    }
    errno = 0;
    std::ofstream out(file, std::ios::binary | std::ios::app);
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

// One level: the parent must exist (NotFound), `dir` must not (Other).
Value create_dir(const fs::path& dir) {
    std::error_code error;
    const fs::file_type type = fs::symlink_status(dir, error).type();
    if (type == fs::file_type::none) {
        return io_error(io_error_tag_of(error));
    }
    if (type != fs::file_type::not_found) {
        return io_error(ir::kIoOtherTag);
    }
    error.clear();
    if (!fs::create_directory(dir, error) && !error) {
        return io_error(ir::kIoOtherTag);  // another process made it in between
    }
    return unit_result(error);
}

// A directory entry's name as UTF-8; nullopt when it has none (a POSIX name that is no
// UTF-8, a Windows name that is no UTF-16).
std::optional<std::string> utf8_name(const fs::path& name) {
    try {
        const std::u8string bytes = name.u8string();
        std::string text(bytes.begin(), bytes.end());
        if (is_valid_utf8(text)) {
            return text;
        }
    } catch (const std::system_error&) {
        // the conversion from UTF-16 failed: no UTF-8 form
    }
    return std::nullopt;
}

// The entry names, sorted bytewise; directory_iterator never yields `.` or `..`.
Value list_dir(const fs::path& dir) {
    std::error_code error;
    const fs::file_type type = fs::status(dir, error).type();
    if (std::optional<Value> failure = lookup_failure(type, error)) {
        return std::move(*failure);
    }
    if (type != fs::file_type::directory) {
        return io_error(ir::kIoOtherTag);
    }
    error.clear();
    std::vector<std::string> names;
    bool invalid = false;
    for (fs::directory_iterator entry(dir, error), end; !error && entry != end;
         entry.increment(error)) {
        std::optional<std::string> name = utf8_name(entry->path().filename());
        invalid = invalid || !name;
        if (name) {
            names.push_back(std::move(*name));
        }
    }
    if (error) {
        return io_error(io_error_tag_of(error));
    }
    if (invalid) {
        return io_error(ir::kIoInvalidUtf8Tag);
    }
    std::sort(names.begin(), names.end());
    std::vector<Value> items;
    items.reserve(names.size());
    for (std::string& name : names) {
        items.push_back(make_string(std::move(name)));
    }
    return ok_value(make_vector(std::move(items)));
}

}  // namespace

Value file_builtin(const ir::Instruction& instruction, Value* operands) {
    using ir::Builtin;
    if (holds_nul(view(operands[0]).text()) ||
        (instruction.builtin == Builtin::rename_file && holds_nul(view(operands[1]).text()))) {
        return instruction.builtin == Builtin::file_exists ? make_bool(false)
                                                           : io_error(ir::kIoOtherTag);
    }
    const fs::path path = to_path(view(operands[0]).text());
    switch (instruction.builtin) {
        case Builtin::file_exists:
            return file_exists(path);
        case Builtin::remove_file:
            return remove_file(path);
        case Builtin::rename_file:
            return rename_file(path, to_path(view(operands[1]).text()));
        case Builtin::append_text_file:
            return append_text_file(path, view(operands[1]).text());
        case Builtin::create_dir:
            return create_dir(path);
        case Builtin::list_dir:
            return list_dir(path);
        default:
            fault("not an io.fs built-in");
    }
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
        case Builtin::write_stdout:
        case Builtin::write_stderr: {  // STD-2: the bytes exactly, no LF added
            const Value data = pop();
            const std::string& bytes = view(data).text();
            (in.builtin == Builtin::write_stdout ? out_ : err_)
                .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            return push(make_unit());
        }
        case Builtin::read_text_file:
        case Builtin::read_file_bytes: {
            const Value path = pop();
            const std::string& name = view(path).text();
            return push(in.builtin == Builtin::read_text_file ? read_text_file(name)
                                                              : read_file_bytes(name));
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
        case Builtin::read_stdin:
        case Builtin::read_stdin_bytes: {
            // Only the first call of either reads the input; a later one, or a run
            // without a reader (a test case, an embedding), reads an empty one (§4.6).
            std::optional<std::string> bytes = std::string();
            if (!std::exchange(stdin_read_, true) && hooks_.read_stdin) {
                bytes = hooks_.read_stdin();
            }
            if (in.builtin == Builtin::read_stdin_bytes) {  // STD-2: a failed read is empty
                return push(make_string(bytes ? std::move(*bytes) : std::string()));
            }
            return push(stdin_result(std::move(bytes)));
        }
        case Builtin::wide_from: {  // Int256.from, UInt256.from (vm_wide.cpp)
            const Value value = pop();
            return push(wide_builtin(in, &value));
        }
        default: {
            if (in.builtin <= Builtin::wide_from) {
                fault("not a host built-in");
            }
            // STD-1 (float_sqrt to list_dir): its operands off this frame, written order,
            // then stdlib_builtin (vm_stdlib.cpp). None takes more than two.
            std::array<Value, 2> operands;
            const std::uint32_t count = builtin_operands(in.builtin);
            if (count > operands.size()) {
                fault("a built-in with more operands than its host call holds");
            }
            for (std::uint32_t index = count; index-- > 0;) {
                operands[index] = pop();
            }
            return push(stdlib_builtin(in, operands.data()));
        }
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
