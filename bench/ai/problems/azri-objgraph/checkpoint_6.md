# objgraph, part 6: scale

Parts 1 to 5 still hold in full. This part adds one command and runs the program on long
scripts, so every command must stay fast as the graph grows.

## New command

- `stats` prints `nodes <n> refs <r> watchers <w> snapshots <s>`: the number of live nodes
  (the root included), the number of ref fields of live nodes that are not null, the number
  of registered watchers, and the number of stored snapshots.

`stats` may also be the command of a watcher (part 5).

## Limits

The tests of this part run scripts within these limits:

- at most 200,000 lines;
- at most 100,000 live nodes at any time, and a node may have up to 100,000 children;
- a tree at most 1,000 levels deep;
- at most 200,000 ref fields;
- at most 20 `snapshot` and `restore` commands together;
- at most 2,000,000 bytes of output.

Each test has the usual limit of 10 s per program run. The Python reference solution of this
part finishes every test in at most 1.5 s on the machine that measures it.

So a command must not do work proportional to the size of the whole graph unless its output
or its meaning is that large (`show` of a large subtree, `snapshot`, `restore`, a `del` or
`prune` of a large subtree). In particular, deleting or moving one child of a node with many
children, finding the smallest free id, `incoming` and the clearing of references by a
deletion must each cost about as much as their own result, not as much as the whole graph.

## Example

Script:

```text
new 0#0 a
new 1#1 b
set 2#1 up @1#1
set 1#1 down @2#1
set 1#1 none null
watch 2#1 count
snapshot s
stats
```

Output:

```text
1#1
2#1
watcher 1
saved s 3
nodes 3 refs 2 watchers 1 snapshots 1
```
