#include "azri/vm_flow.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "azri/json.hpp"

// The instruction-flow counter of the VM (VM-2): counting, names and the report.
namespace azri {

namespace {

using ir::Builtin;
using ir::Op;

template <typename Enum>
struct Named {
    Enum value;
    std::string_view name;
};

// True when entry i names enumerator i for every i: the table has one named entry per
// enumerator, in enumerator order. A missing entry is value-initialized (empty name).
template <typename Enum, std::size_t Count>
constexpr bool names_cover(const std::array<Named<Enum>, Count>& table) {
    for (std::size_t index = 0; index < Count; ++index) {
        if (static_cast<std::size_t>(table[index].value) != index || table[index].name.empty()) {
            return false;
        }
    }
    return true;
}

constexpr std::array<Named<Op>, ir::kOpCount> kOpNames{{
    {Op::push_unit, "push_unit"},
    {Op::push_bool, "push_bool"},
    {Op::push_int, "push_int"},
    {Op::push_float, "push_float"},
    {Op::push_string, "push_string"},
    {Op::load_local, "load_local"},
    {Op::move_local, "move_local"},
    {Op::bind_local, "bind_local"},
    {Op::store_local, "store_local"},
    {Op::addr_local, "addr_local"},
    {Op::addr_field, "addr_field"},
    {Op::addr_index, "addr_index"},
    {Op::deref, "deref"},
    {Op::load, "load"},
    {Op::store, "store"},
    {Op::get_field, "get_field"},
    {Op::get_index, "get_index"},
    {Op::pop, "pop"},
    {Op::dup, "dup"},
    {Op::add, "add"},
    {Op::sub, "sub"},
    {Op::mul, "mul"},
    {Op::div, "div"},
    {Op::rem, "rem"},
    {Op::neg, "neg"},
    {Op::bit_and, "bit_and"},
    {Op::bit_or, "bit_or"},
    {Op::bit_xor, "bit_xor"},
    {Op::bit_not, "bit_not"},
    {Op::shl, "shl"},
    {Op::shr, "shr"},
    {Op::eq, "eq"},
    {Op::ne, "ne"},
    {Op::lt, "lt"},
    {Op::le, "le"},
    {Op::gt, "gt"},
    {Op::ge, "ge"},
    {Op::logic_not, "logic_not"},
    {Op::jump, "jump"},
    {Op::jump_if_false, "jump_if_false"},
    {Op::and_then, "and_then"},
    {Op::or_else, "or_else"},
    {Op::make_struct, "make_struct"},
    {Op::make_variant, "make_variant"},
    {Op::make_box, "make_box"},
    {Op::branch_tag, "branch_tag"},
    {Op::unwrap_payload, "unwrap_payload"},
    {Op::scope_begin, "scope_begin"},
    {Op::scope_end, "scope_end"},
    {Op::call, "call"},
    {Op::call_builtin, "call_builtin"},
    {Op::ret, "ret"},
    {Op::require, "require"},
    {Op::ensure, "ensure"},
    {Op::expect, "expect"},
}};
static_assert(names_cover(kOpNames), "every ir::Op needs a name in kOpNames, in enumerator order");

constexpr std::array<Named<Builtin>, ir::kBuiltinCount> kBuiltinNames{{
    {Builtin::to_string, "to_string"},
    {Builtin::int64_from_int32, "int64_from_int32"},
    {Builtin::float64_from_int32, "float64_from_int32"},
    {Builtin::checked_from, "checked_from"},
    {Builtin::round_from, "round_from"},
    {Builtin::wrapping_from, "wrapping_from"},
    {Builtin::checked_add, "checked_add"},
    {Builtin::checked_sub, "checked_sub"},
    {Builtin::checked_mul, "checked_mul"},
    {Builtin::checked_div, "checked_div"},
    {Builtin::checked_rem, "checked_rem"},
    {Builtin::checked_neg, "checked_neg"},
    {Builtin::wrapping_add, "wrapping_add"},
    {Builtin::wrapping_sub, "wrapping_sub"},
    {Builtin::wrapping_mul, "wrapping_mul"},
    {Builtin::wrapping_neg, "wrapping_neg"},
    {Builtin::is_ascii_digit, "is_ascii_digit"},
    {Builtin::is_ascii_letter, "is_ascii_letter"},
    {Builtin::is_ascii_space, "is_ascii_space"},
    {Builtin::string_length, "string_length"},
    {Builtin::string_slice, "string_slice"},
    {Builtin::string_byte_at, "string_byte_at"},
    {Builtin::string_concat, "string_concat"},
    {Builtin::string_clone, "string_clone"},
    {Builtin::string_to_int, "string_to_int"},
    {Builtin::string_to_float64, "string_to_float64"},
    {Builtin::string_split, "string_split"},
    {Builtin::string_contains, "string_contains"},
    {Builtin::string_starts_with, "string_starts_with"},
    {Builtin::string_ends_with, "string_ends_with"},
    {Builtin::string_find, "string_find"},
    {Builtin::string_trim, "string_trim"},
    {Builtin::vector_empty, "vector_empty"},
    {Builtin::vector_length, "vector_length"},
    {Builtin::vector_push, "vector_push"},
    {Builtin::vector_pop, "vector_pop"},
    {Builtin::vector_join, "vector_join"},
    {Builtin::is_some, "is_some"},
    {Builtin::is_none, "is_none"},
    {Builtin::is_ok, "is_ok"},
    {Builtin::is_error, "is_error"},
    {Builtin::ok_or, "ok_or"},
    {Builtin::enum_name, "enum_name"},
    {Builtin::shared_clone, "shared_clone"},
    {Builtin::vector_insert, "vector_insert"},
    {Builtin::vector_remove_at, "vector_remove_at"},
    {Builtin::vector_clear, "vector_clear"},
    {Builtin::vector_contains, "vector_contains"},
    {Builtin::vector_index_of, "vector_index_of"},
    {Builtin::collection_clone, "collection_clone"},
    {Builtin::dictionary_empty, "dictionary_empty"},
    {Builtin::dictionary_length, "dictionary_length"},
    {Builtin::dictionary_add, "dictionary_add"},
    {Builtin::dictionary_set, "dictionary_set"},
    {Builtin::dictionary_contains_key, "dictionary_contains_key"},
    {Builtin::dictionary_remove, "dictionary_remove"},
    {Builtin::dictionary_keys, "dictionary_keys"},
    {Builtin::dictionary_clear, "dictionary_clear"},
    {Builtin::dictionary_next, "dictionary_next"},
    {Builtin::dictionary_key_at, "dictionary_key_at"},
    {Builtin::print, "print"},
    {Builtin::print_error, "print_error"},
    {Builtin::read_text_file, "read_text_file"},
    {Builtin::write_text_file, "write_text_file"},
    {Builtin::args, "args"},
    {Builtin::panic, "panic"},
    {Builtin::exit, "exit"},
    {Builtin::read_stdin, "read_stdin"},
    {Builtin::wide_from, "wide_from"},
    {Builtin::float_sqrt, "float_sqrt"},
    {Builtin::float_floor, "float_floor"},
    {Builtin::float_ceil, "float_ceil"},
    {Builtin::float_trunc, "float_trunc"},
    {Builtin::float_round, "float_round"},
    {Builtin::float_abs, "float_abs"},
    {Builtin::float_exp, "float_exp"},
    {Builtin::float_ln, "float_ln"},
    {Builtin::float_log10, "float_log10"},
    {Builtin::float_log2, "float_log2"},
    {Builtin::float_sin, "float_sin"},
    {Builtin::float_cos, "float_cos"},
    {Builtin::float_tan, "float_tan"},
    {Builtin::float_asin, "float_asin"},
    {Builtin::float_acos, "float_acos"},
    {Builtin::float_atan, "float_atan"},
    {Builtin::float_pow, "float_pow"},
    {Builtin::float_atan2, "float_atan2"},
    {Builtin::float_rem, "float_rem"},
    {Builtin::float_is_nan, "float_is_nan"},
    {Builtin::float_is_infinite, "float_is_infinite"},
    {Builtin::float_is_finite, "float_is_finite"},
    {Builtin::float_to_string_fixed, "float_to_string_fixed"},
    {Builtin::float_to_string_exponent, "float_to_string_exponent"},
    {Builtin::float_to_string_general, "float_to_string_general"},
    {Builtin::float_to_bits, "float_to_bits"},
    {Builtin::float_from_bits, "float_from_bits"},
    {Builtin::from_code_point, "from_code_point"},
    {Builtin::string_code_points, "string_code_points"},
    {Builtin::env_var, "env_var"},
    {Builtin::now_unix_millis, "now_unix_millis"},
    {Builtin::monotonic_nanos, "monotonic_nanos"},
    {Builtin::file_exists, "file_exists"},
    {Builtin::remove_file, "remove_file"},
    {Builtin::rename_file, "rename_file"},
    {Builtin::append_text_file, "append_text_file"},
    {Builtin::create_dir, "create_dir"},
    {Builtin::list_dir, "list_dir"},
    {Builtin::bytes_push, "bytes_push"},
    {Builtin::bytes_from_list, "bytes_from_list"},
    {Builtin::bytes_to_list, "bytes_to_list"},
    {Builtin::bytes_to_utf8, "bytes_to_utf8"},
    {Builtin::read_file_bytes, "read_file_bytes"},
    {Builtin::read_stdin_bytes, "read_stdin_bytes"},
    {Builtin::write_stdout, "write_stdout"},
    {Builtin::write_stderr, "write_stderr"},
    {Builtin::run_process, "run_process"},
}};
static_assert(names_cover(kBuiltinNames),
              "every ir::Builtin needs a name in kBuiltinNames, in enumerator order");

Json count_json(std::uint64_t count) {
    return Json::make_int(static_cast<std::int64_t>(count));
}

// {name: count} for the non-zero counts, in index order.
template <typename Enum>
Json counts_object(const std::vector<std::uint64_t>& counts, std::string_view (*name)(Enum)) {
    Json::Object members;
    for (std::size_t index = 0; index < counts.size(); ++index) {
        if (counts[index] != 0) {
            members.emplace_back(std::string(name(static_cast<Enum>(index))),
                                 count_json(counts[index]));
        }
    }
    return Json::make_object(std::move(members));
}

// The kFlowTableLimit most frequent sequences of `Length` opcodes of `table`
// (indexed like VmFlow::pairs / triples) as [[op, ..., count], ...].
template <std::size_t Length>
Json top_sequences(const std::vector<std::uint64_t>& table) {
    struct Entry {
        std::array<std::size_t, Length> ops;
        std::uint64_t count;
    };
    std::vector<Entry> entries;
    for (std::size_t index = 0; index < table.size(); ++index) {
        if (table[index] == 0) {
            continue;
        }
        Entry entry{{}, table[index]};
        std::size_t rest = index;
        for (std::size_t slot = Length; slot-- > 0;) {
            entry.ops[slot] = rest % ir::kOpCount;
            rest /= ir::kOpCount;
        }
        entries.push_back(entry);
    }
    const auto before = [](const Entry& left, const Entry& right) {
        if (left.count != right.count) {
            return left.count > right.count;
        }
        for (std::size_t slot = 0; slot < Length; ++slot) {
            const std::string_view a = op_name(static_cast<Op>(left.ops[slot]));
            const std::string_view b = op_name(static_cast<Op>(right.ops[slot]));
            if (a != b) {
                return a < b;
            }
        }
        return false;
    };
    const std::size_t shown = std::min(entries.size(), kFlowTableLimit);
    std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(shown),
                      entries.end(), before);
    Json::Array rows;
    for (std::size_t row = 0; row < shown; ++row) {
        Json::Array cells;
        for (const std::size_t op : entries[row].ops) {
            cells.push_back(Json::make_string(std::string(op_name(static_cast<Op>(op)))));
        }
        cells.push_back(count_json(entries[row].count));
        rows.push_back(Json::make_array(std::move(cells)));
    }
    return Json::make_array(std::move(rows));
}

}  // namespace

std::string_view op_name(ir::Op op) {
    const std::size_t index = static_cast<std::size_t>(op);
    return index < kOpNames.size() ? kOpNames[index].name : std::string_view();
}

std::string_view builtin_name(ir::Builtin builtin) {
    const std::size_t index = static_cast<std::size_t>(builtin);
    return index < kBuiltinNames.size() ? kBuiltinNames[index].name : std::string_view();
}

VmFlow::VmFlow()
    : ops(ir::kOpCount, 0),
      builtins(ir::kBuiltinCount, 0),
      pairs(ir::kOpCount * ir::kOpCount, 0),
      triples(ir::kOpCount * ir::kOpCount * ir::kOpCount, 0) {}

// Consecutive instructions of different frames always differ in depth (a call
// goes one deeper, a ret one shallower), so a depth change is the boundary: it
// ends the sequence, and a deeper one is a frame entered.
void VmFlow::record(const ir::Function& function, std::size_t depth, const ir::Instruction& in) {
    ++steps;
    if (depth != depth_) {
        if (depth > depth_) {
            ++calls[function.name];
        }
        max_depth = std::max(max_depth, depth);
        depth_ = depth;
        seen_ = 0;
    }
    const std::size_t op = static_cast<std::size_t>(in.op);
    // kOpCount and kBuiltinCount name the last enumerator (ir.hpp): one appended after
    // it would index past these tables, so fail loudly instead of writing out of bounds.
    const bool past_builtins = in.op == Op::call_builtin &&
                               static_cast<std::size_t>(in.builtin) >= ir::kBuiltinCount;
    if (op >= ir::kOpCount || past_builtins) {
        throw std::logic_error("VmFlow: an opcode or built-in past ir::kOpCount/kBuiltinCount");
    }
    ++ops[op];
    if (in.op == Op::call_builtin) {
        ++builtins[static_cast<std::size_t>(in.builtin)];
    }
    if (seen_ >= 1) {
        ++pairs[last_ * ir::kOpCount + op];
    }
    if (seen_ >= 2) {
        ++triples[(before_last_ * ir::kOpCount + last_) * ir::kOpCount + op];
    }
    before_last_ = last_;
    last_ = op;
    seen_ = std::min<std::size_t>(seen_ + 1, 2);
}

std::string flow_to_json(const VmFlow& flow) {
    Json::Object calls;
    for (const auto& [name, count] : flow.calls) {
        calls.emplace_back(name, count_json(count));
    }
    Json::Object members;
    members.emplace_back("steps", count_json(flow.steps));
    members.emplace_back("ops", counts_object<Op>(flow.ops, op_name));
    members.emplace_back("builtins", counts_object<Builtin>(flow.builtins, builtin_name));
    members.emplace_back("pairs", top_sequences<2>(flow.pairs));
    members.emplace_back("triples", top_sequences<3>(flow.triples));
    members.emplace_back("calls", Json::make_object(std::move(calls)));
    members.emplace_back("max_depth", count_json(flow.max_depth));
    return to_json(Json::make_object(std::move(members))) + "\n";
}

}  // namespace azri
