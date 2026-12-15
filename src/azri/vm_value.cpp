#include "azri/vm_value.hpp"

// The out-of-line half of Value's copy and destruction: the cell work, which
// scalars and addresses never reach. Copy on write: see the Value class comment.
namespace azri::vm_detail {

namespace {

ListCell* clone_list(const ListCell& cell) {
    return new ListCell{cell.items, 1, false};
}

DictionaryCell* clone_dictionary(const DictionaryCell& cell) {
    return new DictionaryCell{cell.items, cell.slots, cell.live, 1, false};
}

// Drops one reference to `cell`; the last one frees it.
template <typename Cell>
void drop(Cell* cell) noexcept {
    if (cell != nullptr && --cell->refs == 0) {
        delete cell;
    }
}

}  // namespace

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
            return;
    }
}

// Gives this value a clone of the cell it shares (refs > 1, so the count never
// reaches zero here), before text_mut, items_mut or dictionary_mut write. The
// clone exists before the count drops, so a failed allocation changes nothing.
void Value::unshare_cell() {
    switch (kind()) {
        case Kind::string: {
            StringCell* fresh = new StringCell{payload_.string->text, 1};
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

}  // namespace azri::vm_detail
