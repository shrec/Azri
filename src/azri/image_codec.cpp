#include "azri/image_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace azri {

namespace {

constexpr std::string_view image_magic = "AZRIIMG1";

// The source files of one image (a program of at most this many modules).
constexpr std::uint32_t max_files = 65536;

// A type nests at most this deep; a corrupt image cannot recurse further.
constexpr int max_type_depth = 64;

class Writer {
public:
    void u8(std::uint8_t value) { out_.push_back(static_cast<char>(value)); }

    void u32(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void u64(std::uint64_t value) {
        for (int shift = 0; shift < 64; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void f64(double value) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        u64(bits);
    }

    void str(std::string_view text) {
        u32(static_cast<std::uint32_t>(text.size()));
        out_.append(text);
    }

    void raw(std::string_view text) { out_.append(text); }

    std::string take() { return std::move(out_); }

private:
    std::string out_;
};

class Reader {
public:
    explicit Reader(std::string_view bytes) : bytes_(bytes) {}

    bool ok() const { return ok_; }
    bool done() const { return pos_ == bytes_.size(); }
    void fail() { ok_ = false; }

    std::uint8_t u8() {
        if (pos_ >= bytes_.size()) {
            ok_ = false;
            return 0;
        }
        return static_cast<std::uint8_t>(bytes_[pos_++]);
    }

    std::uint32_t u32() {
        std::uint32_t value = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(u8()) << shift;
        }
        return value;
    }

    std::uint64_t u64() {
        std::uint64_t value = 0;
        for (int shift = 0; shift < 64; shift += 8) {
            value |= static_cast<std::uint64_t>(u8()) << shift;
        }
        return value;
    }

    double f64() {
        const std::uint64_t bits = u64();
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }

    std::string str() {
        const std::uint32_t size = u32();
        if (!ok_ || size > bytes_.size() - pos_) {
            ok_ = false;
            return {};
        }
        std::string text(bytes_.substr(pos_, size));
        pos_ += size;
        return text;
    }

    // An element count: no larger than the bytes left, since every element
    // takes at least one byte.
    std::uint32_t count() {
        const std::uint32_t size = u32();
        if (!ok_ || size > bytes_.size() - pos_) {
            ok_ = false;
            return 0;
        }
        return size;
    }

    bool expect(std::string_view text) {
        if (bytes_.size() - pos_ < text.size() || bytes_.substr(pos_, text.size()) != text) {
            ok_ = false;
            return false;
        }
        pos_ += text.size();
        return true;
    }

private:
    std::string_view bytes_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

template <typename E>
E read_enum(Reader& in, E last) {
    const std::uint8_t value = in.u8();
    if (value > static_cast<std::uint8_t>(last)) {
        in.fail();
        return E{};
    }
    return static_cast<E>(value);
}

void put_type(Writer& out, const ir::Type& type) {
    out.u8(static_cast<std::uint8_t>(type.kind));
    out.u32(type.decl);
    out.u32(static_cast<std::uint32_t>(type.args.size()));
    for (const ir::Type& argument : type.args) {
        put_type(out, argument);
    }
}

ir::Type get_type(Reader& in, int depth) {
    ir::Type type;
    type.kind = read_enum(in, ir::TypeKind::uint256);
    type.decl = in.u32();
    const std::uint32_t arguments = in.count();
    if (depth >= max_type_depth && arguments > 0) {
        in.fail();
        return type;
    }
    for (std::uint32_t i = 0; i < arguments && in.ok(); ++i) {
        type.args.push_back(get_type(in, depth + 1));
    }
    return type;
}

void put_local(Writer& out, const ir::Local& local) {
    out.str(local.name);
    put_type(out, local.type);
}

ir::Local get_local(Reader& in) {
    ir::Local local;
    local.name = in.str();
    local.type = get_type(in, 0);
    return local;
}

void put_locals(Writer& out, const std::vector<ir::Local>& locals) {
    out.u32(static_cast<std::uint32_t>(locals.size()));
    for (const ir::Local& local : locals) {
        put_local(out, local);
    }
}

std::vector<ir::Local> get_locals(Reader& in) {
    std::vector<ir::Local> locals;
    const std::uint32_t size = in.count();
    for (std::uint32_t i = 0; i < size && in.ok(); ++i) {
        locals.push_back(get_local(in));
    }
    return locals;
}

void put_instruction(Writer& out, const ir::Instruction& instruction) {
    out.u8(static_cast<std::uint8_t>(instruction.op));
    out.u8(static_cast<std::uint8_t>(instruction.num));
    out.u8(static_cast<std::uint8_t>(instruction.builtin));
    out.u32(instruction.a);
    out.u32(instruction.b);
    out.u64(static_cast<std::uint64_t>(instruction.integer));
    out.u64(instruction.natural);
    out.f64(instruction.real);
    out.str(instruction.text);
    out.u32(static_cast<std::uint32_t>(instruction.targets.size()));
    for (const std::uint32_t target : instruction.targets) {
        out.u32(target);
    }
    out.u32(instruction.span.start);
    out.u32(instruction.span.end);
}

ir::Instruction get_instruction(Reader& in) {
    ir::Instruction instruction;
    instruction.op = read_enum(in, ir::Op::expect);
    instruction.num = read_enum(in, ir::Num::uint256);
    instruction.builtin = read_enum(in, ir::Builtin::write_stderr);  // the last built-in
    instruction.a = in.u32();
    instruction.b = in.u32();
    instruction.integer = static_cast<std::int64_t>(in.u64());
    instruction.natural = in.u64();
    instruction.real = in.f64();
    instruction.text = in.str();
    const std::uint32_t targets = in.count();
    for (std::uint32_t i = 0; i < targets && in.ok(); ++i) {
        instruction.targets.push_back(in.u32());
    }
    instruction.span.start = in.u32();
    instruction.span.end = in.u32();
    return instruction;
}

void put_function(Writer& out, const ir::Function& function) {
    out.str(function.name);
    out.u32(function.param_count);
    put_locals(out, function.locals);
    put_type(out, function.result);
    out.u32(static_cast<std::uint32_t>(function.code.size()));
    for (const ir::Instruction& instruction : function.code) {
        put_instruction(out, instruction);
    }
    out.u32(function.file);
}

ir::Function get_function(Reader& in) {
    ir::Function function;
    function.name = in.str();
    function.param_count = in.u32();
    function.locals = get_locals(in);
    function.result = get_type(in, 0);
    const std::uint32_t size = in.count();
    for (std::uint32_t i = 0; i < size && in.ok(); ++i) {
        function.code.push_back(get_instruction(in));
    }
    function.file = in.u32();
    return function;
}

void put_declarations(Writer& out, const ir::Module& module) {
    out.u32(static_cast<std::uint32_t>(module.structs.size()));
    for (const ir::StructDecl& decl : module.structs) {
        out.str(decl.name);
        put_locals(out, decl.fields);
    }
    out.u32(static_cast<std::uint32_t>(module.enums.size()));
    for (const ir::EnumDecl& decl : module.enums) {
        out.str(decl.name);
        out.u32(static_cast<std::uint32_t>(decl.variants.size()));
        for (std::size_t i = 0; i < decl.variants.size(); ++i) {
            out.str(decl.variants[i]);
            const bool has_payload = i < decl.payloads.size() && decl.payloads[i].has_value();
            out.u8(has_payload ? 1 : 0);
            if (has_payload) {
                put_type(out, *decl.payloads[i]);
            }
        }
    }
    out.u32(static_cast<std::uint32_t>(module.semantics.size()));
    for (const ir::SemanticDecl& decl : module.semantics) {
        out.str(decl.name);
        put_type(out, decl.base);
    }
}

void get_declarations(Reader& in, ir::Module& module) {
    const std::uint32_t structs = in.count();
    for (std::uint32_t i = 0; i < structs && in.ok(); ++i) {
        ir::StructDecl decl;
        decl.name = in.str();
        decl.fields = get_locals(in);
        module.structs.push_back(std::move(decl));
    }
    const std::uint32_t enums = in.count();
    for (std::uint32_t i = 0; i < enums && in.ok(); ++i) {
        ir::EnumDecl decl;
        decl.name = in.str();
        const std::uint32_t variants = in.count();
        for (std::uint32_t v = 0; v < variants && in.ok(); ++v) {
            decl.variants.push_back(in.str());
            if (in.u8() == 1) {
                decl.payloads.emplace_back(get_type(in, 0));
            } else {
                decl.payloads.emplace_back(std::nullopt);
            }
        }
        module.enums.push_back(std::move(decl));
    }
    const std::uint32_t semantics = in.count();
    for (std::uint32_t i = 0; i < semantics && in.ok(); ++i) {
        ir::SemanticDecl decl;
        decl.name = in.str();
        decl.base = get_type(in, 0);
        module.semantics.push_back(std::move(decl));
    }
}

}  // namespace

std::string encode_image(const ir::Module& module) {
    Writer out;
    out.raw(image_magic);
    put_declarations(out, module);
    out.u32(static_cast<std::uint32_t>(module.functions.size()));
    for (const ir::Function& function : module.functions) {
        put_function(out, function);
    }
    out.u8(module.entry ? 1 : 0);
    out.u32(module.entry ? *module.entry : 0);
    out.u32(static_cast<std::uint32_t>(module.tests.size()));
    for (const ir::TestCase& test_case : module.tests) {
        out.str(test_case.target);
        out.str(test_case.label);
        out.u32(test_case.function);
    }
    out.u32(static_cast<std::uint32_t>(module.files.size()));
    return out.take();
}

std::optional<ir::Module> decode_image(std::string_view bytes) {
    Reader in(bytes);
    if (!in.expect(image_magic)) {
        return std::nullopt;
    }
    ir::Module module;
    get_declarations(in, module);
    const std::uint32_t functions = in.count();
    for (std::uint32_t i = 0; i < functions && in.ok(); ++i) {
        module.functions.push_back(get_function(in));
    }
    const bool has_entry = in.u8() == 1;
    const std::uint32_t entry = in.u32();
    if (has_entry) {
        module.entry = entry;
    }
    const std::uint32_t tests = in.count();
    for (std::uint32_t i = 0; i < tests && in.ok(); ++i) {
        ir::TestCase test_case;
        test_case.target = in.str();
        test_case.label = in.str();
        test_case.function = in.u32();
        module.tests.push_back(std::move(test_case));
    }
    const std::uint32_t files = in.u32();
    if (files > max_files) {
        return std::nullopt;
    }
    module.files.resize(files);
    if (!in.ok() || !in.done() || ir::verify(module)) {
        return std::nullopt;
    }
    return module;
}

}  // namespace azri
