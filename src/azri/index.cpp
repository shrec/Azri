#include "azri/index.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <variant>

namespace azri {

namespace {

using ItemSet = std::vector<const ast::Item*>;

void add_unique(ItemSet& set, const ast::Item* item) {
    if (item != nullptr && std::find(set.begin(), set.end(), item) == set.end()) {
        set.push_back(item);
    }
}

// Walks one item and records the user functions it calls and the user types it
// names (a type expression, a struct literal, a variant or a pattern).
class Collector {
public:
    explicit Collector(const ResolvedProgram& resolved) : resolved_(resolved) {}

    void collect(const ast::Item& item) {
        std::visit([this](const auto& node) { on_item(node); }, item.node);
    }

    const ItemSet& calls() const { return calls_; }
    const ItemSet& types() const { return types_; }

private:
    void on_item(const ast::FnDecl& node) {
        for (const ast::Param& param : node.params) {
            visit_type(param.type);
        }
        visit_type(node.return_type);
        visit_clauses(node.clauses);
        visit_block(node.body);
    }

    void on_item(const ast::EntryDecl& node) {
        visit_type(node.return_type);
        visit_clauses(node.clauses);
        visit_block(node.body);
    }

    void on_item(const ast::StructDecl& node) {
        for (const ast::FieldDecl& field : node.fields) {
            visit_type(field.type);
        }
    }

    void on_item(const ast::EnumDecl& node) {
        for (const ast::VariantDecl& variant : node.variants) {
            if (variant.payload.has_value()) {
                visit_type(*variant.payload);
            }
        }
    }

    void on_item(const ast::TypeDecl& node) { visit_type(node.base); }

    void on_item(const ast::TestDecl& node) {
        for (const ast::TestCase& test_case : node.cases) {
            for (const ast::StmtPtr& stmt : test_case.body) {
                visit_stmt_ptr(stmt);
            }
        }
    }

    void visit_clauses(const ast::Clauses& clauses) {
        for (const ast::ContractClause& clause : clauses.requires_clauses) {
            visit_ptr(clause.condition);
        }
        for (const ast::ContractClause& clause : clauses.ensures_clauses) {
            visit_ptr(clause.condition);
        }
    }

    void visit_type(const ast::TypeExpr& type) {
        if (const TypeBinding* binding = resolved_.type(type)) {
            add_unique(types_, binding->item);
        }
        for (const ast::TypeExpr& argument : type.args) {
            visit_type(argument);
        }
    }

    void visit_block(const ast::Block& block) {
        for (const ast::StmtPtr& stmt : block.stmts) {
            visit_stmt_ptr(stmt);
        }
    }

    void visit_stmt_ptr(const ast::StmtPtr& stmt) {
        if (stmt) {
            std::visit([this](const auto& node) { on_stmt(node); }, stmt->node);
        }
    }

    void visit_pattern(const ast::Pattern& pattern) {
        if (const VariantBinding* variant = resolved_.variant(pattern)) {
            add_unique(types_, variant->enum_item);
        }
    }

    void on_stmt(const ast::LetStmt& node) {
        if (node.type.has_value()) {
            visit_type(*node.type);
        }
        visit_ptr(node.value);
    }

    void on_stmt(const ast::AssignStmt& node) {
        visit_ptr(node.target);
        visit_ptr(node.value);
    }

    void on_stmt(const ast::IfStmt& node) {
        visit_ptr(node.condition);
        visit_block(node.then_block);
        visit_stmt_ptr(node.else_if);
        if (node.else_block.has_value()) {
            visit_block(*node.else_block);
        }
    }

    void on_stmt(const ast::WhileStmt& node) {
        visit_ptr(node.condition);
        visit_block(node.body);
    }

    void on_stmt(const ast::ForStmt& node) {
        visit_type(node.type);
        visit_ptr(node.collection);
        visit_block(node.body);
    }

    void on_stmt(const ast::MatchStmt& node) {
        visit_ptr(node.scrutinee);
        for (const ast::MatchArm& arm : node.arms) {
            visit_pattern(arm.pattern);
            if (const auto* block = std::get_if<ast::Block>(&arm.body)) {
                visit_block(*block);
            } else {
                visit_stmt_ptr(std::get<ast::StmtPtr>(arm.body));
            }
        }
    }

    void on_stmt(const ast::ReturnStmt& node) { visit_ptr(node.value); }
    void on_stmt(const ast::ExpectStmt& node) { visit_ptr(node.condition); }
    void on_stmt(const ast::ExprStmt& node) { visit_ptr(node.expr); }

    void visit_ptr(const ast::ExprPtr& expr) {
        if (expr) {
            std::visit([this, &expr](const auto& node) { on_expr(node, *expr); }, expr->node);
        }
    }

    void visit_args(const std::vector<ast::Arg>& args) {
        for (const ast::Arg& arg : args) {
            visit_ptr(arg.value);
        }
    }

    // Literals, names and `result` name no user function and no user type.
    template <typename Node>
    void on_expr(const Node&, const ast::Expr&) {}

    void on_expr(const ast::CallExpr& node, const ast::Expr& expr) {
        const ValueBinding* binding = resolved_.value(expr);
        if (binding != nullptr && binding->kind == ValueKind::function) {
            add_unique(calls_, binding->function);
        }
        visit_args(node.args);
    }

    void on_expr(const ast::VariantExpr& node, const ast::Expr& expr) {
        if (node.enum_type.has_value()) {
            visit_type(*node.enum_type);
        }
        if (const VariantBinding* variant = resolved_.variant(expr)) {
            add_unique(types_, variant->enum_item);
        }
        visit_ptr(node.payload);
    }

    void on_expr(const ast::StaticCallExpr& node, const ast::Expr&) {
        visit_type(node.type);
        visit_args(node.args);
    }

    void on_expr(const ast::StructLiteralExpr& node, const ast::Expr& expr) {
        if (const TypeBinding* binding = resolved_.struct_literal(expr)) {
            add_unique(types_, binding->item);
        }
        for (const ast::FieldInit& field : node.fields) {
            visit_ptr(field.value);
        }
    }

    void on_expr(const ast::ParenExpr& node, const ast::Expr&) { visit_ptr(node.inner); }
    void on_expr(const ast::FieldExpr& node, const ast::Expr&) { visit_ptr(node.base); }

    void on_expr(const ast::MethodCallExpr& node, const ast::Expr&) {
        visit_ptr(node.receiver);
        visit_args(node.args);
    }

    void on_expr(const ast::IndexExpr& node, const ast::Expr&) {
        visit_ptr(node.base);
        visit_ptr(node.index);
    }

    void on_expr(const ast::UnaryExpr& node, const ast::Expr&) { visit_ptr(node.operand); }

    void on_expr(const ast::BinaryExpr& node, const ast::Expr&) {
        visit_ptr(node.lhs);
        visit_ptr(node.rhs);
    }

    void on_expr(const ast::PlaceOpExpr& node, const ast::Expr&) { visit_ptr(node.operand); }
    void on_expr(const ast::TryExpr& node, const ast::Expr&) { visit_ptr(node.operand); }

    const ResolvedProgram& resolved_;
    ItemSet calls_;
    ItemSet types_;
};

// The clauses and header of a fn or entry item; null clauses for any other item.
struct Callable {
    const ast::Clauses* clauses = nullptr;
    Span header{};
};

Callable callable_of(const ast::Item& item) {
    if (const auto* fn = std::get_if<ast::FnDecl>(&item.node)) {
        return {&fn->clauses, fn->header_span};
    }
    if (const auto* entry = std::get_if<ast::EntryDecl>(&item.node)) {
        return {&entry->clauses, entry->header_span};
    }
    return {};
}

bool is_test(const ast::Item& item) {
    return std::holds_alternative<ast::TestDecl>(item.node);
}

class Builder {
public:
    Builder(const SourceFile& source, const ast::File& file, const ResolvedProgram& resolved,
            const TypedProgram& typed)
        : source_(source), file_(file), resolved_(resolved), typed_(typed) {}

    SymbolIndex run() {
        number_items();
        create_symbols();
        for (const ast::Item& item : file_.items) {
            link(item);
        }
        return std::move(index_);
    }

private:
    void number_items() {
        const std::vector<OutlineItem> outlined = outline(source_, file_);
        std::size_t next = 0;
        for (const OutlineItem& entry : outlined) {
            if (entry.kind != "module" && next < file_.items.size()) {
                address_of_.emplace(&file_.items[next], entry.address);
                ++next;
            }
        }
    }

    void create_symbols() {
        for (const ast::Item& item : file_.items) {
            const auto address = address_of_.find(&item);
            if (is_test(item) || address == address_of_.end()) {
                continue;
            }
            position_.emplace(address->second, index_.symbols.size());
            SymbolInfo info;
            info.address = address->second;
            index_.symbols.push_back(std::move(info));
        }
    }

    SymbolInfo* symbol_at(const ast::Item* item) {
        const auto address = address_of_.find(item);
        if (address == address_of_.end()) {
            return nullptr;
        }
        const auto found = position_.find(address->second);
        return found == position_.end() ? nullptr : &index_.symbols[found->second];
    }

    void link(const ast::Item& item) {
        Collector collector(resolved_);
        collector.collect(item);
        const auto self = address_of_.find(&item);
        if (self == address_of_.end()) {
            return;
        }
        SymbolInfo* own = symbol_at(&item);
        if (own != nullptr && callable_of(item).clauses != nullptr) {
            describe(*own, item);
            for (const ast::Item* callee : collector.calls()) {
                if (const auto callee_address = address_of_.find(callee);
                    callee_address != address_of_.end()) {
                    own->calls.push_back(callee_address->second);
                }
            }
        }
        for (const ast::Item* callee : collector.calls()) {
            if (SymbolInfo* target = symbol_at(callee)) {
                target->called_by.push_back(self->second);
            }
        }
        for (const ast::Item* type : collector.types()) {
            if (type == &item) {
                continue;
            }
            if (SymbolInfo* target = symbol_at(type)) {
                target->used_by.push_back(self->second);
            }
        }
    }

    // Signature, effects, clauses, owned and borrowed names of a fn or entry.
    void describe(SymbolInfo& info, const ast::Item& item) {
        const Callable callable = callable_of(item);
        info.signature = std::string(source_.slice(callable.header));
        const auto function = typed_.functions.find(&item);
        info.effects =
            effects_text(function == typed_.functions.end() ? EffectSet{0} : function->second.effects);
        for (const ast::ContractClause& clause : callable.clauses->requires_clauses) {
            if (clause.condition) {
                info.requires_clauses.emplace_back(source_.slice(clause.condition->span));
            }
        }
        for (const ast::ContractClause& clause : callable.clauses->ensures_clauses) {
            if (clause.condition) {
                info.ensures_clauses.emplace_back(source_.slice(clause.condition->span));
            }
        }
        describe_locals(info, item);
    }

    void describe_locals(SymbolInfo& info, const ast::Item& item) {
        for (std::size_t position = 0; position < resolved_.locals.size(); ++position) {
            const Local& local = resolved_.locals[position];
            if (local.scope >= resolved_.scopes.size() ||
                resolved_.scopes[local.scope].owner != &item) {
                continue;
            }
            const Type* type = typed_.local_type(static_cast<std::uint32_t>(position));
            if (type == nullptr || type->tag == TypeTag::error) {
                continue;
            }
            std::vector<std::string>* list = nullptr;
            if (type->tag == TypeTag::ref || type->tag == TypeTag::mut) {
                list = &info.borrows;
            } else if (!typed_.is_copy(*type)) {
                list = &info.owns;
            }
            // Sibling scopes may bind the same name and type; each entry is listed once.
            std::string entry = local.name + ": " + type_text(*type);
            if (list != nullptr && std::find(list->begin(), list->end(), entry) == list->end()) {
                list->push_back(std::move(entry));
            }
        }
    }

    const SourceFile& source_;
    const ast::File& file_;
    const ResolvedProgram& resolved_;
    const TypedProgram& typed_;
    std::unordered_map<const ast::Item*, std::string> address_of_;
    std::unordered_map<std::string, std::size_t> position_;
    SymbolIndex index_;
};

void append_line(std::string& out, std::string_view label, std::string_view text) {
    if (text.empty()) {
        return;
    }
    out += label;
    out += ": ";
    out += text;
    out += '\n';
}

void append_list(std::string& out, std::string_view label,
                 const std::vector<std::string>& values) {
    std::string joined;
    for (const std::string& value : values) {
        if (!joined.empty()) {
            joined += ", ";
        }
        joined += value;
    }
    append_line(out, label, joined);
}

void append_each(std::string& out, std::string_view label,
                 const std::vector<std::string>& values) {
    for (const std::string& value : values) {
        append_line(out, label, value);
    }
}

}  // namespace

const SymbolInfo* SymbolIndex::find(std::string_view address) const {
    for (const SymbolInfo& symbol : symbols) {
        if (symbol.address == address) {
            return &symbol;
        }
    }
    return nullptr;
}

SymbolIndex build_index(const SourceFile& source, const ast::File& file,
                        const ResolvedProgram& resolved, const TypedProgram& typed) {
    return Builder(source, file, resolved, typed).run();
}

std::string render_explain(const OutlineItem& item, const SymbolInfo& info) {
    std::string out = outline_line(item);
    out += '\n';
    append_line(out, "signature", info.signature);
    append_line(out, "effects", info.effects);
    append_each(out, "requires", info.requires_clauses);
    append_each(out, "ensures", info.ensures_clauses);
    append_list(out, "calls", info.calls);
    append_list(out, "called by", info.called_by);
    append_list(out, "used by", info.used_by);
    append_list(out, "owns", info.owns);
    append_list(out, "borrows", info.borrows);
    return out;
}

}  // namespace azri
