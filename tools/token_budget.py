#!/usr/bin/env python3
"""Count the tokens of the AZRI reference plus the MCP tool schemas.

Usage: python tools/token_budget.py [--via api|claude-code] <azri binary>

It starts `<azri> mcp <dir>` (the directory lives in `.scratch/token_budget` of
the repository and is removed at the end) and asks it for `tools/list`. Both
backends then report two numbers:

  reference  Docs/reference/azri-mvp.md as the text of one user message;
  tools      the MCP tool schemas.

--via api (the default) counts with `messages.count_tokens` (official
`anthropic` SDK, model claude-opus-5-5); `tools` is the one-character message
with the tools minus the same message without them.

--via claude-code counts on a Claude subscription, without an API key: it runs
`claude -p --output-format json --model claude-opus-5-5 --strict-mcp-config
--max-turns 1` four times in the order base, reference, tools, base, the prompt
on stdin, with cwd `.scratch/token_budget/cc` (base: a fixed suffix only;
reference: reference text + suffix; tools: the tool schemas as compact JSON text
+ suffix). The total input of one run is input_tokens +
cache_creation_input_tokens + cache_read_input_tokens. The two base runs bracket
the others: base = the mean of the two base totals, rounded down; `reference`
and `tools` are the differences to that base, so the system prompt Claude Code
adds cancels out. If the two base totals differ by more than 300 tokens, the
whole sequence runs once more; if they differ by more than 300 again, nothing
is measured: `not measured: unstable base: <b1> vs <b2> tokens`. The API
tool-use preamble is not included.

It prints `reference`, `tools`, `total` and `budget 20000: PASS|FAIL` (the
claude-code backend first prints a `via claude-code ...` line and a line
`base <b1> <b2>` with the two base totals of the sequence used) and exits 0 on
PASS and 1 on FAIL. When nothing could be measured (no `anthropic` package, no
credentials, no `claude` CLI, a non-zero exit, a timeout, bad JSON, no usage, no tool list,
an unstable base)
it prints `not measured: <reason>` to stderr, reports no number and exits 2.
"""

import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRATCH = ROOT / ".scratch" / "token_budget"
CLAUDE_DIR = SCRATCH / "cc"
REFERENCE = ROOT / "Docs" / "reference" / "azri-mvp.md"
MODEL = "claude-opus-5-5"
BUDGET = 20000
SERVER_TIMEOUT_SECONDS = 60
CLAUDE_TIMEOUT_SECONDS = 300
LIST_REQUEST_ID = 2
VIA_CHOICES = ("api", "claude-code")
PROMPT_SUFFIX = "\n\nReply with the single word ok."
USAGE_FIELDS = ("input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens")
BASE_TOLERANCE_TOKENS = 300
BASE_ATTEMPTS = 2


class NotMeasured(Exception):
    """Nothing was measured; the message is the reason."""


def mcp_requests():
    return [
        {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "token_budget", "version": "0"},
            },
        },
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": LIST_REQUEST_ID, "method": "tools/list"},
    ]


def fetch_tools(binary):
    """The `tools` array of `tools/list`, from one run of `<binary> mcp <dir>`."""
    workspace = SCRATCH / "workspace"
    workspace.mkdir(parents=True, exist_ok=True)
    payload = "".join(json.dumps(request) + "\n" for request in mcp_requests())
    try:
        done = subprocess.run(
            [str(binary), "mcp", str(workspace)],
            input=payload.encode("utf-8"),
            capture_output=True,
            timeout=SERVER_TIMEOUT_SECONDS,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as error:
        raise NotMeasured(f"cannot run {binary}: {error}") from error
    if done.returncode != 0:
        raise NotMeasured(f"{binary} mcp exited with {done.returncode}")
    for line in done.stdout.decode("utf-8").splitlines():
        if not line.strip():
            continue
        reply = json.loads(line)
        if reply.get("id") == LIST_REQUEST_ID:
            tools = reply.get("result", {}).get("tools")
            if not tools:
                raise NotMeasured("tools/list returned no tools")
            return tools
    raise NotMeasured("no reply to tools/list")


def api_tools(tools):
    """The MCP tool list in the shape of the Messages API `tools` parameter."""
    return [
        {
            "name": tool["name"],
            "description": tool.get("description", ""),
            "input_schema": tool["inputSchema"],
        }
        for tool in tools
    ]


def count(client, messages, tools=None):
    arguments = {"model": MODEL, "messages": messages}
    if tools is not None:
        arguments["tools"] = tools
    return client.messages.count_tokens(**arguments).input_tokens


def measure(client, tools):
    """(reference tokens, tool tokens) with the SDK client."""
    import anthropic

    text = REFERENCE.read_text(encoding="utf-8")
    dot = [{"role": "user", "content": "."}]
    try:
        reference = count(client, [{"role": "user", "content": text}])
        tool_tokens = count(client, dot, api_tools(tools)) - count(client, dot)
    except (anthropic.AuthenticationError, anthropic.PermissionDeniedError) as error:
        raise NotMeasured(f"no usable credentials: {error}") from error
    except TypeError as error:
        # The SDK raises a TypeError at call time when no credential was found.
        if "authentication" in str(error).lower():
            raise NotMeasured(f"no credentials: {error}") from error
        raise
    return reference, tool_tokens


def make_client():
    try:
        import anthropic
    except ImportError as error:
        raise NotMeasured(f"the anthropic package is not importable: {error}") from error
    try:
        return anthropic.Anthropic()
    except Exception as error:  # the SDK names no single construction error
        raise NotMeasured(f"cannot create the Anthropic client: {error}") from error


def claude_total(claude, prompt):
    """Total input tokens of one `claude -p` run: input + cache creation + cache read.

    The prompt goes on stdin: the npm shim on Windows is a .cmd file, so a prompt
    in argv would be cut at LF, expanded by cmd.exe and capped at 32,767 characters.
    """
    CLAUDE_DIR.mkdir(parents=True, exist_ok=True)
    command = [
        claude,
        "-p",
        "--output-format",
        "json",
        "--model",
        MODEL,
        "--strict-mcp-config",
        "--max-turns",
        "1",
    ]
    try:
        done = subprocess.run(
            command,
            input=prompt.encode("utf-8"),
            cwd=str(CLAUDE_DIR),
            capture_output=True,
            timeout=CLAUDE_TIMEOUT_SECONDS,
            check=False,
        )
    except subprocess.TimeoutExpired as error:
        raise NotMeasured(f"claude timed out after {CLAUDE_TIMEOUT_SECONDS} s") from error
    except OSError as error:
        reason = error.strerror or type(error).__name__
        raise NotMeasured(f"cannot run claude: {reason}") from error
    if done.returncode != 0:
        raw = done.stderr if done.stderr else done.stdout
        tail = raw.decode("utf-8", errors="replace")[-500:]
        raise NotMeasured(f"claude exited with {done.returncode}: {tail}")
    try:
        reply = json.loads(done.stdout.decode("utf-8"))
    except ValueError as error:  # includes UnicodeDecodeError and JSONDecodeError
        raise NotMeasured(f"claude printed no valid JSON: {error}") from error
    usage = reply.get("usage") if isinstance(reply, dict) else None
    if not isinstance(usage, dict):
        raise NotMeasured("claude JSON has no usage object")
    total = 0
    for field in USAGE_FIELDS:
        value = usage.get(field)
        if isinstance(value, bool) or not isinstance(value, int):
            raise NotMeasured(f"claude usage has no integer {field}")
        total += value
    return total


def claude_sequence(claude, text, schemas):
    """One sequence base, reference, tools, base: (reference run, tools run, b1, b2) totals."""
    b1 = claude_total(claude, PROMPT_SUFFIX)
    reference_total = claude_total(claude, text + PROMPT_SUFFIX)
    tools_total = claude_total(claude, schemas + PROMPT_SUFFIX)
    b2 = claude_total(claude, PROMPT_SUFFIX)
    return reference_total, tools_total, b1, b2


def measure_claude_code(tools):
    """(reference tokens, tool tokens, b1, b2) from `claude -p` runs.

    The base is the mean of the two bracketing base totals, rounded down. When they
    differ by more than BASE_TOLERANCE_TOKENS the whole sequence runs once more; a
    second disagreement is NotMeasured.
    """
    claude = shutil.which("claude")
    if claude is None:
        raise NotMeasured("the claude CLI is not on PATH")
    text = REFERENCE.read_text(encoding="utf-8")
    schemas = json.dumps(api_tools(tools), indent=None, separators=(",", ":"))
    for _ in range(BASE_ATTEMPTS):
        reference_total, tools_total, b1, b2 = claude_sequence(claude, text, schemas)
        if abs(b1 - b2) <= BASE_TOLERANCE_TOKENS:
            base = (b1 + b2) // 2
            return reference_total - base, tools_total - base, b1, b2
    raise NotMeasured(f"unstable base: {b1} vs {b2} tokens")


def run(binary, via):
    tools = fetch_tools(binary)
    if via == "claude-code":
        reference, tool_tokens, b1, b2 = measure_claude_code(tools)
        print(
            "via claude-code (tool schemas counted as JSON text; "
            "the API tool-use preamble is not included)"
        )
        print(f"base {b1} {b2}")
    else:
        client = make_client()
        reference, tool_tokens = measure(client, tools)
    total = reference + tool_tokens
    passed = total <= BUDGET
    print(f"reference {reference}")
    print(f"tools {tool_tokens}")
    print(f"total {total}")
    print(f"budget {BUDGET}: {'PASS' if passed else 'FAIL'}")
    return 0 if passed else 1


def parse_arguments(argv):
    """(binary, via) from `[--via api|claude-code] <azri binary>`, or None on a usage error."""
    arguments = argv[1:]
    via = "api"
    if len(arguments) == 3 and arguments[0] == "--via" and arguments[1] in VIA_CHOICES:
        via = arguments[1]
        arguments = arguments[2:]
    if len(arguments) != 1 or arguments[0].startswith("--"):
        return None
    return arguments[0], via


def main(argv):
    parsed = parse_arguments(argv)
    if parsed is None:
        print(
            "usage: python tools/token_budget.py [--via api|claude-code] <azri binary>",
            file=sys.stderr,
        )
        return 2
    binary, via = parsed
    shutil.rmtree(SCRATCH, ignore_errors=True)
    try:
        return run(Path(binary).resolve(), via)
    except NotMeasured as error:
        print(f"not measured: {error}", file=sys.stderr)
        return 2
    except Exception as error:  # a crash measured nothing: never exit 1, which means FAIL
        print(f"not measured: {type(error).__name__}: {error}", file=sys.stderr)
        return 2
    finally:
        shutil.rmtree(SCRATCH, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
