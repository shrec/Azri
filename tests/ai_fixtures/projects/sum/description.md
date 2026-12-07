The program sums integers given on the command line or in a file.
`add <numbers...>` prints the sum of its integer arguments (0 when there are none).
`file <path>` prints the sum of the integers in the file, one per line; empty lines are skipped.
A word that is not an integer prints `not a number`, an unknown command prints `unknown command <name>`; both exit 1.
