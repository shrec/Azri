#include "azri/vm_value.hpp"

#include <cstddef>
#include <vector>

// The out-of-line half of Value's copy and destruction: the cell work, which
// scalars and addresses never reach. Copy on write: see the Value class comment;
// the recycled cells: its last paragraph.
namespace azri::vm_detail {

namespace {

// The listed cells of one type. `cells` is reserved for `limit` once, when the
// lists are made, so listing a cell never allocates and release_cell stays
// noexcept.
template <typename Cell>
struct FreeList {
    std::vector<Cell*> cells;
    std::size_t limit = kCellCache;

    Cell* take() noexcept {
        if (cells.empty()) {
            return nullptr;
        }
        Cell* cell = cells.back();
        cells.pop_back();
        return cell;
    }

    bool keep(Cell* cell) noexcept {
        if (cells.size() >= limit) {
            return false;
        }
        cells.push_back(cell);
        return true;
    }

    void drain() noexcept {
        for (Cell* cell : cells) {
            delete cell;
        }
        cells.clear();
    }
};

// The lists of one thread: made by its first CellRecycling (lists_of_thread),
// destroyed at thread exit, which frees every listed cell.
struct CellLists {
    CellLists();
    CellLists(const CellLists&) = delete;
    CellLists& operator=(const CellLists&) = delete;
    ~CellLists();

    void drain() noexcept {
        strings.drain();
        lists.drain();
        wides.drain();
    }

    FreeList<StringCell> strings;
    FreeList<ListCell> lists;
    FreeList<WideCell> wides;
};

// Trivially destructible, so still readable while the thread's thread_locals and
// the statics are destroyed. active_lists: this thread's lists while a
// CellRecycling is alive, else null. recycling_depth: the live CellRecycling
// objects. lists_gone: set when the lists are destroyed, so a later CellRecycling
// (opened by a thread_local or static destructor) never makes them again, and
// every acquire and release under it takes new and delete directly.
constinit thread_local CellLists* active_lists = nullptr;
constinit thread_local std::size_t recycling_depth = 0;
constinit thread_local bool lists_gone = false;

CellLists::CellLists() {
    strings.cells.reserve(strings.limit);
    lists.cells.reserve(lists.limit);
    wides.cells.reserve(wides.limit);
}

CellLists::~CellLists() {
    lists_gone = true;
    active_lists = nullptr;
    drain();
}

CellLists& lists_of_thread() {
    thread_local CellLists made;
    return made;
}

// The last reference to `cell` went. Its contents are destroyed as delete would
// destroy them; then it is listed while recycling is on and the limits allow,
// else deleted.
void retire(StringCell* cell) noexcept {
    if (active_lists != nullptr && cell->text.capacity() <= kCellCacheBytes) {
        cell->text.clear();
        if (active_lists->strings.keep(cell)) {
            return;
        }
    }
    delete cell;
}

void retire(ListCell* cell) noexcept {
    if (active_lists != nullptr && cell->items.capacity() <= kCellCacheBytes / sizeof(Value)) {
        cell->items.clear();  // a nested cell retires here, before this one is listed
        if (active_lists != nullptr && active_lists->lists.keep(cell)) {
            return;
        }
    }
    delete cell;
}

// Four limbs and a count: nothing to destroy, and make_wide writes every limb.
void retire(WideCell* cell) noexcept {
    if (active_lists != nullptr && active_lists->wides.keep(cell)) {
        return;
    }
    delete cell;
}

void retire(DictionaryCell* cell) noexcept {
    delete cell;
}

void retire(BoxCell* cell) noexcept {
    delete cell;
}

// A clone takes a listed cell like every creating path; a failed copy frees it.
StringCell* clone_string(const StringCell& cell) {
    StringCell* fresh = acquire_string_cell();
    try {
        fresh->text.assign(cell.text);
    } catch (...) {
        delete fresh;
        throw;
    }
    return fresh;
}

ListCell* clone_list(const ListCell& cell) {
    ListCell* fresh = acquire_list_cell();
    try {
        fresh->items.assign(cell.items.begin(), cell.items.end());
    } catch (...) {
        delete fresh;
        throw;
    }
    return fresh;
}

DictionaryCell* clone_dictionary(const DictionaryCell& cell) {
    return new DictionaryCell{cell.items, cell.slots, cell.live, 1, false};
}

// Drops one reference to `cell`; the last one retires it.
template <typename Cell>
void drop(Cell* cell) noexcept {
    if (cell != nullptr && --cell->refs == 0) {
        retire(cell);
    }
}

}  // namespace

StringCell* acquire_string_cell() {
    if (active_lists != nullptr) {
        if (StringCell* cell = active_lists->strings.take()) {
            cell->refs = 1;
            return cell;
        }
    }
    return new StringCell{};
}

ListCell* acquire_list_cell() {
    if (active_lists != nullptr) {
        if (ListCell* cell = active_lists->lists.take()) {
            cell->refs = 1;
            cell->pinned = false;
            return cell;
        }
    }
    return new ListCell{};
}

WideCell* acquire_wide_cell() {
    if (active_lists != nullptr) {
        if (WideCell* cell = active_lists->wides.take()) {
            cell->refs = 1;
            return cell;
        }
    }
    return new WideCell{};
}

// With AZRI_VM_CELL_CACHE=0 the lists are never made, so active_lists stays null.
CellRecycling::CellRecycling() {
    if (kCellCache > 0 && recycling_depth == 0 && !lists_gone) {
        active_lists = &lists_of_thread();
    }
    ++recycling_depth;
}

CellRecycling::~CellRecycling() {
    if (--recycling_depth == 0 && active_lists != nullptr) {
        CellLists* ending = active_lists;
        active_lists = nullptr;
        ending->drain();
    }
}

// Called on a fresh bitwise copy: the copy adds one reference to the cell it
// shares, except that a pinned cell (an address into it was handed out) is
// never shared, so the copy gets its own clone of it.
void Value::copy_cell() {
    switch (kind()) {
        case Kind::string:
            if (payload_.string != nullptr) {
                ++payload_.string->refs;
            }
            return;
        case Kind::aggregate:
        case Kind::vector:
            if (payload_.list != nullptr) {
                if (payload_.list->pinned) {
                    payload_.list = clone_list(*payload_.list);
                } else {
                    ++payload_.list->refs;
                }
            }
            return;
        case Kind::dictionary:
            if (payload_.dictionary != nullptr) {
                if (payload_.dictionary->pinned) {
                    payload_.dictionary = clone_dictionary(*payload_.dictionary);
                } else {
                    ++payload_.dictionary->refs;
                }
            }
            return;
        case Kind::box:
            if (payload_.box != nullptr) {
                ++payload_.box->refs;
            }
            return;
        case Kind::int256:
        case Kind::uint256:
            ++payload_.wide->refs;  // never pinned: no address points into it
            return;
        default:
            return;
    }
}

// Every cell goes with its last reference.
void Value::release_cell() noexcept {
    switch (kind()) {
        case Kind::string:
            drop(payload_.string);
            return;
        case Kind::aggregate:
        case Kind::vector:
            drop(payload_.list);
            return;
        case Kind::dictionary:
            drop(payload_.dictionary);
            return;
        case Kind::box:
            drop(payload_.box);
            return;
        default:
            // Int256 and UInt256 sit here, not as cases: with them the eight contiguous
            // cases became a jump table and cost bench/vm/strings +0.5% (-O2) and +0.7%
            // (-O3) callgrind Ir; this keeps the compare chain the other kinds had.
            if (kind() >= Kind::int256) [[unlikely]] {
                drop(payload_.wide);
            }
            return;
    }
}

// Gives this value a clone of the cell it shares (refs > 1, so the count never
// reaches zero here), before text_mut, items_mut or dictionary_mut write. The
// clone exists before the count drops, so a failed allocation changes nothing.
void Value::unshare_cell() {
    switch (kind()) {
        case Kind::string: {
            StringCell* fresh = clone_string(*payload_.string);
            --payload_.string->refs;
            payload_.string = fresh;
            return;
        }
        case Kind::aggregate:
        case Kind::vector: {
            ListCell* fresh = clone_list(*payload_.list);
            --payload_.list->refs;
            payload_.list = fresh;
            return;
        }
        case Kind::dictionary: {
            DictionaryCell* fresh = clone_dictionary(*payload_.dictionary);
            --payload_.dictionary->refs;
            payload_.dictionary = fresh;
            return;
        }
        default:
            fault("unshare_cell on a value without a shared cell");
    }
}

const void* Value::cell() const noexcept {
    switch (kind()) {
        case Kind::string:
            return payload_.string;
        case Kind::aggregate:
        case Kind::vector:
            return payload_.list;
        case Kind::dictionary:
            return payload_.dictionary;
        case Kind::box:
            return payload_.box;
        case Kind::int256:
        case Kind::uint256:
            return payload_.wide;
        default:
            return nullptr;
    }
}

std::size_t Value::cell_refs() const noexcept {
    switch (kind()) {
        case Kind::string:
            return payload_.string == nullptr ? std::size_t{0} : payload_.string->refs;
        case Kind::aggregate:
        case Kind::vector:
            return payload_.list == nullptr ? std::size_t{0} : payload_.list->refs;
        case Kind::dictionary:
            return payload_.dictionary == nullptr ? std::size_t{0} : payload_.dictionary->refs;
        case Kind::box:
            return payload_.box == nullptr ? std::size_t{0} : payload_.box->refs;
        case Kind::int256:
        case Kind::uint256:
            return payload_.wide->refs;
        default:
            return 0;
    }
}

bool Value::cell_pinned() const noexcept {
    switch (kind()) {
        case Kind::aggregate:
        case Kind::vector:
            return payload_.list != nullptr && payload_.list->pinned;
        case Kind::dictionary:
            return payload_.dictionary != nullptr && payload_.dictionary->pinned;
        default:
            return false;
    }
}

// The cold half of OperandStack (vm_value.hpp, VM-15). A buffer at least twice the
// old one with `room` free Values above the top; the live Values relocate bitwise
// (no reference count changes, no destructor) and the old buffer is freed. A failed
// allocation leaves the stack as it was.
void OperandStack::grow(std::size_t room) {
    const std::size_t used = size();
    std::size_t next = capacity() == 0 ? kFirstCapacity : 2 * capacity();
    while (next - used < room) {
        next *= 2;
    }
    auto* const fresh = static_cast<Value*>(::operator new(next * sizeof(Value)));
    // __restrict: `fresh` was just allocated, so it cannot overlap the old buffer.
    Value* __restrict to = fresh;
    const Value* __restrict from = base_;
    for (std::size_t index = 0; index < used; ++index) {
        ::new (static_cast<void*>(to + index)) Value(Value::Relocate{}, from[index]);
    }
    ::operator delete(static_cast<void*>(base_));
    base_ = fresh;
    top_ = fresh + used;
    end_ = fresh + next;
}

// push on a full buffer. `value` is taken or copied before the growth frees the old
// buffer, which it may lie in (a dup pushes a copy of the top Value).
void OperandStack::push_grown(Value&& value) {
    Value taken(std::move(value));
    grow(1);
    push_unchecked(std::move(taken));
}

void OperandStack::push_grown(const Value& value) {
    Value copy(value);
    grow(1);
    push_unchecked(std::move(copy));
}

}  // namespace azri::vm_detail
