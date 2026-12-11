#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "azri/ir.hpp"

// The byte form of a linked program image (module graph cache, D12 of
// Docs/specs/2026-12-08-azri-modules-m1.md; toolchain reference §8.6). The image
// is an ir::Module without its source texts: `path`, `text` and the texts of
// `files` are not stored, because a cached run reads those files anyway to hash
// them. Integers are little endian with fixed width, strings carry a 32-bit
// length, and a decoder never trusts a count: every one is bounded by the bytes
// left, so a corrupt image is refused, never followed.
namespace azri {

// The image of `module`: its declarations, functions, entry and tests, and the
// number of its `files`.
std::string encode_image(const ir::Module& module);

// The module `bytes` encodes, with `files` of the stored size holding empty
// paths and texts for the caller to fill. Nothing when `bytes` is not exactly
// one image, or the module is not well formed (ir::verify).
std::optional<ir::Module> decode_image(std::string_view bytes);

}  // namespace azri
