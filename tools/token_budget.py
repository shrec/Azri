#!/usr/bin/env python3
"""Count the tokens of the AZRI reference plus the MCP tool schemas.

Usage: python tools/token_budget.py <azri binary>

It starts `<azri> mcp <dir>` (the directory lives in `.scratch/token_budget` of
the repository and is removed at the end), asks it for `tools/list`, and counts
with `messages.count_tokens` (official `anthropic` SDK, model claude-opus-5-5):

  reference  Docs/reference/azri-mvp.md as the text of one user message;
  tools      the same one-character message with the tools minus without them.

It prints `reference`, `tools`, `total` and `budget 20000: PASS|FAIL` and exits 0
on PASS and 1 on FAIL. When nothing could be measured (no `anthropic` package, no
credentials, no tool list) it prints `not measured: <reason>` to stderr, reports
no number and exits 2.
"""

import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRATCH = ROOT / ".scratch" / "token_budget"
REFERENCE = ROOT / "Docs" / "reference" / "azri-mvp.md"
MODEL = "claude-opus-5-5"
BUDGET = 20000
SERVER_TIMEOUT_SECONDS = 60
LIST_REQUEST_ID = 2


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


def run(binary):
    tools = fetch_tools(binary)
    client = make_client()
    reference, tool_tokens = measure(client, tools)
    total = reference + tool_tokens
    passed = total <= BUDGET
    print(f"reference {reference}")
    print(f"tools {tool_tokens}")
    print(f"total {total}")
    print(f"budget {BUDGET}: {'PASS' if passed else 'FAIL'}")
    return 0 if passed else 1


def main(argv):
    if len(argv) != 2:
        print("usage: python tools/token_budget.py <azri binary>", file=sys.stderr)
        return 2
    shutil.rmtree(SCRATCH, ignore_errors=True)
    try:
        return run(Path(argv[1]).resolve())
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
