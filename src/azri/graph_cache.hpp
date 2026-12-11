#pragma once

#include <cstddef>
#include <optional>
#include <string>

#include "azri/driver.hpp"
#include "azri/ir.hpp"
#include "azri/program.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The module graph cache (M1-6, D12 of Docs/specs/2026-12-08-azri-modules-m1.md;
// contract: Docs/reference/azri-toolchain.md §8.6). Under `.azri/cache/` in the
// root's directory a first clean run of `azri check`, `run` or `test` writes
//   graph  per module: its file, the hash of its text, the hash of its `pub`
//          interface (module_interface.hpp), its key and its `use` list;
//   image  the checked and lowered code of the whole program (lower_program).
// Both carry the id of the `azri` build that wrote them (build_id.hpp) and a
// content hash; a reader takes either only whole and only from the same build.
// The cache changes how fast a run starts, never what it does: a missing,
// unreadable, corrupt or inconsistent cache, one of another build, and a
// directory that cannot be written each run the full check. Only a run with the
// default check options (`infer` off) reads or writes a cache; any other runs as
// with the cache disabled.
namespace azri {

// What one build_program call did, in modules; the tests read it.
struct CacheStats {
    bool hit = false;           // the image was loaded: nothing parsed, checked or lowered
    std::size_t parsed = 0;     // modules lexed and parsed
    std::size_t checked = 0;    // modules that went through every check stage
    std::size_t context = 0;    // modules only resolved and typed (verdict cached)
    std::size_t lowered = 0;    // modules lowered (the program is lowered as a whole)
    bool written = false;       // a cache was written
};

struct CacheConfig {
    bool enabled = false;
    // The build id the cache is keyed by; empty is this build's (tests set another
    // to play a foreign build).
    std::string build_id;
    CacheStats* stats = nullptr;  // filled when not null
};

// The result of a build: after a warm hit `program` is empty (no module was loaded
// and no diagnostic exists); otherwise it holds every diagnostic. `module` is the
// linked code of a program without an error, when it was asked for (`want_module`)
// or the cache needed it.
struct Build {
    std::optional<Program> program;
    std::optional<ir::Module> module;
};

// check_program of `root` for `mode`, then lower_program when the program has no
// error and `want_module`, through the cache of `cache` when it is enabled. With
// the cache off this is exactly check_program and lower_program.
Build build_program(const SourceFile& root, CheckMode mode, const CheckOptions& options,
                    const CacheConfig& cache, bool want_module);

}  // namespace azri
