#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ir.hpp"
#include "azri/vm.hpp"

// E2-05 (reference §4.6): is_ascii_digit, is_ascii_letter and is_ascii_space run in
// the VM, answer false for every other value, and never panic.
namespace {

namespace ir = azri::ir;
using ir::Builtin;
using ir::Num;
using ir::Op;

// Runs `code`, which leaves one value, and returns what to_string prints for it.
std::string show(std::vector<ir::Instruction> code) {
    code.push_back(ir::make_builtin(Builtin::to_string, azri::Span{}));
    code.push_back(ir::make_builtin(Builtin::print, azri::Span{}));
    code.push_back(ir::make(Op::pop));
    code.push_back(ir::make_variant(ir::kExitSuccessTag, false));
    code.push_back(ir::make(Op::ret));
    ir::Function main;
    main.name = "main";
    main.result = ir::make_type(ir::TypeKind::exit_code);
    main.code = std::move(code);
    ir::Module module;
    module.path = "classify.azr";
    module.text = "\n";
    module.functions.push_back(std::move(main));
    module.entry = 0;
    std::ostringstream out;
    std::ostringstream err;
    const azri::RunResult result = azri::run_module(module, {}, out, err, {});
    REQUIRE(result.exit_code == 0);
    REQUIRE_FALSE(result.panic.has_value());
    const std::string text = out.str();
    REQUIRE(!text.empty());
    return text.substr(0, text.size() - 1);
}

bool classify(Builtin which, std::int64_t byte) {
    return show({ir::push_int(Num::int64, byte), ir::make_builtin(which, azri::Span{})}) == "true";
}

bool byte_classify(Builtin which, std::int64_t index, std::string text) {
    return show({ir::push_string(std::move(text)), ir::push_int(Num::int64, index),
                 ir::make_builtin(Builtin::string_byte_at, azri::Span{}),
                 ir::make_builtin(which, azri::Span{})}) == "true";
}

}  // namespace

TEST_CASE("is_ascii_digit is true exactly for 48..57") {
    for (const std::int64_t byte : {-1, 0, 47, 256}) {
        CHECK_FALSE(classify(Builtin::is_ascii_digit, byte));
    }
    for (const std::int64_t byte : {48, 53, 57}) {
        CHECK(classify(Builtin::is_ascii_digit, byte));
    }
    for (const std::int64_t byte : {58, 65, 255}) {
        CHECK_FALSE(classify(Builtin::is_ascii_digit, byte));
    }
}

TEST_CASE("is_ascii_letter is true exactly for 65..90 and 97..122") {
    for (const std::int64_t byte : {-1, 48, 64, 91, 96, 123, 255, 256}) {
        CHECK_FALSE(classify(Builtin::is_ascii_letter, byte));
    }
    for (const std::int64_t byte : {65, 77, 90, 97, 109, 122}) {
        CHECK(classify(Builtin::is_ascii_letter, byte));
    }
}

TEST_CASE("is_ascii_space is true exactly for 32, 9, 13 and 10") {
    for (const std::int64_t byte : {9, 10, 13, 32}) {
        CHECK(classify(Builtin::is_ascii_space, byte));
    }
    for (const std::int64_t byte : {-1, 0, 8, 11, 12, 14, 31, 33, 255, 256}) {
        CHECK_FALSE(classify(Builtin::is_ascii_space, byte));
    }
}

TEST_CASE("a non-ASCII byte from byte_at is no digit, letter or space") {
    // "é" is the UTF-8 bytes 0xC3 0xA9.
    const std::string text = "\xC3\xA9";
    for (const std::int64_t index : {0, 1}) {
        CHECK_FALSE(byte_classify(Builtin::is_ascii_digit, index, text));
        CHECK_FALSE(byte_classify(Builtin::is_ascii_letter, index, text));
        CHECK_FALSE(byte_classify(Builtin::is_ascii_space, index, text));
    }
    CHECK(byte_classify(Builtin::is_ascii_letter, 0, "a\xC3\xA9"));
}
