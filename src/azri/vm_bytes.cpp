#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "azri/vm.hpp"

// The Bytes built-ins of reference §4.6 (STD-2) that the String ones do not cover:
// push, from_list, to_list and to_utf8. A Bytes is a String cell holding any bytes, so
// length, slice, `b[i]`, concat, clone, contains, find, `==`, ordering and the
// Dictionary key hash are the String operations, and only to_utf8 validates UTF-8.
// Machine::host_builtin pops the operands (a receiver may be an address) and
// stdlib_builtin hands them here, before any path check.
namespace azri::vm_detail {

namespace {

using ir::Builtin;
using ir::Num;

constexpr std::int64_t kMaxByte = 255;

// b.push(byte:) appends through b's address. The write path (text_mut) first gives b a
// cell of its own when the cell is shared, so the byte goes in place only into an
// unshared cell (VM-12) and no copy of b sees it. A byte outside 0..255 panics AZ-P0001,
// the code of the integer range panics.
Value push(const Value& address, const Value& byte, Span span) {
    if (address.kind() != Value::Kind::address || address.target() == nullptr ||
        address.target()->kind() != Value::Kind::string) {
        fault("push needs the address of a Bytes");
    }
    const std::int64_t value = view(byte).integer();
    if (value < 0 || value > kMaxByte) {
        throw Panic{"AZ-P0001", "byte " + std::to_string(value) + " outside 0..255", span};
    }
    address.target()->text_mut().push_back(static_cast<char>(value));
    return make_unit();
}

// Bytes.from_list(items:): Some of the bytes in order, or None when an item is outside
// 0..255.
Value from_list(const Value& list) {
    const std::vector<Value>& items = view(list).items();
    std::string bytes;
    bytes.reserve(items.size());
    for (const Value& item : items) {
        const std::int64_t value = item.integer();
        if (value < 0 || value > kMaxByte) {
            return make_none();
        }
        bytes.push_back(static_cast<char>(value));
    }
    return make_some(make_string(std::move(bytes)));
}

// b.to_list(): one Int64 0..255 per byte, in order.
Value to_list(const std::string& bytes) {
    std::vector<Value> items;
    items.reserve(bytes.size());
    for (const char byte : bytes) {
        items.push_back(make_signed(Num::int64, static_cast<unsigned char>(byte)));
    }
    return make_vector(std::move(items));
}

}  // namespace

Value bytes_builtin(const ir::Instruction& instruction, Value* operands) {
    switch (instruction.builtin) {
        case Builtin::bytes_push:
            return push(operands[0], operands[1], instruction.span);
        case Builtin::bytes_from_list:
            return from_list(operands[0]);
        case Builtin::bytes_to_list:
            return to_list(view(operands[0]).text());
        case Builtin::bytes_to_utf8: {
            // The Some shares b's cell (copy on write): no byte is copied.
            const Value& bytes = view(operands[0]);
            return valid_utf8(bytes.text()) ? make_some(bytes) : make_none();
        }
        default:
            fault("not a Bytes built-in");
    }
}

}  // namespace azri::vm_detail
