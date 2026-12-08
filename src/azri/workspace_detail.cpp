#include "azri/workspace_detail.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/hash.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/token.hpp"

namespace azri::workspace_detail {

FileState analyze(const std::string& file, std::string text, const CheckOptions& options) {
    FileState state;
    state.hash = hash16(text);
    state.source = std::make_unique<SourceFile>(file, std::move(text));
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*state.source, sink);
    const ast::File tree = parse(*state.source, tokens, sink);
    if (sink.has_errors()) {
        state.checked.diagnostics = sink.all();
        return state;
    }
    state.parses = true;
    state.items = outline(*state.source, tree);
    state.checked = check_source(*state.source, options);
    return state;
}

std::string diagnostics_text(const FileState& state) {
    return render_text(*state.source, state.checked.diagnostics);
}

Reply refuse(const std::string& prefix, const std::string& reason, const std::string& details) {
    return Reply{false, prefix + "refused: " + reason + "\n" + details};
}

std::string changed_items(const FileState* old, const FileState& now) {
    std::string out;
    for (const OutlineItem& item : now.items) {
        const OutlineItem* before = old != nullptr ? find_item(old->items, item.address) : nullptr;
        if (before == nullptr || before->hash != item.hash) {
            out += outline_line(item);
            out += '\n';
        }
    }
    return out;
}

}  // namespace azri::workspace_detail
