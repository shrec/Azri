# objgraph, part 1: an owning tree with handles

`objgraph` is an engine for a graph of objects. It reads a command script from standard
input, runs its commands in order, and writes their results to standard output. Later parts
add to this program; this part builds the tree of nodes and the handles that name them.

## Running

`objgraph` takes no command-line arguments. Given any argument it writes nothing to stdout,
writes a message to stderr and exits with code 2.

Otherwise it reads all of standard input as the script and exits with code 0 after running
it, also when some of its commands failed. A malformed script (below) exits with code 1.

## The script

- The script is ASCII text. A line ends at an LF byte, and the last line may lack its LF. One
  CR byte at the end of a line is dropped. Lines are numbered from 1, counting every line.
- A line is split into tokens at runs of spaces and tabs; blanks at its start and end are
  ignored.
- A line without tokens, or whose first token starts with `#`, is ignored.
- Every other line is one command. Its first token is the command name and the other tokens
  are its arguments.

The token forms:

| form | syntax |
|---|---|
| handle | `<id>#<gen>`: two decimal numbers of 1 to 9 digits each, for example `12#3` |
| name | a lowercase letter `a-z`, then at most 31 characters from `a-z`, `0-9` and `_` |
| int | an optional `-`, then 1 to 19 decimal digits; the value must lie in -9223372036854775808 .. 9223372036854775807 |
| string | `"`, then zero or more characters from `A-Z`, `a-z`, `0-9`, `_`, `.` and `-`, then `"` |
| value | an int or a string |

Leading zeros are allowed in numbers and do not change the value (`007` is 7, `-0` is 0).

**Malformed scripts.** Before any command runs, every line is checked. A line is malformed
when it holds a byte other than a tab or a printable character (0x20 to 0x7E), when its
command name is not a command, when it has the wrong number of arguments, or when an
argument does not have the form the command needs. When some line is malformed, the whole
output is the single line `malformed line <n>`, where `<n>` is the number of the first
malformed line, the exit code is 1, and no command runs.

## The graph

A node has an id, a generation, a type (a name), a parent, an ordered list of children and a
set of fields. A field has a name and a value; its type is the type of its value (int or
string).

The root node exists from the start. Its handle is `0#0`, its type is `root`, and it has no
parent and no fields. Every other node has exactly one parent, so the nodes form one tree
under the root. A node owns its children: deleting a node deletes its whole subtree.

**Ids and generations.** A new node gets the smallest positive id that no live node has.
Every id counts how many nodes have been given it; the new node's generation is that count
after it is increased. So the first node with id 5 is `5#1`, and the next node that gets
id 5, after that one was deleted, is `5#2`.

**Handles.** A handle `<id>#<gen>` is:
- **live** when a live node has that id and that generation;
- **stale** when it is not live but a node with that id and that generation was created
  earlier, that is when the generation is from 1 to the id's count;
- **unknown** otherwise. `0#0` is always live and every other handle with id 0 is unknown.

A stale handle stays stale forever, also after its id is given to a new node.

## Output and errors

Each command writes zero or more lines. A command that fails writes exactly one line,
`error <Kind>`, changes nothing, and the script goes on with the next command.

A command checks its handle arguments first, from left to right: an unknown handle fails with
`UnknownHandle` and a stale one with `StaleHandle`. Then it makes the checks listed for it,
in the order given.

A value is printed as follows. An int is printed in decimal without leading zeros, with a
`-` before a negative value. A string is printed with its quotes, exactly as it was written.

## Commands

- `new <parent> <type>` creates a node of type `<type>` without fields as the last child of
  `<parent>` and prints its handle.
- `del <node>` fails with `RootNode` when `<node>` is the root. Otherwise it deletes the node
  and all its descendants and prints `deleted <n>`, where `<n>` is the number of nodes
  deleted.
- `set <node> <field> <value>` fails with `TypeMismatch` when the node has a field of that
  name whose value has another type. Otherwise it gives the field that value, adding the
  field when the node does not have it. It prints nothing.
- `get <node> <field>` fails with `NoField` when the node has no such field. Otherwise it
  prints the field's value.
- `add <node> <field> <int>` fails with `NoField` when the node has no such field, with
  `TypeMismatch` when the field is not an int, and with `Overflow` when the sum lies outside
  -9223372036854775808 .. 9223372036854775807. Otherwise it adds `<int>` to the field and
  prints the new value.
- `show <node>` prints the subtree of `<node>` in pre-order: a node, then the subtree of each
  of its children in child order. Each node is one line: two spaces for each level below
  `<node>`, the handle, a space and the type, then for each field, in byte order of the field
  names, a space, the name, `=` and the value.
- `children <node>` prints one line: the handles of the node's children in child order,
  separated by one space, or `-` when it has none.
- `parent <node>` prints the handle of the node's parent, or `-` for the root.
- `count` prints the number of live nodes, the root included.

The error kinds of this part are `UnknownHandle`, `StaleHandle`, `RootNode`, `NoField`,
`TypeMismatch` and `Overflow`.

## Example

Script:

```text
new 0#0 folder
new 1#1 file
set 2#1 size 10
add 2#1 size 5
new 0#0 folder
del 1#1
new 0#0 item
get 2#1 size
show 0#0
```

Output:

```text
1#1
2#1
15
3#1
deleted 2
1#2
error StaleHandle
0#0 root
  3#1 folder
  1#2 item
```

## Later parts

Later parts extend this program. They define more commands, value forms and output only where
this part defines none; for example a line that is malformed here may become a valid command
later. Everything this part defines keeps its meaning, and the tests of this part are run
again on every later part.
