# objgraph, part 5: watchers

Parts 1 to 4 still hold in full. This part attaches commands to nodes that run when the node
changes. A watcher may delete nodes, the node it watches and the nodes of other watchers
included.

## New commands

- `watch <node> <command> [<argument> ...]` registers a watcher on `<node>` whose command is
  the rest of the line. That command must be a well-formed command of parts 1 to 3: `new`,
  `del`, `set`, `add`, `get`, `show`, `children`, `parent`, `count`, `incoming`, `follow`,
  `move`, `path` or `prune`. Any other command, or a malformed one, makes the line malformed.
  Its handles are checked only when the watcher runs. `watch` prints `watcher <w>`, where
  `<w>` is the watcher's id: 1 for the first watcher of the script, then 2, 3 and so on. Ids
  are never reused, also not after a `restore`.
- `unwatch <w>`, where `<w>` is a decimal number of 1 to 9 digits, fails with `NoWatcher`
  when no registered watcher has that id. Otherwise it removes the watcher. It prints
  nothing.
- `watchers <node>` prints one line: the ids of the node's watchers in increasing order,
  separated by one space, or `-` when it has none.

A watcher belongs to its node: deleting the node removes its watchers. A snapshot (part 4)
holds the watchers of its nodes, and `restore` brings back exactly the watchers of the
snapshot, with their ids and commands.

## When a node changes

A node changes when:

- `set` gives one of its fields a value (also the value it already had);
- `add` changes one of its fields (also when it adds 0);
- one of its ref fields becomes `null` because `del` or `prune` deleted the node it pointed
  at.

When one deletion makes ref fields of several nodes `null`, those nodes change in increasing
id order. The deletions of one `prune` happen in the order of its walk.

Nothing else is a change: creating, moving or deleting children, deleting the node itself,
and `restore` are not.

## Running watchers

Every command of the script (a top-level command) has a queue of watchers, empty when the
command starts.

1. When a node changes, during the top-level command or during a watcher run, each of the
   node's watchers, in increasing id order, is appended to the end of the queue, unless that
   watcher is already waiting in the queue.
2. When the top-level command has finished (also when it failed), the watchers are taken from
   the front of the queue one at a time. A watcher that was removed, or whose node is no
   longer live, is dropped without output. Otherwise its command runs exactly like a
   top-level command, and every line it writes is written with the prefix `[<w>] `, its
   error line included. The changes it makes append watchers to the same queue, the
   watcher itself included, since it is no longer waiting.
3. At most 1000 watcher commands run for one top-level command. When the next watcher of the
   queue would be the 1001st to run, the line `error WatchLimit` is written without a
   prefix, the queue is emptied, and the script goes on with its next command.

The new error kinds of this part are `NoWatcher` and `WatchLimit`.

## Example

Script:

```text
new 0#0 a
new 0#0 b
watch 1#1 del 2#1
watch 1#1 count
watch 2#1 count
set 2#1 v 1
set 1#1 v 1
watchers 1#1
watchers 2#1
```

Output:

```text
1#1
2#1
watcher 1
watcher 2
watcher 3
[3] 3
[1] deleted 1
[2] 2
1 2
error StaleHandle
```

`set 1#1 v 1` queues watchers 1 and 2. Watcher 1 deletes `2#1`, which removes watcher 3, and
then watcher 2 counts the nodes that are left.
