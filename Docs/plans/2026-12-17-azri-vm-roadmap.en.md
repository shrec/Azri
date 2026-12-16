# AZRI VM: speed roadmap

2026-12-17. Georgian version: [2026-12-17-azri-vm-roadmap.md](2026-12-17-azri-vm-roadmap.md).

## Goal

An AZRI script should come close to a native application. LuaJIT is the reference: its interpreter (`-joff`) for a VM-to-VM comparison, its JIT as the end goal.

We treat the VM as a CPU in software, part of one system: CPU, OS, memory, VM and compiler. Each layer cuts a different kind of cost, so optimizing one layer does not rule out optimizing another.

## Rules

1. **Measure; the winner stays.** Every card states a hypothesis and the measurement that decides it. A path that does not win the measurement is deleted.
2. **What can be decided once is decided once:** at decode or start-up, never on every execution.
3. **Don't rely on the compiler.** Hot handlers carry `[[gnu::always_inline]]` and slow paths `[[gnu::noinline, gnu::cold]]`. The assembly of every hot path is checked: no `call` on its fast path. A change must win at both -O2 and -O3.
4. **Proven beats predicted.** Types are static. What the checker or the VM-10 verifier proves needs no guard and no deopt. Profiles cover only what is unknown before the run.
5. **Caches and profiles change speed, never behaviour.** A corrupt, stale or foreign cache falls back to the full path. A stale profile only makes the program slower.
6. **x86-64 first.** ARM64 and RISC-V come later. A portable scalar path always stays.
7. **Measure each layer's share before working on it (Amdahl).** Each of jq's 6491 tests starts a new process, so start-up may dominate there. On the benches and long-running applications, execution dominates.

## Where we are (2026-12-17)

| Card | What it did | Measured |
|---|---|---|
| VM-1 | 16-byte `Value` | bench 1.2-2.9x |
| VM-3, VM-7 | frame reuse, cheap calls | calls 2.8x |
| VM-5 | decode once, first fusions | callgrind Ir loop 0.476 |
| VM-6, VM-8 | Int64 fast paths, register loop | loop 0.554, 0.550 |
| VM-9 | copy-on-write, a cell free list | variants 0.902 |
| VM-10 | verify once: verified code skips checks | loop 0.670 |
| VM-16, VM-17 | place ops and cold ops in the fast loop, string literals made once | fields 0.293, copies 0.679 |
| VM-18 | threaded dispatch (computed goto) and back-edge fusion | Ir loop 0.855; indirect mispredicts on loop 3.0M → 598 |

The LuaJIT comparison was measured at VM-16, in Linux Docker. VM-17 and VM-18 have made the VM faster since.
- **Against LuaJIT's JIT:** AZRI was 3.7x slower on loop, 5.1x on calls and 10.6x on vectors. AZRI was faster on strings and copies.
- **Against LuaJIT `-joff` (VM against VM):** AZRI was 1.2-2.8x slower.
- **Against CPython 3.12:** AZRI was faster on all eight benches.

## Five layers

| Layer | Mechanism | Cost it cuts | What we have | What is missing |
|---|---|---|---|---|
| CPU | dispatch, branch prediction, inlining, SIMD, data layout | the computation itself | threaded dispatch, fusions, 16-byte `Value` | direct threading, fetching the next instruction early, top-of-stack caching, typed ops, SIMD |
| OS | page cache, `mmap`, shared pages | loading and duplicated memory | `.azri/cache`: the checked and lowered image | `mmap` of the decoded image |
| Memory image | `.text`, `.rodata`, offsets | preparing the program | literals and Int256 constants made once, their address in the instruction | single segments, offsets, immortal constants |
| Prediction | hot-path detection, branch profiles, traces | needless branches and dispatch | the flow counter (`AZRI_VM_FLOW`) | per-site profiles, quickening, hot-path layout |
| Object bank | pools, interning, reused allocations | allocation, initialization, release | the cell free list, frame reuse | constant objects, a literal cache |

### Four banks

- **Constant bank.** Immortal strings, Int256 values and immutable structs. No reference count is written to them, so their pages stay clean and can be shared between processes.
- **Object bank.** Memory for objects of common sizes and types. RAII destroys the object, but its memory stays in the bank. Object lifetime and memory lifetime are separate, as they already are in the cell free list.
- **Code bank.** Functions already compiled, and specialized hot paths.
- **Profile bank.** Hot paths and branch statistics from earlier runs.

### From one run to the next

1. **Start:** the image and profile of the previous run are loaded (`mmap`, the OS page cache).
2. **Run:** the VM, plus the functions already compiled.
3. **Profile:** new hot paths are recorded.
4. **JIT:** chosen paths are compiled to machine code.
5. **Save:** the code, image and profile are stored, and the next run starts from what has accumulated.

Two caveats:
- pages are not guaranteed to stay in the page cache;
- saved native code is validated on every load against CPU features, the ABI, the build id and the program hash.

## Image and cache rules

- **Offsets, not pointers.** Writing addresses into mapped pages at load makes them private copies and loses sharing. An offset costs one add, with `base` held in a register. The cost is measured.
- **Immortal constants are a precondition for sharing.** Every write to a constant's page makes that page private.
- **A decoded image is a trust boundary.** Since VM-10, verified instructions skip checks. Whoever edits the cache could get around memory safety. So on load either the verifier runs again (it is linear) or the image is signed. The cost of re-verifying is measured first.
- **Header:** format version, ISA, build id, source and dependency hashes, segment offsets. All are checked, together with segment bounds.
- **Native code:** only in the user's own directory, under W^X (a page is writable or executable, never both), with a content hash.
- **AZRI has no mutable global state** (`static` and `const` are reserved). `.data` is empty and the whole image is read-only.
- The same format will serve the future native backend.

## Steps

| # | Step | Hypothesis and measurement |
|---|---|---|
| 0 | Language gaps (LANG-1, LANG-2): the language comes first | ProgramBench repair cycles |
| 1 | VM-19: typed ops from the checker's types, without `Value::kind` checks | `Value::kind` is 3.6-7.8% of Ir; callgrind Ir at -O2 and -O3 |
| 2 | Measurement: jq start-up split (load, decode, run), cache-sim on jq, per-site predictability, function hotness, the refcount share on literals | this orders steps 3-5 |
| 3 | Constant bank: immortal constants, constant structs and lists, copy on write | Ir and the count of refcount writes |
| 4 | Image format: segments, offsets, `mmap`, verification, saved profiles | jq start-up time |
| 5 | JIT (copy-and-patch, x86-64) and the code bank; an optimizing tier later | compared against LuaJIT's JIT |

CPU tricks (direct threading, fetching the next instruction early, top-of-stack caching, superinstructions, quickening) enter steps 1-5 as separate cards when measurement justifies them.

## How we measure

- **callgrind Ir (-O2 and -O3):** deterministic; it decides cards.
- **callgrind `--branch-sim=yes`:** branch mispredicts, deterministic.
- **cachegrind / `--cache-sim=yes`:** cache misses.
- **The flow counter:** `AZRI_VM_FLOW=<file>` and `bench/vm/flow.py`.
- **LuaJIT:** `bench/vm/run.py --luajit`, JIT and `-joff`.
- **Wall time:** on Linux, base and candidate interleaved, only on a quiet machine.
- **Identical behaviour:**
  - ctest;
  - the bench/vm outputs;
  - ProgramBench jq, 6491 tests. A test at its timeout edge is rechecked by hand, interleaved.

## Open questions

- Under Docker Desktop `perf` cannot see hardware counters, so the cache-coherence cost of a multi-threaded mode cannot be measured yet.
- Two JIT options: copy-and-patch only, or a trace JIT (LuaJIT's path). This is decided after step 5 is measured.
