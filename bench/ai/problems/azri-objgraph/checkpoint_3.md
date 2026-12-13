# objgraph, part 3: moving subtrees and pruning during a walk

Parts 1 and 2 still hold in full. This part moves subtrees to new parents and deletes nodes
while it walks the tree.

## New commands

- `move <node> <parent>` fails with `RootNode` when `<node>` is the root, and with `Cycle`
  when `<parent>` is `<node>` itself or one of its descendants. Otherwise it takes `<node>`,
  with its whole subtree, out of its parent's children and appends it as the last child of
  `<parent>`; this also happens when `<parent>` is already its parent. Handles, fields and
  references do not change. It prints nothing.
- `path <node>` prints the handles from the root down to `<node>`, joined by `/`, for example
  `0#0/4#1/2#1`. The path of the root is `0#0`.
- `prune <node> where <predicate>` deletes the matching nodes below `<node>` (below).

## Predicates

A predicate is one of:

- `type <name>`: the node's type is `<name>`;
- `has <field>`: the node has a field of that name;
- `<field> <op> <literal>`, where `<op>` is one of `=`, `!=`, `<`, `<=`, `>`, `>=` and
  `<literal>` is an int, a string or `null`. With `null` only `=` and `!=` are allowed; any
  other operator makes the line malformed. The predicate holds when the node has the field,
  the field's type is the literal's type (ref for `null`), and the comparison is true: ints
  compare as numbers, strings by the byte order of their characters between the quotes, and
  for a ref field `= null` is true when the field is null and `!= null` when it is not. A
  node without the field, or whose field has another type, never matches, for any operator.

The number of tokens tells the forms apart: `prune <node> where` is followed by two tokens
(`type <name>` or `has <field>`) or by three (`<field> <op> <literal>`). Any other shape is
malformed.

## The walk of `prune`

1. The walk visits the descendants of `<node>` in pre-order (a node, then the subtrees of its
   children in child order). `<node>` itself is never visited and never deleted.
2. A visited node is tested against the predicate with its fields as they are at that moment.
3. A node that matches is deleted at once with its whole subtree, exactly as `del` deletes
   it: the ref fields of the remaining nodes that point into that subtree become `null`
   right away. Its descendants are not visited.
4. The walk then goes on with the next node in pre-order that is not in the deleted subtree.

So a ref field cleared by an earlier deletion of the same `prune` is already `null` when a
later node is tested, while a node that was visited before a deletion cleared its field is
not visited again.

`prune` prints `pruned <k> deleted <n>` when no field became null and
`pruned <k> deleted <n> cleared <m>` otherwise: `<k>` is the number of matching nodes, `<n>`
the number of nodes deleted, and `<m>` the number of fields that became null, summed over its
deletions (a cleared field counts even when its node is deleted later in the same `prune`).

The new error kind of this part is `Cycle`.

## Example

Script:

```text
new 0#0 list
new 1#1 item
new 1#1 item
new 1#1 item
set 2#1 next null
set 3#1 next @2#1
set 4#1 next @3#1
new 0#0 list
move 4#1 5#1
path 4#1
move 1#1 1#1
prune 1#1 where next = null
show 0#0
```

Output:

```text
1#1
2#1
3#1
4#1
5#1
0#0/5#1/4#1
error Cycle
pruned 2 deleted 2 cleared 2
0#0 root
  1#1 list
  5#1 list
    4#1 item next=null
```

The walk of `prune` visits `2#1`, whose `next` is null, and deletes it. That clears the
`next` of `3#1`, which is visited next and is deleted too, and that clears the `next` of
`4#1`, which is not below `1#1` any more.
