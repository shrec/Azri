#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// The content hash of the MCP edit API (Docs/plans/2026-12-07-azri-p2a.md,
// "Contract"): FNV-1a 64 of the exact bytes, printed as 16 lowercase hex
// digits. It detects stale edits; it is not a security primitive.
namespace azri {

std::uint64_t fnv1a64(std::string_view bytes);

// `fnv1a64(bytes)` as 16 lowercase hex digits, for example `cbf29ce484222325`
// for the empty input.
std::string hash16(std::string_view bytes);

}  // namespace azri
