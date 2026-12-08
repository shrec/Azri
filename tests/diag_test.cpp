#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/source.hpp"

namespace {

// Offsets are chosen so that 87..91 is `none` on line 7 (columns 10-14) and
// 121..133 is `print(value)` on line 9 (columns 5-17), as in reference §7.3.
azri::SourceFile calc_file() {
    std::string text;
    for (int i = 0; i < 6; ++i) {
        text += std::string(12, 'a') + "\n";  // lines 1-6: 78 bytes
    }
    text += "effects: none\n";                // line 7 starts at 78
    text += std::string(24, 'b') + "\n";      // line 8
    text += "    print(value)\n";              // line 9 starts at 117
    return azri::SourceFile("calc.azr", text);
}

azri::Diagnostic example_diagnostic() {
    azri::Diagnostic d{"AZ-E0501",
                       azri::Severity::error,
                       "undeclared effect io.stdout (print)",
                       azri::Span{121, 133},
                       {},
                       std::nullopt};
    d.notes.push_back(azri::Note{"effects declared here", azri::Span{87, 91}});
    d.fix = azri::Fix{"declare io.stdout",
                      {azri::TextEdit{azri::Span{87, 91}, "io.stdout"}}};
    return d;
}

azri::Diagnostic make(std::string code, std::uint32_t start, std::string message) {
    return azri::Diagnostic{std::move(code),    azri::Severity::error,
                            std::move(message), azri::Span{start, start + 1},
                            {},                 std::nullopt};
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin);
        lines.push_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
    return lines;
}

std::vector<azri::Diagnostic> many(std::size_t count) {
    std::vector<azri::Diagnostic> out;
    for (std::size_t i = 0; i < count; ++i) {
        // Reported in descending offset order so the sort has work to do.
        const auto start = static_cast<std::uint32_t>(count - 1 - i);
        out.push_back(make("AZ-E0001", start, "m" + std::to_string(start)));
    }
    return out;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

TEST_CASE("the fixture matches the offsets of reference 7.3") {
    const azri::SourceFile file = calc_file();
    CHECK(file.location(121).line == 9);
    CHECK(file.location(121).column == 5);
    CHECK(file.location(133).line == 9);
    CHECK(file.location(133).column == 17);
    CHECK(file.location(87).line == 7);
    CHECK(file.location(87).column == 10);
    CHECK(file.location(91).column == 14);
}

TEST_CASE("render_text reproduces the reference 7.3 example byte for byte") {
    const std::string expected =
        "error[AZ-E0501]: calc.azr:9:5-9:17: undeclared effect io.stdout (print)\n"
        "  note: calc.azr:7:10-7:14: effects declared here\n"
        "  fix: declare io.stdout\n"
        "    edit 7:10-7:14: \"io.stdout\"\n";
    CHECK(azri::render_text(calc_file(), {example_diagnostic()}) == expected);
}

TEST_CASE("render_json reproduces the reference 7.3 example byte for byte") {
    const std::string expected =
        R"json({"code":"AZ-E0501","severity":"error","message":"undeclared effect io.stdout (print)","span":{"file":"calc.azr","start":121,"end":133,"line":9,"column":5,"end_line":9,"end_column":17},"notes":[{"message":"effects declared here","span":{"file":"calc.azr","start":87,"end":91,"line":7,"column":10,"end_line":7,"end_column":14}}],"fix":{"title":"declare io.stdout","edits":[{"span":{"file":"calc.azr","start":87,"end":91,"line":7,"column":10,"end_line":7,"end_column":14},"replacement":"io.stdout"}]}}
)json";
    CHECK(azri::render_json(calc_file(), {example_diagnostic()}) == expected);
}

TEST_CASE("severities render as error, warning and panic") {
    const azri::SourceFile file("t.azr", "abcdef\n");
    azri::Diagnostic warning = make("AZ-W0001", 0, "w");
    warning.severity = azri::Severity::warning;
    azri::Diagnostic panic = make("AZ-P0001", 2, "p");
    panic.severity = azri::Severity::panic;
    CHECK(azri::render_text(file, {warning, panic}) ==
          "warning[AZ-W0001]: t.azr:1:1-1:2: w\n"
          "panic[AZ-P0001]: t.azr:1:3-1:4: p\n");
    const std::string json = azri::render_json(file, {warning});
    CHECK(contains(json, "\"severity\":\"warning\""));
    CHECK(contains(json, "\"severity\":\"panic\"") == false);
}

TEST_CASE("a diagnostic without notes or fix renders compactly") {
    const azri::SourceFile file("t.azr", "abcdef\n");
    CHECK(azri::render_text(file, {make("AZ-E0001", 1, "m")}) ==
          "error[AZ-E0001]: t.azr:1:2-1:3: m\n");
    CHECK(azri::render_json(file, {make("AZ-E0001", 1, "m")}) ==
          "{\"code\":\"AZ-E0001\",\"severity\":\"error\",\"message\":\"m\",\"span\":"
          "{\"file\":\"t.azr\",\"start\":1,\"end\":2,\"line\":1,\"column\":2,"
          "\"end_line\":1,\"end_column\":3},\"notes\":[]}\n");
    CHECK(azri::render_text(file, {}).empty());
    CHECK(azri::render_json(file, {}).empty());
}

TEST_CASE("diagnostics are ordered by start, then code, then report order") {
    const azri::SourceFile file("t.azr", "abcdefghij\n");
    const std::string expected =
        "error[AZ-E0009]: t.azr:1:2-1:3: a\n"
        "error[AZ-E0001]: t.azr:1:6-1:7: b\n"
        "error[AZ-E0002]: t.azr:1:6-1:7: c\n"
        "error[AZ-E0002]: t.azr:1:6-1:7: d\n";
    const std::vector<azri::Diagnostic> input{make("AZ-E0002", 5, "c"),
                                              make("AZ-E0002", 5, "d"),
                                              make("AZ-E0001", 5, "b"),
                                              make("AZ-E0009", 1, "a")};
    CHECK(azri::render_text(file, input) == expected);
    const std::vector<std::string> json_lines = split_lines(azri::render_json(file, input));
    REQUIRE(json_lines.size() == 4);
    CHECK(contains(json_lines[0], "\"message\":\"a\""));
    CHECK(contains(json_lines[1], "\"message\":\"b\""));
    CHECK(contains(json_lines[2], "\"message\":\"c\""));
    CHECK(contains(json_lines[3], "\"message\":\"d\""));
}

TEST_CASE("text output is capped at 100 diagnostics, then a note") {
    const azri::SourceFile file("cap.azr", std::string(200, 'x') + "\n");
    const std::vector<std::string> lines = split_lines(azri::render_text(file, many(103)));
    REQUIRE(lines.size() == 101);
    CHECK(lines[0] == "error[AZ-E0001]: cap.azr:1:1-1:2: m0");
    CHECK(lines[99] == "error[AZ-E0001]: cap.azr:1:100-1:101: m99");
    CHECK(lines[100] == "note: 3 more diagnostics not shown");
}

TEST_CASE("the cap applies after sorting and is silent at exactly 100") {
    const azri::SourceFile file("cap.azr", std::string(200, 'x') + "\n");
    const std::string exact = azri::render_text(file, many(100));
    CHECK(split_lines(exact).size() == 100);
    CHECK(contains(exact, "more diagnostics") == false);
    const std::string one_over = azri::render_text(file, many(101));
    CHECK(split_lines(one_over).size() == 101);
    CHECK(contains(one_over, "note: 1 more diagnostics not shown\n"));
    CHECK(contains(one_over, "m100") == false);
}

TEST_CASE("JSON output is capped at 100 objects, one per line") {
    const azri::SourceFile file("cap.azr", std::string(200, 'x') + "\n");
    const std::vector<std::string> lines = split_lines(azri::render_json(file, many(103)));
    REQUIRE(lines.size() == 100);
    for (const std::string& line : lines) {
        CHECK(line.front() == '{');
        CHECK(line.back() == '}');
    }
}

TEST_CASE("JSON strings escape quotes, backslashes and control characters") {
    const azri::SourceFile file("dir\\a\"b.azr", "abc\n");
    azri::Diagnostic d = make("AZ-E0001", 0, "say \"hi\"\\ \t\n\x01 \x1f\xC3\xA9");
    d.notes.push_back(azri::Note{"n\"q", azri::Span{0, 1}});
    d.fix = azri::Fix{"t\\", {azri::TextEdit{azri::Span{0, 1}, "r\r\"x"}}};
    const std::string json = azri::render_json(file, {d});
    CHECK(contains(json, R"json("message":"say \"hi\"\\ \u0009\u000a\u0001 \u001f)json" "\xC3\xA9\""));
    CHECK(contains(json, R"json("file":"dir\\a\"b.azr")json"));
    CHECK(contains(json, R"json("message":"n\"q")json"));
    CHECK(contains(json, R"json("title":"t\\")json"));
    CHECK(contains(json, R"json("replacement":"r\u000d\"x")json"));
    CHECK(split_lines(json).size() == 1);
}

TEST_CASE("DiagnosticSink collects diagnostics and tracks errors") {
    azri::DiagnosticSink sink;
    CHECK(sink.has_errors() == false);
    azri::Diagnostic warning = make("AZ-W0001", 0, "w");
    warning.severity = azri::Severity::warning;
    sink.report(warning);
    CHECK(sink.has_errors() == false);
    sink.report(make("AZ-E0001", 1, "e"));
    CHECK(sink.has_errors());
    REQUIRE(sink.all().size() == 2);
    CHECK(sink.all()[0].code == "AZ-W0001");
    CHECK(sink.all()[1].code == "AZ-E0001");
}

TEST_CASE("apply_fix applies edits against original offsets") {
    const azri::Fix fix{"t",
                        {azri::TextEdit{azri::Span{1, 2}, "XY"},
                         azri::TextEdit{azri::Span{3, 3}, "-"},
                         azri::TextEdit{azri::Span{4, 6}, ""}}};
    CHECK(azri::apply_fix("abcdef", fix) == "aXYc-d");
}

TEST_CASE("apply_fix handles insertion, deletion and adjacent edits") {
    const azri::Fix insert{"t", {azri::TextEdit{azri::Span{0, 0}, "pre "}}};
    CHECK(azri::apply_fix("abc", insert) == "pre abc");
    const azri::Fix append{"t", {azri::TextEdit{azri::Span{3, 3}, "!"}}};
    CHECK(azri::apply_fix("abc", append) == "abc!");
    const azri::Fix adjacent{"t",
                             {azri::TextEdit{azri::Span{0, 1}, "A"},
                              azri::TextEdit{azri::Span{1, 2}, "B"},
                              azri::TextEdit{azri::Span{2, 2}, "+"}}};
    CHECK(azri::apply_fix("abc", adjacent) == "AB+c");
    const azri::Fix none{"t", {}};
    CHECK(azri::apply_fix("abc", none) == "abc");
}

TEST_CASE("apply_fix applies all edits or none") {
    const std::string text = "abcdef";
    const azri::Fix overlapping{"t",
                                {azri::TextEdit{azri::Span{1, 3}, "x"},
                                 azri::TextEdit{azri::Span{2, 4}, "y"}}};
    CHECK(azri::apply_fix(text, overlapping) == text);
    const azri::Fix unsorted{"t",
                             {azri::TextEdit{azri::Span{4, 5}, "x"},
                              azri::TextEdit{azri::Span{0, 1}, "y"}}};
    CHECK(azri::apply_fix(text, unsorted) == text);
    const azri::Fix out_of_range{"t",
                                 {azri::TextEdit{azri::Span{0, 1}, "x"},
                                  azri::TextEdit{azri::Span{5, 9}, "y"}}};
    CHECK(azri::apply_fix(text, out_of_range) == text);
    const azri::Fix reversed{"t", {azri::TextEdit{azri::Span{3, 2}, "x"}}};
    CHECK(azri::apply_fix(text, reversed) == text);
}

TEST_CASE("the reference 7.3 fix removes the declared-effects placeholder") {
    const azri::SourceFile file = calc_file();
    const azri::Diagnostic d = example_diagnostic();
    REQUIRE(d.fix.has_value());
    const std::string fixed = azri::apply_fix(file.text(), *d.fix);
    CHECK(contains(fixed, "effects: io.stdout\n"));
    CHECK(contains(fixed, "effects: none") == false);
}

TEST_CASE("text output prints one edit line per edit: insertion, deletion, replacement") {
    const azri::SourceFile file("t.azr", "abcdef\nghij\n");
    azri::Diagnostic d = make("AZ-E0001", 0, "m");
    d.fix = azri::Fix{"change it",
                      {azri::TextEdit{azri::Span{2, 2}, "X"},
                       azri::TextEdit{azri::Span{3, 5}, ""},
                       azri::TextEdit{azri::Span{5, 9}, "a\"b\n"}}};
    CHECK(azri::render_text(file, {d}) ==
          "error[AZ-E0001]: t.azr:1:1-1:2: m\n"
          "  fix: change it\n"
          "    edit 1:3-1:3: \"X\"\n"
          "    edit 1:4-1:6: \"\"\n"
          "    edit 1:6-2:3: \"a\\\"b\\u000a\"\n");
}

TEST_CASE("a fix without edits prints only its title") {
    const azri::SourceFile file("t.azr", "abcdef\n");
    azri::Diagnostic d = make("AZ-E0001", 0, "m");
    d.fix = azri::Fix{"nothing to do", {}};
    CHECK(azri::render_text(file, {d}) ==
          "error[AZ-E0001]: t.azr:1:1-1:2: m\n"
          "  fix: nothing to do\n");
}

TEST_CASE("a replacement over 200 bytes prints as its byte count, JSON keeps it whole") {
    const azri::SourceFile file("t.azr", "abcdef\n");
    const std::string exact(200, 'x');
    const std::string over(201, 'y');
    azri::Diagnostic d = make("AZ-E0001", 0, "m");
    d.fix = azri::Fix{"big", {azri::TextEdit{azri::Span{0, 3}, exact},
                              azri::TextEdit{azri::Span{3, 6}, over}}};
    CHECK(azri::render_text(file, {d}) ==
          "error[AZ-E0001]: t.azr:1:1-1:2: m\n"
          "  fix: big\n"
          "    edit 1:1-1:4: \"" + exact + "\"\n"
          "    edit 1:4-1:7: <201 bytes>\n");
    const std::string json = azri::render_json(file, {d});
    CHECK(contains(json, "\"replacement\":\"" + over + "\""));
    CHECK(contains(json, "bytes>") == false);
}
