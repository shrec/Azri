#pragma once

// The parts of the messages of `run` (Docs/measurements/2026-12-07-p3.md, section Protocol,
// "Messages"). messages.cpp holds first_message and repair_message of driver.hpp; the suite
// messages (suite_run.cpp) take the parts they share with them from here, so those parts are
// the same bytes in both.

#include <string>
#include <string_view>
#include <vector>

#include "driver.hpp"

namespace azri::ai::message_parts {

// Appends `text`, plus a LF when it does not end in one.
void append_block(std::string& out, std::string_view text);

// Parts that each end in LF, separated by one empty line; empty parts are left out.
std::string join_parts(const std::vector<std::string>& parts);

// Part 1 of the first message of an AZRI arm: the intro line, BEGIN REFERENCE, the
// reference and END REFERENCE.
std::string reference_part(std::string_view reference);

// The arm's tool line (part 6), and for azri-skel the templates paragraph after it.
std::vector<std::string> tool_parts(Arm arm);

// `The program does not build:` and the build output cut to 8,000 bytes.
std::string build_failure_part(std::string_view build_output);

}  // namespace azri::ai::message_parts
