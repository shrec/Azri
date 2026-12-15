#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/vm.hpp"

// The text operations of reference §4.6, byte-wise on UTF-8: split, contains,
// starts_with, ends_with, find, trim and List<String>.join. A receiver may
// arrive as an address, so every operand is read through `view`.
namespace azri::vm_detail {

namespace {

using ir::Builtin;
using ir::Num;

constexpr std::string_view kEmptySeparator = "AZ-P0011";

Value pop(std::vector<Value>& stack) {
    if (stack.empty()) {
        fault("a text built-in without its operands");
    }
    Value out = std::move(stack.back());
    stack.pop_back();
    return out;
}

// ASCII space, tab, CR and LF only.
bool is_blank(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

// s.trim(). A receiver without blanks at either end is returned as it is (its
// cell shared, copy on write); one this instruction owns alone
// (Value::text_alone, never an address) is cut in place; otherwise the trimmed
// bytes are copied into a new cell, as before.
Value trim(Value receiver) {
    const std::string& text = view(receiver).text();
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && is_blank(text[first])) {
        ++first;
    }
    while (last > first && is_blank(text[last - 1])) {
        --last;
    }
    if (first == 0 && last == text.size()) {
        return view(receiver);
    }
    if (first == last) {
        return make_text({});
    }
    if (std::string* own = receiver.text_alone()) {
        own->erase(last);
        own->erase(0, first);
        return receiver;
    }
    return make_text(std::string_view(text).substr(first, last - first));
}

// The pieces between non-overlapping occurrences, scanned left to right; n
// occurrences give n + 1 pieces, empty ones kept. The pieces and the list are
// written straight into their cells (recycled ones while a run recycles).
Value split(const std::string& text, const std::string& separator, Span span) {
    if (separator.empty()) {
        raise_panic(kEmptySeparator, span);
    }
    Value out = make_vector({});
    std::vector<Value>& pieces = out.items_mut();
    const std::string_view whole(text);
    std::size_t start = 0;
    for (;;) {
        const std::size_t at = text.find(separator, start);
        if (at == std::string::npos) {
            break;
        }
        pieces.push_back(make_text(whole.substr(start, at - start)));
        start = at + separator.size();
    }
    pieces.push_back(make_text(whole.substr(start)));
    return out;
}

// The joined text is written straight into the result's cell, sized once.
Value join(const Value& vector, const std::string& separator) {
    const std::vector<Value>& items = vector.items();
    std::size_t length = 0;
    for (std::size_t index = 0; index < items.size(); ++index) {
        length += (index != 0 ? separator.size() : 0) + view(items[index]).text().size();
    }
    Value out = make_text({});
    if (length == 0) {
        return out;
    }
    std::string& joined = out.text_mut();
    joined.reserve(length);
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != 0) {
            joined += separator;
        }
        joined += view(items[index]).text();
    }
    return out;
}

Value find(const std::string& text, const std::string& part) {
    const std::size_t at = text.find(part);
    if (at == std::string::npos) {
        return make_none();
    }
    return make_some(make_signed(Num::int64, static_cast<std::int64_t>(at)));
}

}  // namespace

Value text_builtin(const ir::Instruction& instruction, std::vector<Value>& stack) {
    if (instruction.builtin == Builtin::string_trim) {
        return trim(pop(stack));
    }
    const Value argument = pop(stack);
    const Value receiver = pop(stack);
    const std::string& other = view(argument).text();
    if (instruction.builtin == Builtin::vector_join) {
        return join(view(receiver), other);
    }
    const std::string& text = view(receiver).text();
    switch (instruction.builtin) {
        case Builtin::string_split:
            return split(text, other, instruction.span);
        case Builtin::string_contains:
            return make_bool(text.find(other) != std::string::npos);
        case Builtin::string_starts_with:
            return make_bool(text.starts_with(other));
        case Builtin::string_ends_with:
            return make_bool(text.ends_with(other));
        case Builtin::string_find:
            return find(text, other);
        default:
            fault("unknown text built-in");
    }
}

}  // namespace azri::vm_detail
