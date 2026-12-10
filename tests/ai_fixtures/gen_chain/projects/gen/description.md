gen: a tiny command-script runner, the fixture of tests/ai_gen_cases_test.cpp.
It runs the script named by its only argument and prints one line per command.
The commands are add <n>, show, echo <word> and audit; any other prints "unknown <command>".
