#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace azri::test {

// Lints the manifesto text and returns one message per problem, in order of
// appearance; an empty result means the text is clean. Line numbers are
// 1-based. A leading UTF-8 BOM is skipped and CRLF is treated like LF.
std::vector<std::string> lint_manifesto(std::string_view text);

}  // namespace azri::test
