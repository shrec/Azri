# AZRI collections: `List` and `Dictionary` (COL1)

Status: approved direction, 2026-12-09.

The owner asked for collections like C#'s `List` and `Dictionary`, "very good for this", meaning the complex-application benchmark (`Docs/specs/2026-12-09-azri-complex-app.md` §5, which named the need as MAP1). COL1 replaces MAP1.

## 1. Why

- `exchange` looks orders up by id and accounts by name, and removes orders from the middle of a price level's queue.
- Today AZRI has only `Vector<T>`, with `empty`, `push`, `pop`, `length` and indexing. The AZRI arm would hand-write linear search and element removal. That is a missing-library confound, not the language property the chain measures.
- Models know C#'s `List<T>` and `Dictionary<K, V>`, and Python's `list` and `dict`. Their names and behaviour are what a model reaches for.

## 2. Decisions

**C1. `Vector<T>` is renamed `List<T>`, and `push` is renamed `add`.**
- There is one spelling, with no alias. The old name becomes AZ-E0201, whose fix gives the new name.
- Every AZRI text in the repository is converted: compiler, docs, tests, fixtures, bench, templates and examples.
- The owner's untracked files are not touched. The owner converts them, or `azri check` shows the fix.

**C2. `List<T>` methods.** Calls name their arguments.

| Method | Contract |
|---|---|
| `List<T>.empty()` | new empty list |
| `l.length() -> Int64` | number of items |
| `l[i]` | place, P0003 unless `0 <= i < length` |
| `l.add(item: T) -> Unit` | appends; mutates |
| `l.pop() -> Option<T>` | removes the last item; `None` when empty; mutates |
| `l.insert(index: Int64, item: T) -> Unit` | P0003 unless `0 <= index <= length`; mutates |
| `l.remove_at(index: Int64) -> T` | removes and returns the item; P0003 unless `0 <= index < length`; mutates |
| `l.clear() -> Unit` | mutates |
| `l.contains(item: T) -> Bool` | needs `==` on `T`; only reads its argument (no `move`, like `print` on a `String`) |
| `l.index_of(item: T) -> Option<Int64>` | first index; needs `==`; only reads its argument |
| `l.join(separator: String) -> String` | `List<String>` only, unchanged |

**C3. `Dictionary<K, V>`.**
- `K` is `Int32`, `Int64`, `UInt64`, `String`, `Bool`, a payload-less enum, or a semantic type over one of those. Any other `K` is AZ-E0317.
- It is not copy. `==` exists when `V` has it, and compares the key sets and values, not the order.

| Method | Contract |
|---|---|
| `Dictionary<K, V>.empty()` | new empty dictionary |
| `d.length() -> Int64` | number of entries |
| `d.add(key: K, value: V) -> Unit` | inserts; P0012 when `key` is present (C# `Add`); mutates |
| `d[key]` | read: place of the value, P0013 when absent. Assignment `d[key] = v` inserts or replaces (C# indexer). `ref d[key]` and `mut d[key]` as for a list item. |
| `d.contains_key(key: K) -> Bool` | only reads its argument |
| `d.remove(key: K) -> Option<V>` | removes and returns the value; `None` when absent; mutates |
| `d.keys() -> List<K>` | a new list of the keys in iteration order (copies or clones) |
| `d.clear() -> Unit` | mutates |

**C4. Deterministic order.**
- A dictionary iterates in insertion order. A replaced value keeps its place; a removed key that is added again goes to the end.
- Program output is therefore deterministic, and it matches Python's `dict`, which the benchmark references use.

**C5. `for` over a dictionary.**
- `for key: Ref<K> in d` visits the keys in iteration order. `d` is a place of `Dictionary<K, V>`, `Ref<Dictionary<K, V>>` or `Mut<Dictionary<K, V>>`. Otherwise it is AZ-E0321.
- The body may read `d`, including `d[key]`. Mutating `d` in the body is AZ-E0607.

**C6. Ownership.** As for `List`:
- `add`, `insert` and assignment consume their non-copy value (`move`).
- `remove`, `remove_at` and `pop` return an owned value.
- A live `Ref` into an item or value locks the whole collection (AZ-E0607).

## 3. Diagnostics and panics

| Code | Meaning |
|---|---|
| P0012 | `Dictionary.add` of a key that is present |
| P0013 | `d[key]` read of an absent key |

The existing codes cover everything else: AZ-E0201 (the old names, with the fix), AZ-E0317 (a bad `K`), AZ-E0318 (`contains` or `index_of` without `==`), AZ-E0321 and AZ-E0607.

## 4. Cards

| Card | Scope | Done when |
|---|---|---|
| COL1-1 | `Dictionary<K, V>`: typing, ownership, lowering, VM, `for` over keys, P0012 and P0013; `Docs/reference/azri-mvp.md`, `azri-compact.md` and `azri-toolchain.md` | every method of C3 has a passing test and a failing test where it can fail; insertion order is asserted after a replace, a remove and a re-add; an `azri run` example prints in insertion order |
| COL1-2 | the `List` methods of C2 that are new (`insert`, `remove_at`, `clear`, `contains`, `index_of`) | each has a passing test and its panic or diagnostic test |
| COL1-3 | the rename of C1 everywhere except `bench/ai` (compiler, docs, tests, fixtures, templates, tracked examples); the old names still check, with their old meaning, so `bench/ai` stays green | no tracked AZRI text or doc outside `bench/ai` says `Vector` or `.push(`; a test shows both spellings check and print the same; the whole suite and `ai-validate` pass |
| COL1-3b | the rename in the projects `ledger` and `stackvm` and in everything built on them: their `bench/ai/projects/<p>/` AZRI files, their chains (`ledger-chain`, `stackvm-chain`) and every task under `bench/ai/tasks` whose base is one of them; the old names still check | no tracked AZRI text of that set says `Vector` or `.push(`; the whole suite and `ai-validate` pass |
| COL1-3c | the same for the project `stock` and everything built on it (`stock-chain` and its tasks), and for the tasks that start from no project; the old names still check | no tracked AZRI text of that set says `Vector` or `.push(`; the whole suite and `ai-validate` pass |
| COL1-3d | the old names become AZ-E0201 with the fix; the transition of COL1-3 is removed | no tracked AZRI text or doc says `Vector` or `.push(`; the old names give AZ-E0201 with the fix to `List` and `add(item:)`; the whole suite and `ai-validate` pass |

- COL1-1 and COL1-2 run in parallel with M1.
- COL1-3 runs after M1-2, COL1-1 and COL1-2 are accepted, because it touches every AZRI text. COL1-3b and COL1-3c run in parallel after COL1-3 is accepted (5732faf, 2026-12-10). COL1-3d runs after both are accepted.
- Why four cards: the single rename changed 102 files, and its review packet (352,080 bytes) was over the reviewer's limit (262,144 bytes), so no reviewer could read it. COL1-3 alone, with 55 files, measured about 130,000 diff characters; the rest of `bench/ai` is split in two so that each packet stays well under the limit. Until COL1-3d the old names still check; that window is the only exception to C1's "no alias".

## 5. Measurement

The `exch-1` runs report, per AZRI step:
- the checker rejections that name a `List` or `Dictionary` method;
- the panics P0003, P0012 and P0013.

If P0012 or P0013 cause more than a quarter of the AZRI arm's runtime failures, C3 is revisited with an `Option`-returning lookup as the alternative. The threshold does not change H-LH1–6.
