#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/vm.hpp"

// The list methods insert, remove_at, clear, contains and index_of, and
// Dictionary<K, V> (Docs/specs/2026-12-09-azri-collections-col1.md C2-C5).
//
// A dictionary keeps its entries in `items` as key, value pairs in insertion
// order. Removing an entry leaves a tombstone (its key becomes unit, which is
// never a key type), so every other entry keeps its position: a replaced value
// keeps its place, and a key added again after a removal goes to the end.
// `slots` is an open-addressing hash index over the entry positions: linear
// probing, a power-of-two capacity, at most 3/4 full counting tombstones.
//
// Complexity: a lookup (`d[key]`, contains_key, add, `d[key] = v`, remove) is
// O(1) on average. `for`, keys() and clear() are O(entries); remove compacts
// once tombstones outnumber the live entries (and reach kCompactAt), so entries
// stay below 2 * length + kCompactAt and those are O(length) amortized.
// Compaction and rehashing move entries, so they run only inside the mutating
// built-ins, which the checker forbids while a `Ref` into the dictionary or a
// `for` over it is live (AZ-E0607): addresses into it stay valid meanwhile.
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

Value take(std::vector<Value>& stack) {
    if (stack.empty()) {
        fault("operand stack underflow in a collection built-in");
    }
    Value value = std::move(stack.back());
    stack.pop_back();
    return value;
}

// The collection a mutating built-in changes, through its address.
Value& place_of(const Value& address, Kind kind) {
    if (address.kind != Kind::address || address.target == nullptr ||
        address.target->kind != kind) {
        fault("a mutating collection built-in needs the address of its collection");
    }
    return *address.target;
}

// The collection a reading built-in reads, passed as a value or an address.
const Value& read_as(const Value& operand, Kind kind) {
    const Value& value = view(operand);
    if (value.kind != kind) {
        fault("a collection built-in on a value of another kind");
    }
    return value;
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
    switch (key.kind) {
        case Kind::int32:
        case Kind::int64:
            return mix(static_cast<std::uint64_t>(key.integer));
        case Kind::uint64:
            return mix(key.natural);
        case Kind::boolean:
            return mix(key.flag ? 1U : 0U);
        case Kind::aggregate:
            return mix(key.tag);
        case Kind::string: {
            std::uint64_t hash = 14695981039346656037ULL;
            for (const char c : key.text) {
                hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
                hash *= 1099511628211ULL;
            }
            return mix(hash);
        }
        default:
            fault("a dictionary key of a type without hashing");
    }
}

std::size_t entry_count(const Value& d) {
    return d.items.size() / 2;
}

std::size_t live_count(const Value& d) {
    return static_cast<std::size_t>(d.natural);
}

bool removed(const Value& d, std::size_t entry) {
    return d.items[2 * entry].kind == Kind::unit;
}

std::size_t home(const Value& d, const Value& key) {
    return static_cast<std::size_t>(key_hash(key)) & (d.slots.size() - 1);
}

// The position of the live entry whose key equals `key`, if any.
std::optional<std::size_t> find(const Value& d, const Value& key) {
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

void index_entry(Value& d, std::size_t entry) {
    const std::size_t mask = d.slots.size() - 1;
    std::size_t at = home(d, d.items[2 * entry]);
    while (d.slots[at] != 0) {
        at = (at + 1) & mask;
    }
    d.slots[at] = static_cast<std::uint32_t>(entry + 1);
}

// Drops the tombstones, keeping the order of the live entries, and rebuilds
// the index with room for `extra` more entries.
void rebuild(Value& d, std::size_t extra) {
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
void append(Value& d, Value key, Value value) {
    if (entry_count(d) >= kMaxEntries) {
        fault("a dictionary over 2147483647 entries");
    }
    if ((entry_count(d) + 1) * 4 > d.slots.size() * 3) {
        rebuild(d, 1);
    }
    d.items.push_back(std::move(key));
    d.items.push_back(std::move(value));
    ++d.natural;
    index_entry(d, entry_count(d) - 1);
}

Value remove_entry(Value& d, std::size_t entry) {
    Value value = std::move(d.items[2 * entry + 1]);
    d.items[2 * entry] = Value{};
    d.items[2 * entry + 1] = Value{};
    --d.natural;
    const std::size_t dead = entry_count(d) - live_count(d);
    if (dead > live_count(d) && dead >= kCompactAt) {
        rebuild(d, 0);
    }
    return value;
}

// The first live entry position at or after `from`, or -1.
std::int64_t next_entry(const Value& d, std::int64_t from) {
    for (auto entry = static_cast<std::size_t>(from < 0 ? 0 : from); entry < entry_count(d);
         ++entry) {
        if (!removed(d, entry)) {
            return static_cast<std::int64_t>(entry);
        }
    }
    return -1;
}

Value keys_of(const Value& d) {
    Value list;
    list.kind = Kind::vector;
    list.items.reserve(live_count(d));
    for (std::size_t entry = 0; entry < entry_count(d); ++entry) {
        if (!removed(d, entry)) {
            list.items.push_back(d.items[2 * entry]);
        }
    }
    return list;
}

// add (AZ-P0012 on a present key) and `d[key] = v` (insert or replace).
Value put(const ir::Instruction& in, std::vector<Value>& stack) {
    Value value = take(stack);
    const Value key = take(stack);
    Value& d = place_of(take(stack), Kind::dictionary);
    Value stored = view(key);
    if (const std::optional<std::size_t> entry = find(d, stored)) {
        if (in.builtin == Builtin::dictionary_add) {
            raise_panic(kKeyPresent, in.span);
        }
        d.items[2 * *entry + 1] = std::move(value);
        return make_unit();
    }
    append(d, std::move(stored), std::move(value));
    return make_unit();
}

Value dictionary_change(const ir::Instruction& in, std::vector<Value>& stack) {
    switch (in.builtin) {
        case Builtin::dictionary_add:
        case Builtin::dictionary_set:
            return put(in, stack);
        case Builtin::dictionary_remove: {
            const Value key = take(stack);
            Value& d = place_of(take(stack), Kind::dictionary);
            const std::optional<std::size_t> entry = find(d, view(key));
            return entry ? make_some(remove_entry(d, *entry)) : make_none();
        }
        case Builtin::dictionary_clear: {
            Value& d = place_of(take(stack), Kind::dictionary);
            d.items.clear();
            d.slots.clear();
            d.natural = 0;
            return make_unit();
        }
        case Builtin::dictionary_key_at: {
            const Value position = take(stack);
            Value& d = place_of(take(stack), Kind::dictionary);
            if (position.kind != Kind::int64 || position.integer < 0 ||
                static_cast<std::size_t>(position.integer) >= entry_count(d) ||
                removed(d, static_cast<std::size_t>(position.integer))) {
                fault("dictionary_key_at needs the position of a live entry");
            }
            return make_address(&d.items[2 * static_cast<std::size_t>(position.integer)]);
        }
        default:
            fault("not a mutating dictionary built-in");
    }
}

Value dictionary_builtin(const ir::Instruction& in, std::vector<Value>& stack) {
    switch (in.builtin) {
        case Builtin::dictionary_empty: {
            Value d;
            d.kind = Kind::dictionary;
            return d;
        }
        case Builtin::dictionary_length: {
            const Value d = take(stack);
            return make_signed(Num::int64,
                               static_cast<std::int64_t>(live_count(read_as(d, Kind::dictionary))));
        }
        case Builtin::dictionary_contains_key: {
            const Value key = take(stack);
            const Value d = take(stack);
            return make_bool(find(read_as(d, Kind::dictionary), view(key)).has_value());
        }
        case Builtin::dictionary_keys: {
            const Value d = take(stack);
            return keys_of(read_as(d, Kind::dictionary));
        }
        case Builtin::dictionary_next: {
            const Value from = take(stack);
            const Value d = take(stack);
            return make_signed(Num::int64, next_entry(read_as(d, Kind::dictionary), from.integer));
        }
        default:
            return dictionary_change(in, stack);
    }
}

// C2: insert, remove_at and clear mutate; contains and index_of compare with
// `==` (§4.2), first match from index 0.
Value list_builtin(const ir::Instruction& in, std::vector<Value>& stack) {
    switch (in.builtin) {
        case Builtin::vector_insert: {
            Value item = take(stack);
            const Value index = take(stack);
            Value& list = place_of(take(stack), Kind::vector);
            if (index.integer < 0 || index.integer > static_cast<std::int64_t>(list.items.size())) {
                raise_panic(kOutOfBounds, in.span);
            }
            list.items.insert(list.items.begin() + static_cast<std::ptrdiff_t>(index.integer),
                              std::move(item));
            return make_unit();
        }
        case Builtin::vector_remove_at: {
            const Value index = take(stack);
            Value& list = place_of(take(stack), Kind::vector);
            if (index.integer < 0 || index.integer >= static_cast<std::int64_t>(list.items.size())) {
                raise_panic(kOutOfBounds, in.span);
            }
            const auto at = list.items.begin() + static_cast<std::ptrdiff_t>(index.integer);
            Value item = std::move(*at);
            list.items.erase(at);
            return item;
        }
        case Builtin::vector_clear:
            place_of(take(stack), Kind::vector).items.clear();
            return make_unit();
        default:
            break;
    }
    const Value item = take(stack);
    const Value operand = take(stack);
    const Value& list = read_as(operand, Kind::vector);
    const Value& wanted = view(item);
    for (std::size_t i = 0; i < list.items.size(); ++i) {
        if (values_equal(list.items[i], wanted)) {
            return in.builtin == Builtin::vector_contains
                       ? make_bool(true)
                       : make_some(make_signed(Num::int64, static_cast<std::int64_t>(i)));
        }
    }
    return in.builtin == Builtin::vector_contains ? make_bool(false) : make_none();
}

}  // namespace

Value collection_builtin(const ir::Instruction& instruction, std::vector<Value>& stack) {
    if (instruction.builtin >= Builtin::vector_insert &&
        instruction.builtin <= Builtin::vector_index_of) {
        return list_builtin(instruction, stack);
    }
    if (instruction.builtin >= Builtin::dictionary_empty &&
        instruction.builtin <= Builtin::dictionary_key_at) {
        return dictionary_builtin(instruction, stack);
    }
    fault("not a collection built-in");
}

Value& dictionary_entry(Value& dictionary, const Value& key, Span span) {
    const std::optional<std::size_t> entry = find(dictionary, view(key));
    if (!entry) {
        raise_panic(kKeyAbsent, span);
    }
    return dictionary.items[2 * *entry + 1];
}

bool dictionaries_equal(const Value& left, const Value& right) {
    if (left.kind != Kind::dictionary || right.kind != Kind::dictionary ||
        left.natural != right.natural) {
        return false;
    }
    for (std::size_t entry = 0; entry < entry_count(left); ++entry) {
        if (removed(left, entry)) {
            continue;
        }
        const std::optional<std::size_t> other = find(right, left.items[2 * entry]);
        if (!other || !values_equal(left.items[2 * entry + 1], right.items[2 * *other + 1])) {
            return false;
        }
    }
    return true;
}

}  // namespace azri::vm_detail
