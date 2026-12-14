#include "azri/vm_value.hpp"

// The out-of-line half of Value's copy and destruction: the cell work, which
// scalars and addresses never reach.
namespace azri::vm_detail {

// Called on a fresh bitwise copy: a string, aggregate, vector or dictionary gets
// its own copy of the cell, a box one more reference to the shared one.
void Value::copy_cell() {
    switch (kind()) {
        case Kind::string:
            if (payload_.string != nullptr) {
                payload_.string = new StringCell(*payload_.string);
            }
            return;
        case Kind::aggregate:
        case Kind::vector:
            if (payload_.list != nullptr) {
                payload_.list = new ListCell(*payload_.list);
            }
            return;
        case Kind::dictionary:
            if (payload_.dictionary != nullptr) {
                payload_.dictionary = new DictionaryCell(*payload_.dictionary);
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

// A box cell goes with its last reference; every other cell has one owner.
void Value::release_cell() noexcept {
    switch (kind()) {
        case Kind::string:
            delete payload_.string;
            return;
        case Kind::aggregate:
        case Kind::vector:
            delete payload_.list;
            return;
        case Kind::dictionary:
            delete payload_.dictionary;
            return;
        case Kind::box:
            if (payload_.box != nullptr && --payload_.box->refs == 0) {
                delete payload_.box;
            }
            return;
        default:
            return;
    }
}

}  // namespace azri::vm_detail
