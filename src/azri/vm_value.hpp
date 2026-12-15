#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "azri/ir.hpp"

// The runtime value of the bytecode VM (reference §6). Shared by the vm*.cpp
// files; not part of the public contract.
//
// A Value is 16 bytes, 8-byte aligned (static_asserted below):
//   byte 0      header: bits 0-3 the Kind, bit 4 the Bool value, bits 5-7
//               reserved (always zero)
//   bytes 1-3   padding, reserved
//   bytes 4-7   the aggregate variant tag (zero for every other kind)
//   bytes 8-15  payload: an Int32 or Int64 as int64, a UInt64, a Float64, an
//               address's Value*, or the one pointer to the heap cell of a
//               string, aggregate, vector, dictionary or box
// Unit, Bool, the numbers and addresses never allocate. A null cell pointer is
// the empty string, aggregate, vector or dictionary, so an empty one (None, an
// ExitCode, a payload-less enum, "", List.empty()) does not allocate either.
//
// Copy on write. Copying a string, aggregate, vector or dictionary shares its
// cell and adds one to the cell's reference count; the first write through
// text_mut(), items_mut() or dictionary_mut() of a value whose cell is shared
// clones the cell into one that value owns alone, so a copy never observes a
// later write to the original or the reverse, at any nesting depth (a clone
// copies the items, which share their own cells in turn). The last release
// frees the cell. Copying a box adds a reference to its cell as before, so the
// copy shares the referent, as Own<T> and Shared<T> do; the referent is a
// Value like any other. A move takes the payload and leaves unit behind,
// without allocating. The counts are plain integers: the VM is single-threaded
// (a Machine runs on the thread that calls run_module or run_test_case, and no
// Value crosses to another thread), so no count is ever touched concurrently.
//
// Heap contents have two access paths: text(), items(), dictionary() and
// boxed() read through const references; text_mut(), items_mut(),
// dictionary_mut() and boxed_mut() return the references that every write in
// the VM goes through, so a cell is unshared before any write reaches it.
//
// Addresses into a cell. A Ref or Mut, a `for` variable, a match binder, or the
// place an assignment's right side is evaluated against, is a Value* into a
// cell (vm.cpp place_op, unwrap_payload; dictionary_key_at). Reference §5.6
// "Whole-variable lock" makes a Mut address sound: while a Mut rooted at x is
// live, any use of x not through it is AZ-E0608, so no copy of x can share the
// cell meanwhile. A Ref is weaker: while it is live x may still be read, so
// copied, and `ref`'d (only changes are AZ-E0607), and a `ref` of another part
// of x reaches the write path, which would move x to a clone while the Ref
// still points into the old cell, now another value's. So the address is taken
// through items_pinned() or dictionary_pinned(), which pin the cell: a pinned
// cell is never shared (copy_cell gives a copy its own clone), so its owner
// never moves to a clone and the address stays valid as before. An address that
// provably dies first (a place read straight into a load, or a store whose
// right side only computes on constants and locals: vm.cpp AddressUse, decided
// once per function when it is decoded) pins nothing. Pins are sticky; strings
// are never pinned, since no address points into a string.
namespace azri::vm_detail {

class Value;
struct StringCell;
struct ListCell;
struct DictionaryCell;
struct BoxCell;

// Faults are malformed IR, never program behavior. In vm_builtins.cpp.
[[noreturn]] void fault(std::string_view problem);

inline Value make_bool(bool value) noexcept;
inline Value make_signed(ir::Num num, std::int64_t value) noexcept;
inline Value make_unsigned(std::uint64_t value) noexcept;
inline Value make_float(double value) noexcept;
inline Value make_address(Value* target) noexcept;
inline Value make_string(std::string text);
inline Value make_aggregate(std::uint32_t tag, std::vector<Value> items);
inline Value make_vector(std::vector<Value> items);
inline Value make_dictionary() noexcept;
inline Value make_box(Value referent);

class alignas(8) Value {
public:
    enum class Kind : std::uint8_t {
        unit,
        boolean,
        int32,
        int64,
        uint64,
        float64,
        string,
        aggregate,  // struct, enum, Option, Result, ExitCode, IoError
        vector,
        address,    // Ref<T>, Mut<T>, and addresses produced by addr_*
        box,        // Own<T>, Shared<T>
        dictionary,  // Dictionary<K, V>, see vm_collections.cpp
    };

    Value() noexcept = default;  // unit

    Value(const Value& other)
        : header_(other.header_), tag_(other.tag_), payload_(other.payload_) {
        if (owns_cell()) {
            copy_cell();
        }
    }

    Value(Value&& other) noexcept
        : header_(other.header_), tag_(other.tag_), payload_(other.payload_) {
        other.header_ = 0;
        other.tag_ = 0;
        other.payload_ = Payload{};
    }

    // Copy or take the source first, then swap: it may live inside this value's cell.
    Value& operator=(const Value& other) {
        Value copy(other);
        swap(copy);
        return *this;
    }

    Value& operator=(Value&& other) noexcept {
        Value taken(std::move(other));
        swap(taken);
        return *this;
    }

    ~Value() {
        if (owns_cell()) {
            release_cell();
        }
    }

    void swap(Value& other) noexcept {
        std::swap(header_, other.header_);
        std::swap(tag_, other.tag_);
        std::swap(payload_, other.payload_);
    }

    Kind kind() const noexcept { return static_cast<Kind>(header_ & kKindBits); }

    // Scalars: a value of another kind reads as zero, false or nullptr.
    bool flag() const noexcept { return (header_ & kFlagBit) != 0; }
    std::uint32_t tag() const noexcept { return tag_; }
    std::int64_t integer() const noexcept {
        return kind() == Kind::int32 || kind() == Kind::int64 ? payload_.integer : 0;
    }
    std::uint64_t natural() const noexcept { return kind() == Kind::uint64 ? payload_.natural : 0; }
    double real() const noexcept { return kind() == Kind::float64 ? payload_.real : 0.0; }
    Value* target() const noexcept { return kind() == Kind::address ? payload_.target : nullptr; }

    // Read path. A value of another kind reads as empty; boxed() faults unless a box.
    const std::string& text() const noexcept;
    // Aggregate fields or payload, vector elements.
    const std::vector<Value>& items() const noexcept;
    const DictionaryCell& dictionary() const noexcept;
    const Value& boxed() const;

    // Write path. Faults on a value of another kind; an empty value gets its cell
    // here, and a shared cell is first cloned into one this value owns alone.
    std::string& text_mut();
    std::vector<Value>& items_mut();
    DictionaryCell& dictionary_mut();
    Value& boxed_mut();

    // The write path for a caller that hands out an address into the cell that
    // may outlive the instruction (see the class comment): the cell is also pinned.
    std::vector<Value>& items_pinned();
    DictionaryCell& dictionary_pinned();

    // Item `index` of an aggregate or vector that the caller is about to drop:
    // moved out when this value owns its cell alone, else copied.
    Value take_item(std::size_t index);

    // Test observers (tests/vm_cow_test.cpp); the VM never consults them. The cell
    // of a string, aggregate, vector, dictionary or box (nullptr without one), how
    // many Values share it (0 without one), and whether it is pinned. Frees are not
    // counted here, so the free path pays for no observer: the test counts them.
    const void* cell() const noexcept;
    std::size_t cell_refs() const noexcept;
    bool cell_pinned() const noexcept;

private:
    friend Value make_bool(bool value) noexcept;
    friend Value make_signed(ir::Num num, std::int64_t value) noexcept;
    friend Value make_unsigned(std::uint64_t value) noexcept;
    friend Value make_float(double value) noexcept;
    friend Value make_address(Value* target) noexcept;
    friend Value make_string(std::string text);
    friend Value make_aggregate(std::uint32_t tag, std::vector<Value> items);
    friend Value make_vector(std::vector<Value> items);
    friend Value make_dictionary() noexcept;
    friend Value make_box(Value referent);

    static constexpr std::uint8_t kKindBits = 0x0F;  // header bits 0-3
    static constexpr std::uint8_t kFlagBit = 0x10;   // header bit 4; bits 5-7 reserved

    union Payload {
        std::int64_t integer;         // int32, int64
        std::uint64_t natural;        // uint64
        double real;                  // float64
        Value* target;                // address
        StringCell* string;           // string; null is ""
        ListCell* list;               // aggregate, vector; null is no items
        DictionaryCell* dictionary;   // dictionary; null is empty
        BoxCell* box;                 // box, never null
    };

    static Value of_kind(Kind which) noexcept {
        Value out;
        out.header_ = static_cast<std::uint8_t>(which);
        return out;
    }

    // string, aggregate, vector, box and dictionary hold a cell pointer.
    bool owns_cell() const noexcept {
        const Kind current = kind();
        return current >= Kind::string && current != Kind::address;
    }

    void copy_cell();              // in vm_value.cpp
    void release_cell() noexcept;  // in vm_value.cpp
    void unshare_cell();           // in vm_value.cpp; only on a cell with refs > 1

    std::uint8_t header_ = 0;
    std::uint32_t tag_ = 0;
    Payload payload_{};
};

static_assert(sizeof(Value) == 16, "a Value is 16 bytes");
static_assert(alignof(Value) == 8, "a Value is 8-byte aligned");
static_assert(static_cast<unsigned>(Value::Kind::dictionary) <= 0x0F,
              "every Kind fits the 4 kind bits of the header");
static_assert(std::is_nothrow_move_constructible_v<Value> &&
                  std::is_nothrow_move_assignable_v<Value>,
              "a vector<Value> moves its elements when it grows");

// `refs` is the number of Values that share the cell (see the Value class
// comment); `pinned` marks a cell an address was handed into, which is never
// shared again. A clone starts unshared and unpinned.
struct StringCell {
    std::string text;
    std::size_t refs = 1;
};

struct ListCell {
    std::vector<Value> items;
    std::size_t refs = 1;
    bool pinned = false;
};

// A dictionary: its entries as key, value pairs in insertion order (a removed
// entry's key is unit), its hash index (0 is an empty slot, n is entry n - 1)
// and its live entry count; see vm_collections.cpp. A clone copies all three.
struct DictionaryCell {
    std::vector<Value> items;
    std::vector<std::uint32_t> slots;
    std::size_t live = 0;
    std::size_t refs = 1;
    bool pinned = false;
};

// The referent of a box and the number of Values that hold this cell.
struct BoxCell {
    std::size_t refs = 1;
    Value value;
};

inline const std::string kEmptyText{};
inline const std::vector<Value> kEmptyItems{};
inline const DictionaryCell kEmptyDictionary{};

inline const std::string& Value::text() const noexcept {
    if (kind() == Kind::string && payload_.string != nullptr) {
        return payload_.string->text;
    }
    return kEmptyText;
}

inline const std::vector<Value>& Value::items() const noexcept {
    const Kind current = kind();
    if ((current == Kind::aggregate || current == Kind::vector) && payload_.list != nullptr) {
        return payload_.list->items;
    }
    return kEmptyItems;
}

inline const DictionaryCell& Value::dictionary() const noexcept {
    if (kind() == Kind::dictionary && payload_.dictionary != nullptr) {
        return *payload_.dictionary;
    }
    return kEmptyDictionary;
}

inline const Value& Value::boxed() const {
    if (kind() != Kind::box || payload_.box == nullptr) {
        fault("a box read of a value that is not a box");
    }
    return payload_.box->value;
}

// Each write accessor first gives this value a cell of its own: a new one when
// it has none, a clone when it shares one (unshare_cell, in vm_value.cpp).
inline std::string& Value::text_mut() {
    if (kind() != Kind::string) {
        fault("a string write to a value of another kind");
    }
    if (payload_.string == nullptr) {
        payload_.string = new StringCell{};
    } else if (payload_.string->refs > 1) {
        unshare_cell();
    }
    return payload_.string->text;
}

inline std::vector<Value>& Value::items_mut() {
    if (kind() != Kind::aggregate && kind() != Kind::vector) {
        fault("an item write to a value without items");
    }
    if (payload_.list == nullptr) {
        payload_.list = new ListCell{};
    } else if (payload_.list->refs > 1) {
        unshare_cell();
    }
    return payload_.list->items;
}

inline DictionaryCell& Value::dictionary_mut() {
    if (kind() != Kind::dictionary) {
        fault("a dictionary write to a value of another kind");
    }
    if (payload_.dictionary == nullptr) {
        payload_.dictionary = new DictionaryCell{};
    } else if (payload_.dictionary->refs > 1) {
        unshare_cell();
    }
    return *payload_.dictionary;
}

inline std::vector<Value>& Value::items_pinned() {
    std::vector<Value>& owned = items_mut();
    payload_.list->pinned = true;
    return owned;
}

inline DictionaryCell& Value::dictionary_pinned() {
    DictionaryCell& owned = dictionary_mut();
    owned.pinned = true;
    return owned;
}

inline Value Value::take_item(std::size_t index) {
    const Kind current = kind();
    if ((current != Kind::aggregate && current != Kind::vector) || payload_.list == nullptr ||
        index >= payload_.list->items.size()) {
        fault("an item take from a value without that item");
    }
    if (payload_.list->refs == 1) {
        return std::move(payload_.list->items[index]);
    }
    return payload_.list->items[index];
}

inline Value& Value::boxed_mut() {
    if (kind() != Kind::box || payload_.box == nullptr) {
        fault("a box write to a value that is not a box");
    }
    return payload_.box->value;
}

inline Value make_unit() noexcept {
    return Value{};
}

inline Value make_bool(bool value) noexcept {
    Value out = Value::of_kind(Value::Kind::boolean);
    if (value) {
        out.header_ = static_cast<std::uint8_t>(out.header_ | Value::kFlagBit);
    }
    return out;
}

inline Value make_signed(ir::Num num, std::int64_t value) noexcept {
    Value out = Value::of_kind(num == ir::Num::int32 ? Value::Kind::int32 : Value::Kind::int64);
    out.payload_.integer = value;
    return out;
}

inline Value make_unsigned(std::uint64_t value) noexcept {
    Value out = Value::of_kind(Value::Kind::uint64);
    out.payload_.natural = value;
    return out;
}

inline Value make_float(double value) noexcept {
    Value out = Value::of_kind(Value::Kind::float64);
    out.payload_.real = value;
    return out;
}

inline Value make_address(Value* target) noexcept {
    Value out = Value::of_kind(Value::Kind::address);
    out.payload_.target = target;
    return out;
}

inline Value make_string(std::string text) {
    Value out = Value::of_kind(Value::Kind::string);
    if (!text.empty()) {
        out.payload_.string = new StringCell{std::move(text), 1};
    }
    return out;
}

inline Value make_aggregate(std::uint32_t tag, std::vector<Value> items) {
    Value out = Value::of_kind(Value::Kind::aggregate);
    out.tag_ = tag;
    if (!items.empty()) {
        out.payload_.list = new ListCell{std::move(items), 1, false};
    }
    return out;
}

inline Value make_vector(std::vector<Value> items) {
    Value out = Value::of_kind(Value::Kind::vector);
    if (!items.empty()) {
        out.payload_.list = new ListCell{std::move(items), 1, false};
    }
    return out;
}

inline Value make_dictionary() noexcept {
    return Value::of_kind(Value::Kind::dictionary);
}

inline Value make_box(Value referent) {
    Value out = Value::of_kind(Value::Kind::box);
    out.payload_.box = new BoxCell{1, std::move(referent)};
    return out;
}

inline Value make_some(Value payload) {
    std::vector<Value> items;
    items.push_back(std::move(payload));
    return make_aggregate(ir::kSomeTag, std::move(items));
}

inline Value make_none() {
    return make_aggregate(ir::kNoneTag, {});
}

}  // namespace azri::vm_detail
