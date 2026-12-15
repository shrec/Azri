#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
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
// frees the cell, or lists it for reuse (Recycled cells, below). Copying a box
// adds a reference to its cell as before, so the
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
//
// Recycled cells (VM-12). When the last reference to a StringCell or ListCell
// goes, its contents are destroyed as delete destroys them (std::string::clear,
// std::vector::clear: the elements in the destructor's order, a nested cell
// released in turn), and the cell is then listed for reuse with its buffer
// capacity, unless its type's list already holds kCellCache cells or the buffer
// is over kCellCacheBytes (then it is deleted). Every creating path takes a
// listed cell first and fills its buffer: make_string, make_text,
// make_aggregate, make_aggregate_from (make_struct), make_single (a variant with
// a payload, Some), make_vector, the no-cell branch of text_mut and items_mut,
// unshare_cell and the clone of a pinned cell. A listed cell leaves the list
// empty, with refs 1 and pinned false, so no value sees a stale field, element
// or byte. The lists are per thread (no Value crosses threads, above) and in use
// only while a CellRecycling is alive on the thread; at thread exit they free
// their cells, and a release after that (a thread_local or static Value
// destroyed later) deletes directly. Dictionary and box cells are not recycled.
namespace azri::vm_detail {

class Value;
struct StringCell;
struct ListCell;
struct DictionaryCell;
struct BoxCell;

// Faults are malformed IR, never program behavior. In vm_builtins.cpp.
[[noreturn]] void fault(std::string_view problem);

// The two limits of the recycled cells (the class comment), each overridable by a
// compile definition so a build can measure other values without a code change:
//   AZRI_VM_CELL_CACHE        cells kept per type (StringCell, ListCell) and
//                             thread; 0 turns recycling off: every cell is new
//                             and delete, as before VM-12.
//   AZRI_VM_CELL_CACHE_BYTES  a cell whose buffer capacity is larger is freed,
//                             not kept.
// The defaults are hypotheses until measured (callgrind on bench/vm): 128 cells
// covers what one step of the hot benchmarks frees before it allocates again
// (copies: 33 ListCells per round, 32 Points and their List; strings: about 25
// cells per line) four times over; 1024 bytes keeps a 64-item list or a 1 KiB
// text. Together they bound what a thread keeps to 128 * (1024 + 48) bytes per
// type, and only while a run is in progress (CellRecycling).
#ifndef AZRI_VM_CELL_CACHE
inline constexpr std::size_t kCellCache = 128;
#else
inline constexpr std::size_t kCellCache = AZRI_VM_CELL_CACHE;
#endif
#ifndef AZRI_VM_CELL_CACHE_BYTES
inline constexpr std::size_t kCellCacheBytes = 1024;
#else
inline constexpr std::size_t kCellCacheBytes = AZRI_VM_CELL_CACHE_BYTES;
#endif

// A cell to fill: refs 1, unpinned, empty contents (a recycled one keeps its
// buffer capacity). In vm_value.cpp.
StringCell* acquire_string_cell();
ListCell* acquire_list_cell();

// Turns recycling on for the calling thread while one is alive: run_module and
// run_test_case hold one for the whole run. When the last one on the thread goes,
// its lists free their cells, so a thread keeps no cell between runs and a Value
// used outside a run (a test, a tool) is plain new and delete. Nests.
class CellRecycling {
public:
    CellRecycling();
    ~CellRecycling();
    CellRecycling(const CellRecycling&) = delete;
    CellRecycling& operator=(const CellRecycling&) = delete;
};

inline Value make_bool(bool value) noexcept;
inline Value make_signed(ir::Num num, std::int64_t value) noexcept;
inline Value make_unsigned(std::uint64_t value) noexcept;
inline Value make_float(double value) noexcept;
inline Value make_address(Value* target) noexcept;
inline Value make_string(std::string text);
// The string `head` + `tail`, copied straight into the cell's buffer.
inline Value make_text(std::string_view head, std::string_view tail = {});
inline Value make_aggregate(std::uint32_t tag, std::vector<Value> items);
// An aggregate whose items are `fields`, moved out of them (make_struct moves the
// fields from the operand stack, with no temporary vector).
inline Value make_aggregate_from(std::uint32_t tag, std::span<Value> fields);
// An aggregate with one item, `payload` (a variant with a payload, Some).
inline Value make_single(std::uint32_t tag, Value payload);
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

    // The text of a string that owns its cell alone (refs 1), for a built-in that
    // owns this value (popped it, never through an address) to change in place
    // (VM-12); nullptr for another kind, the empty string (no cell) or a shared
    // cell, which the built-in leaves as it is and copies from instead.
    std::string* text_alone() noexcept;

    // Sets the variant tag of an aggregate. The tag is in the Value, not in its
    // cell, so a value sharing the cell keeps its own (Some(x) -> Ok(x) in ok_or).
    void set_tag(std::uint32_t tag);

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
    friend Value make_text(std::string_view head, std::string_view tail);
    friend Value make_aggregate(std::uint32_t tag, std::vector<Value> items);
    friend Value make_aggregate_from(std::uint32_t tag, std::span<Value> fields);
    friend Value make_single(std::uint32_t tag, Value payload);
    friend Value make_vector(std::vector<Value> items);
    friend Value make_dictionary() noexcept;
    friend Value make_box(Value referent);

    // A value of `which` and `tag` whose cell holds `items` (make_aggregate,
    // make_vector); no cell for no items.
    static Value with_items(Kind which, std::uint32_t tag, std::vector<Value>& items);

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

// Each write accessor first gives this value a cell of its own: a new (or
// recycled) one when it has none, a clone when it shares one (unshare_cell, in
// vm_value.cpp).
inline std::string& Value::text_mut() {
    if (kind() != Kind::string) {
        fault("a string write to a value of another kind");
    }
    if (payload_.string == nullptr) {
        payload_.string = acquire_string_cell();
    } else if (payload_.string->refs > 1) {
        unshare_cell();
    }
    return payload_.string->text;
}

inline std::string* Value::text_alone() noexcept {
    if (kind() == Kind::string && payload_.string != nullptr && payload_.string->refs == 1) {
        return &payload_.string->text;
    }
    return nullptr;
}

inline void Value::set_tag(std::uint32_t tag) {
    if (kind() != Kind::aggregate) {
        fault("a tag write to a value that is not an aggregate");
    }
    tag_ = tag;
}

inline std::vector<Value>& Value::items_mut() {
    if (kind() != Kind::aggregate && kind() != Kind::vector) {
        fault("an item write to a value without items");
    }
    if (payload_.list == nullptr) {
        payload_.list = acquire_list_cell();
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

// The creating paths take their cell from acquire_*_cell (a recycled one while
// a CellRecycling is alive, see the class comment) and fill its buffer: a text or
// item list that fits the buffer is copied or moved into it, else the cell takes
// the argument's buffer, so no path allocates more than it did with new.
inline Value make_string(std::string text) {
    Value out = Value::of_kind(Value::Kind::string);
    if (!text.empty()) {
        out.payload_.string = acquire_string_cell();
        std::string& filled = out.payload_.string->text;
        if (filled.capacity() >= text.size()) {
            filled.assign(text);
        } else {
            filled.swap(text);
        }
    }
    return out;
}

inline Value make_text(std::string_view head, std::string_view tail) {
    Value out = Value::of_kind(Value::Kind::string);
    if (!head.empty() || !tail.empty()) {
        out.payload_.string = acquire_string_cell();
        std::string& filled = out.payload_.string->text;
        filled.reserve(head.size() + tail.size());
        filled.append(head.data(), head.size());
        filled.append(tail.data(), tail.size());
    }
    return out;
}

inline Value Value::with_items(Kind which, std::uint32_t tag, std::vector<Value>& items) {
    Value out = of_kind(which);
    out.tag_ = tag;
    if (!items.empty()) {
        out.payload_.list = acquire_list_cell();
        std::vector<Value>& filled = out.payload_.list->items;
        if (filled.capacity() >= items.size()) {
            filled.assign(std::make_move_iterator(items.begin()),
                          std::make_move_iterator(items.end()));
        } else {
            filled.swap(items);
        }
    }
    return out;
}

inline Value make_aggregate(std::uint32_t tag, std::vector<Value> items) {
    return Value::with_items(Value::Kind::aggregate, tag, items);
}

inline Value make_aggregate_from(std::uint32_t tag, std::span<Value> fields) {
    Value out = Value::of_kind(Value::Kind::aggregate);
    out.tag_ = tag;
    if (!fields.empty()) {
        out.payload_.list = acquire_list_cell();
        out.payload_.list->items.assign(std::make_move_iterator(fields.begin()),
                                        std::make_move_iterator(fields.end()));
    }
    return out;
}

inline Value make_single(std::uint32_t tag, Value payload) {
    Value out = Value::of_kind(Value::Kind::aggregate);
    out.tag_ = tag;
    out.payload_.list = acquire_list_cell();
    out.payload_.list->items.push_back(std::move(payload));
    return out;
}

inline Value make_vector(std::vector<Value> items) {
    return Value::with_items(Value::Kind::vector, 0, items);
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
    return make_single(ir::kSomeTag, std::move(payload));
}

inline Value make_none() {
    return make_aggregate(ir::kNoneTag, {});
}

}  // namespace azri::vm_detail
