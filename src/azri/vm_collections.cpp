#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/vm.hpp"
#include "azri/vm_decode.hpp"

// The list methods insert, remove_at, clear, contains and index_of, and
// Dictionary<K, V> (Docs/specs/2026-12-09-azri-collections-col1.md C2-C5).
//
// A dictionary keeps its entries in its cell's `items` (DictionaryCell,
// vm_value.hpp) as key, value pairs in insertion
// order. Removing an entry leaves a tombstone (its key becomes unit, which is
// never a key type), so every other entry keeps its position: a replaced value
// keeps its place, and a key added again after a removal goes to the end.
// `slots` is an open-addressing hash index over the entry positions: linear
// probing, a power-of-two capacity, at most 3/4 full counting tombstones.
// Mutating built-ins reach the cell through dictionary_mut(), reading ones
// through dictionary(); a copy of a dictionary shares its cell until one of
// them is written (copy on write, the Value class comment in vm_value.hpp).
//
// Complexity: a lookup (`d[key]`, contains_key, add, `d[key] = v`, remove) is
// O(1) on average. `for`, keys() and clear() are O(entries); remove compacts
// once tombstones outnumber the live entries (and reach kCompactAt), so entries
// stay below 2 * length + kCompactAt and those are O(length) amortized.
// Compaction and rehashing move entries, so they run only inside the mutating
// built-ins, which the checker forbids while a `Ref` into the dictionary or a
// `for` over it is live (AZ-E0607): addresses into it stay valid meanwhile.
// The cell itself does not move to a clone under such an address either: an
// address that outlives its instruction (a `for` key, `ref d[k]`, `mut d[k]`)
// is taken through dictionary_pinned(), and a pinned cell is never shared.
namespace azri::vm_detail {

namespace {

using Kind = Value::Kind;
using ir::Builtin;
using ir::Num;

constexpr std::string_view kOutOfBounds = "AZ-P0003";
constexpr std::string_view kKeyPresent = "AZ-P0012";
constexpr std::string_view kKeyAbsent = "AZ-P0013";
constexpr std::size_t kMinCapacity = 8;
constexpr std::size_t kCompactAt = 16;
// A slot holds an entry position + 1 in 32 bits.
constexpr std::size_t kMaxEntries = std::numeric_limits<std::uint32_t>::max() / 2;

// The collection a mutating built-in changes, through its address.
Value& place_of(const Value& address, Kind kind) {
    if (address.kind() != Kind::address || address.target() == nullptr ||
        address.target()->kind() != kind) {
        fault("a mutating collection built-in needs the address of its collection");
    }
    return *address.target();
}

// The collection a reading built-in reads, passed as a value or an address.
const Value& read_as(const Value& operand, Kind kind) {
    const Value& value = view(operand);
    if (value.kind() != kind) {
        fault("a collection built-in on a value of another kind");
    }
    return value;
}

// The cell of a dictionary a reading built-in reads (the read path).
const DictionaryCell& read_cell(const Value& operand) {
    return read_as(operand, Kind::dictionary).dictionary();
}

// The 64-bit finalizer of SplitMix64.
std::uint64_t mix(std::uint64_t x) {
    x ^= x >> 30U;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27U;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31U;
    return x;
}

// Keys are the C3 key types: integers, Bool, String and payload-less enums (a
// semantic key has its base's representation). Strings hash by FNV-1a, so the
// index never depends on the C++ library.
std::uint64_t key_hash(const Value& key) {
    switch (key.kind()) {
        case Kind::int32:
        case Kind::int64:
            return mix(static_cast<std::uint64_t>(key.integer()));
        case Kind::uint64:
            return mix(key.natural());
        case Kind::int256:
        case Kind::uint256:
            return wide_hash(key);  // the limbs, the same on every platform (vm_wide.cpp)
        case Kind::boolean:
            return mix(key.flag() ? 1U : 0U);
        case Kind::aggregate:
            return mix(key.tag());
        case Kind::string: {
            std::uint64_t hash = 14695981039346656037ULL;
            for (const char c : key.text()) {
                hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
                hash *= 1099511628211ULL;
            }
            return mix(hash);
        }
        default:
            fault("a dictionary key of a type without hashing");
    }
}

std::size_t entry_count(const DictionaryCell& d) {
    return d.items.size() / 2;
}

std::size_t live_count(const DictionaryCell& d) {
    return d.live;
}

bool removed(const DictionaryCell& d, std::size_t entry) {
    return d.items[2 * entry].kind() == Kind::unit;
}

std::size_t home(const DictionaryCell& d, const Value& key) {
    return static_cast<std::size_t>(key_hash(key)) & (d.slots.size() - 1);
}

// The position of the live entry whose key equals `key`, if any.
std::optional<std::size_t> find(const DictionaryCell& d, const Value& key) {
    if (d.slots.empty()) {
        return std::nullopt;
    }
    const std::size_t mask = d.slots.size() - 1;
    for (std::size_t at = home(d, key);; at = (at + 1) & mask) {
        const std::uint32_t slot = d.slots[at];
        if (slot == 0) {
            return std::nullopt;  // the load bound keeps an empty slot on every probe
        }
        const std::size_t entry = slot - 1;
        if (!removed(d, entry) && values_equal(d.items[2 * entry], key)) {
            return entry;
        }
    }
}

void index_entry(DictionaryCell& d, std::size_t entry) {
    const std::size_t mask = d.slots.size() - 1;
    std::size_t at = home(d, d.items[2 * entry]);
    while (d.slots[at] != 0) {
        at = (at + 1) & mask;
    }
    d.slots[at] = static_cast<std::uint32_t>(entry + 1);
}

// Drops the tombstones, keeping the order of the live entries, and rebuilds
// the index with room for `extra` more entries.
void rebuild(DictionaryCell& d, std::size_t extra) {
    if (entry_count(d) != live_count(d)) {
        std::vector<Value> kept;
        kept.reserve(2 * live_count(d));
        for (std::size_t entry = 0; entry < entry_count(d); ++entry) {
            if (!removed(d, entry)) {
                kept.push_back(std::move(d.items[2 * entry]));
                kept.push_back(std::move(d.items[2 * entry + 1]));
            }
        }
        d.items = std::move(kept);
    }
    std::size_t capacity = kMinCapacity;
    while ((entry_count(d) + extra) * 4 > capacity * 3) {
        capacity *= 2;
    }
    d.slots.assign(capacity, 0);
    for (std::size_t entry = 0; entry < entry_count(d); ++entry) {
        index_entry(d, entry);
    }
}

// Appends an entry for a key the caller found absent.
void append(DictionaryCell& d, Value key, Value value) {
    if (entry_count(d) >= kMaxEntries) {
        fault("a dictionary over 2147483647 entries");
    }
    if ((entry_count(d) + 1) * 4 > d.slots.size() * 3) {
        rebuild(d, 1);
    }
    d.items.push_back(std::move(key));
    d.items.push_back(std::move(value));
    ++d.live;
    index_entry(d, entry_count(d) - 1);
}

Value remove_entry(DictionaryCell& d, std::size_t entry) {
    Value value = std::move(d.items[2 * entry + 1]);
    d.items[2 * entry] = Value{};
    d.items[2 * entry + 1] = Value{};
    --d.live;
    const std::size_t dead = entry_count(d) - live_count(d);
    if (dead > live_count(d) && dead >= kCompactAt) {
        rebuild(d, 0);
    }
    return value;
}

// The first live entry position at or after `from`, or -1.
std::int64_t next_entry(const DictionaryCell& d, std::int64_t from) {
    for (auto entry = static_cast<std::size_t>(from < 0 ? 0 : from); entry < entry_count(d);
         ++entry) {
        if (!removed(d, entry)) {
            return static_cast<std::int64_t>(entry);
        }
    }
    return -1;
}

// The keys are copied straight into the list's cell (a recycled one while a run
// recycles, vm_value.hpp); no cell for no keys.
Value keys_of(const DictionaryCell& d) {
    Value out = make_vector({});
    if (live_count(d) == 0) {
        return out;
    }
    std::vector<Value>& keys = out.items_mut();
    keys.reserve(live_count(d));
    for (std::size_t entry = 0; entry < entry_count(d); ++entry) {
        if (!removed(d, entry)) {
            keys.push_back(d.items[2 * entry]);
        }
    }
    return out;
}

// add (AZ-P0012 on a present key) and `d[key] = v` (insert or replace). The value
// moves out of its operand slot into the entry.
Value put(const ir::Instruction& in, Value* operands) {
    Value& place = place_of(operands[0], Kind::dictionary);
    Value stored = view(operands[1]);
    DictionaryCell& d = place.dictionary_mut();
    if (const std::optional<std::size_t> entry = find(d, stored)) {
        if (in.builtin == Builtin::dictionary_add) {
            raise_panic(kKeyPresent, in.span);
        }
        d.items[2 * *entry + 1] = std::move(operands[2]);
        return make_unit();
    }
    append(d, std::move(stored), std::move(operands[2]));
    return make_unit();
}

Value dictionary_change(const ir::Instruction& in, Value* operands) {
    switch (in.builtin) {
        case Builtin::dictionary_add:
        case Builtin::dictionary_set:
            return put(in, operands);
        case Builtin::dictionary_remove:
            return remove_key(operands);
        case Builtin::dictionary_clear: {
            DictionaryCell& d = place_of(operands[0], Kind::dictionary).dictionary_mut();
            d.items.clear();
            d.slots.clear();
            d.live = 0;
            return make_unit();
        }
        case Builtin::dictionary_key_at: {
            // The address of a key, for `for` over the dictionary: it lives as
            // the loop variable, so the pinned write path (vm_value.hpp).
            const Value& position = operands[1];
            DictionaryCell& d = place_of(operands[0], Kind::dictionary).dictionary_pinned();
            if (position.kind() != Kind::int64 || position.integer() < 0 ||
                static_cast<std::size_t>(position.integer()) >= entry_count(d) ||
                removed(d, static_cast<std::size_t>(position.integer()))) {
                fault("dictionary_key_at needs the position of a live entry");
            }
            return make_address(&d.items[2 * static_cast<std::size_t>(position.integer())]);
        }
        default:
            fault("not a mutating dictionary built-in");
    }
}

Value dictionary_builtin(const ir::Instruction& in, Value* operands) {
    switch (in.builtin) {
        case Builtin::dictionary_empty:
            return make_dictionary();
        case Builtin::dictionary_length:
            return make_signed(Num::int64,
                               static_cast<std::int64_t>(live_count(read_cell(operands[0]))));
        case Builtin::dictionary_contains_key:
            return contains_key_of(operands);
        case Builtin::dictionary_keys:
            return keys_of(read_cell(operands[0]));
        case Builtin::dictionary_next:
            return make_signed(Num::int64,
                               next_entry(read_cell(operands[0]), operands[1].integer()));
        default:
            return dictionary_change(in, operands);
    }
}

// C2: insert, remove_at and clear mutate; contains and index_of compare with
// `==` (§4.2), first match from index 0. insert moves its item out of its slot.
Value list_builtin(const ir::Instruction& in, Value* operands) {
    switch (in.builtin) {
        case Builtin::vector_insert: {
            const Value& index = operands[1];
            Value& list = place_of(operands[0], Kind::vector);
            if (index.integer() < 0 ||
                index.integer() > static_cast<std::int64_t>(list.items().size())) {
                raise_panic(kOutOfBounds, in.span);
            }
            std::vector<Value>& items = list.items_mut();
            items.insert(items.begin() + static_cast<std::ptrdiff_t>(index.integer()),
                         std::move(operands[2]));
            return make_unit();
        }
        case Builtin::vector_remove_at: {
            const Value& index = operands[1];
            Value& list = place_of(operands[0], Kind::vector);
            if (index.integer() < 0 ||
                index.integer() >= static_cast<std::int64_t>(list.items().size())) {
                raise_panic(kOutOfBounds, in.span);
            }
            std::vector<Value>& items = list.items_mut();
            const auto at = items.begin() + static_cast<std::ptrdiff_t>(index.integer());
            Value item = std::move(*at);
            items.erase(at);
            return item;
        }
        case Builtin::vector_clear:
            place_of(operands[0], Kind::vector).items_mut().clear();
            return make_unit();
        default:
            break;
    }
    const std::vector<Value>& items = read_as(operands[0], Kind::vector).items();
    const Value& wanted = view(operands[1]);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (values_equal(items[i], wanted)) {
            return in.builtin == Builtin::vector_contains
                       ? make_bool(true)
                       : make_some(make_signed(Num::int64, static_cast<std::int64_t>(i)));
        }
    }
    return in.builtin == Builtin::vector_contains ? make_bool(false) : make_none();
}

}  // namespace

// The kernels of kDictionaryHas, kDictionarySet and kDictionaryRemove (VM-17), which
// dictionary_builtin runs too: the operands where they lie, as builtin_in_place.
Value contains_key_of(const Value* operands) {
    return make_bool(find(read_cell(operands[0]), view(operands[1])).has_value());
}

Value put_entry(const ir::Instruction& instruction, Value* operands) {
    return put(instruction, operands);
}

Value remove_key(Value* operands) {
    DictionaryCell& d = place_of(operands[0], Kind::dictionary).dictionary_mut();
    const std::optional<std::size_t> entry = find(d, view(operands[1]));
    return entry ? make_some(remove_entry(d, *entry)) : make_none();
}

// The operands where they lie (vm.hpp builtin_in_place).
Value collection_builtin(const ir::Instruction& instruction, Value* operands) {
    if (instruction.builtin == Builtin::collection_clone) {
        // STD-5: `v.clone()` and `d.clone()` copy the Value, which shares the cell until
        // either side is written (copy on write, vm_value.hpp; a pinned cell gives the
        // copy its own clone at once). Nested lists and dictionaries are shared the same
        // way one level down, so a write through the clone never reaches the original,
        // nor the reverse. The checker allows it only where no Own is held, since a box
        // copy shares its referent.
        const Value& source = view(operands[0]);
        if (source.kind() != Kind::vector && source.kind() != Kind::dictionary) {
            fault("collection_clone of a value that is no List or Dictionary");
        }
        return source;
    }
    if (instruction.builtin >= Builtin::vector_insert &&
        instruction.builtin <= Builtin::vector_index_of) {
        return list_builtin(instruction, operands);
    }
    if (instruction.builtin >= Builtin::dictionary_empty &&
        instruction.builtin <= Builtin::dictionary_key_at) {
        return dictionary_builtin(instruction, operands);
    }
    fault("not a collection built-in");
}

// The position is found on the read path; only the write path's reference
// comes from dictionary_mut().
Value& dictionary_entry(Value& dictionary, const Value& key, Span span) {
    const std::optional<std::size_t> entry = find(dictionary.dictionary(), view(key));
    if (!entry) {
        raise_panic(kKeyAbsent, span);
    }
    return dictionary.dictionary_mut().items[2 * *entry + 1];
}

const Value& dictionary_entry(const Value& dictionary, const Value& key, Span span) {
    const DictionaryCell& d = dictionary.dictionary();
    const std::optional<std::size_t> entry = find(d, view(key));
    if (!entry) {
        raise_panic(kKeyAbsent, span);
    }
    return d.items[2 * *entry + 1];
}

bool dictionaries_equal(const Value& left, const Value& right) {
    if (left.kind() != Kind::dictionary || right.kind() != Kind::dictionary) {
        return false;
    }
    const DictionaryCell& l = left.dictionary();
    const DictionaryCell& r = right.dictionary();
    if (l.live != r.live) {
        return false;
    }
    for (std::size_t entry = 0; entry < entry_count(l); ++entry) {
        if (removed(l, entry)) {
            continue;
        }
        const std::optional<std::size_t> other = find(r, l.items[2 * entry]);
        if (!other || !values_equal(l.items[2 * entry + 1], r.items[2 * *other + 1])) {
            return false;
        }
    }
    return true;
}

// Value comparison, shared by the plain and the fused instructions and by the
// dictionaries above (moved here from vm_decode.cpp unchanged, VM-17).
bool values_equal(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        return false;
    }
    switch (left.kind()) {
        case Value::Kind::unit:
            return true;
        case Value::Kind::boolean:
            return left.flag() == right.flag();
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() == right.integer();
        case Value::Kind::uint64:
            return left.natural() == right.natural();
        case Value::Kind::float64:
            return left.real() == right.real();  // NaN is unequal (§6.2)
        case Value::Kind::string:
            return left.text() == right.text();
        case Value::Kind::aggregate:
        case Value::Kind::vector: {
            const std::vector<Value>& a = left.items();
            const std::vector<Value>& b = right.items();
            return left.tag() == right.tag() &&
                   std::equal(a.begin(), a.end(), b.begin(), b.end(), values_equal);
        }
        case Value::Kind::address:  // Ref/Mut compare the places' values (§4.2)
            if (left.target() == nullptr || right.target() == nullptr) {
                return left.target() == right.target();
            }
            return values_equal(*left.target(), *right.target());
        case Value::Kind::box:  // Own/Shared compare the boxed values (§4.2)
            return values_equal(left.boxed(), right.boxed());
        case Value::Kind::dictionary:
            return dictionaries_equal(left, right);
        case Value::Kind::int256:
        case Value::Kind::uint256:
            return wide_equal(left, right);  // vm_wide.cpp
    }
    return false;
}

bool values_less(const Value& left, const Value& right) {
    if (left.kind() != right.kind()) {
        fault("ordering between different types");
    }
    switch (left.kind()) {
        case Value::Kind::int32:
        case Value::Kind::int64:
            return left.integer() < right.integer();
        case Value::Kind::uint64:
            return left.natural() < right.natural();
        case Value::Kind::float64:
            return left.real() < right.real();
        case Value::Kind::string:
            return left.text() < right.text();  // char_traits<char> compares bytes as unsigned
        case Value::Kind::int256:
        case Value::Kind::uint256:
            return wide_less(left, right);  // vm_wide.cpp
        default:
            fault("ordering on a type without it");
    }
}

bool compare(ir::Op op, const Value& left, const Value& right) {
    switch (op) {
        case ir::Op::eq:
            return values_equal(left, right);
        case ir::Op::ne:
            return !values_equal(left, right);
        case ir::Op::lt:
            return values_less(left, right);
        case ir::Op::le:
            return values_less(left, right) || values_equal(left, right);
        case ir::Op::gt:
            return values_less(right, left);
        case ir::Op::ge:
            return values_less(right, left) || values_equal(left, right);
        default:
            fault("not a comparison operator");
    }
}

}  // namespace azri::vm_detail
