# objgraph, part 2: references between nodes

Part 1 still holds in full. This part adds references: fields that point at other nodes
without owning them.

## Reference values

Two new value forms are valid wherever part 1 accepts a value (that is in `set`):

| form | syntax |
|---|---|
| reference | `@` directly followed by a handle, for example `@3#1` |
| null | the token `null` |

Both are values of the third field type, **ref**. A ref field points at one live node or is
null. A reference may point at any node: the node itself, an ancestor, a descendant or a node
of another branch, so references may form cycles. A reference never owns: it does not keep a
node alive, and deleting a node never follows references.

- In `set <node> <field> @<target>`, `<target>` is a handle argument too: it is checked after
  `<node>`, with `UnknownHandle` and `StaleHandle` as in part 1, and before `TypeMismatch`.
  A ref field may be set to another reference or to `null`, but not to an int or a string,
  and an int or string field may not be set to a reference or to `null` (`TypeMismatch`).
- A ref value is printed as `@` followed by the handle of the node it points at, or as
  `null`.
- `add` on a ref field fails with `TypeMismatch`, as for a string.

## Deletion clears references

When `del` deletes nodes, every ref field of a node that is not deleted and that points at a
deleted node becomes `null`; the field stays, with type ref. The references held by deleted
nodes disappear with them. `del` prints `deleted <n>` when no field became null, and
`deleted <n> cleared <m>` otherwise, where `<m>` is the number of fields that became null.

## New commands

- `incoming <node>` prints one line: every ref field that points at `<node>`, written
  `<handle>.<field>` with the handle of the node that holds it, sorted by the id of that node
  (as a number) and then by field name (byte order), separated by one space; `-` when there
  is none. A node's reference to itself is included.
- `follow <node> <field> [<field> ...]` takes 1 to 16 field names. Starting at `<node>`, for
  each field in turn it fails with `NoField` when the current node has no such field, with
  `TypeMismatch` when the field is not a ref, and with `NullRef` when it is null; otherwise
  the node it points at becomes the current node. It prints the handle of the last current
  node.

The new error kind of this part is `NullRef`.

## Example

Script:

```text
new 0#0 person
new 0#0 person
set 1#1 friend @2#1
set 2#1 friend @1#1
set 1#1 self @1#1
follow 1#1 friend friend friend
incoming 1#1
del 2#1
show 0#0
follow 1#1 friend
```

Output:

```text
1#1
2#1
2#1
1#1.self 2#1.friend
deleted 1 cleared 1
0#0 root
  1#1 person friend=null self=@1#1
error NullRef
```
