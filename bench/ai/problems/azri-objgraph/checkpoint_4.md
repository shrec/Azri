# objgraph, part 4: snapshots of the whole graph

Parts 1 to 3 still hold in full. This part saves the whole graph under a name and brings it
back later.

## New commands

Snapshot names are names in the sense of part 1.

- `snapshot <name>` saves a copy of the whole graph under `<name>`, replacing a snapshot of
  the same name. It prints `saved <name> <n>`, where `<n>` is the number of live nodes, the
  root included.
- `restore <name>` fails with `NoSnapshot` when there is no snapshot of that name. Otherwise
  it replaces the whole graph with a copy of the snapshot and prints `restored <name> <n>`,
  where `<n>` is the number of nodes it brought back, the root included. The snapshot stays
  and can be restored again.
- `drop <name>` fails with `NoSnapshot` when there is no snapshot of that name. Otherwise it
  removes the snapshot. It prints nothing.
- `snapshots` prints one line: the names of the stored snapshots in byte order, separated by
  one space, or `-` when there is none.

## What a snapshot holds

A snapshot holds every live node with its id, generation, type, parent, child order and
fields, the references included, so a graph with reference cycles is saved and restored
whole. It is a copy: a change of the graph after `snapshot` never changes the snapshot, and a
change after `restore` never changes the snapshot it came from.

After `restore` the live nodes are exactly the nodes of the snapshot, with their handles. A
node of the snapshot is live again even if it was deleted after the snapshot, and its
references point where they pointed when the snapshot was taken.

## Handles across a restore

The count of every id (part 1) is never restored and never decreases. So:

- every node created after the snapshot is gone after the restore, and its handle is stale;
- a handle of a node that is not in the snapshot stays stale or becomes stale;
- the next node to get an id gets the smallest positive id that no live node has after the
  restore, with a generation above every generation that id ever had.

The new error kind of this part is `NoSnapshot`.

## Example

Script:

```text
new 0#0 a
new 0#0 b
set 1#1 peer @2#1
set 2#1 peer @1#1
snapshot base
del 1#1
new 0#0 c
restore base
get 1#2 peer
show 0#0
del 1#1
new 0#0 d
snapshots
```

Output:

```text
1#1
2#1
saved base 3
deleted 1 cleared 1
1#2
restored base 3
error StaleHandle
0#0 root
  1#1 a peer=@2#1
  2#1 b peer=@1#1
deleted 1 cleared 1
1#3
base
```
