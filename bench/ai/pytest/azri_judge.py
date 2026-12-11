"""azri_judge: the pytest plugin of `azri_ai_bench judge` (bench/ai/suites.hpp).

The judge loads it with `-p azri_judge` (PYTHONPATH holds bench/ai/pytest). When the
environment variable AZRI_JUDGE_OUT names a file, it writes one JSON line per test there,
flushed, after the test's teardown:

  nodeid     the test file's basename, "::", then the rest of the node id
  outcome    "failed" if any phase failed, else "skipped" if one was skipped, else "passed"
  markers    the sorted names of item.iter_markers() without parametrize, skip, skipif,
             xfail, usefixtures and filterwarnings
  longrepr   the text of the failed phases (else of the skip), cut to 2000 UTF-8 bytes
  sanitizer  the text of the files that appeared in AZRI_JUDGE_SANITIZER_DIR since the
             previous test, sorted by name, read, then deleted; cut to 2000 UTF-8 bytes

Without AZRI_JUDGE_OUT it does nothing.
"""

import json
import os

import pytest

_IGNORED_MARKERS = frozenset(
    {"parametrize", "skip", "skipif", "xfail", "usefixtures", "filterwarnings"}
)
_TEXT_LIMIT = 2000
_PLUGIN_NAME = "azri_judge_writer"


def _cut(text):
    """At most the first _TEXT_LIMIT bytes of `text` in UTF-8, never half a character."""
    return text.encode("utf-8", "replace")[:_TEXT_LIMIT].decode("utf-8", "ignore")


def _node_name(nodeid):
    path, separator, rest = nodeid.partition("::")
    return path.replace("\\", "/").rsplit("/", 1)[-1] + separator + rest


class _Writer:
    def __init__(self, out_path, sanitizer_dir):
        self._out = open(out_path, "w", encoding="utf-8", errors="replace", newline="\n")
        self._sanitizer_dir = sanitizer_dir
        self._markers = {}
        self._phases = {}

    def close(self):
        self._out.close()

    @pytest.hookimpl(trylast=True)
    def pytest_collection_modifyitems(self, items):
        for item in items:
            names = {mark.name for mark in item.iter_markers()} - _IGNORED_MARKERS
            self._markers[item.nodeid] = sorted(names)

    def pytest_runtest_logreport(self, report):
        state = self._phases.setdefault(report.nodeid, {"failed": [], "skipped": []})
        if report.failed:
            state["failed"].append(report.longreprtext)
        elif report.skipped:
            state["skipped"].append(report.longreprtext)

    def pytest_runtest_logfinish(self, nodeid):
        state = self._phases.pop(nodeid, {"failed": [], "skipped": []})
        if state["failed"]:
            outcome, text = "failed", "\n".join(state["failed"])
        elif state["skipped"]:
            outcome, text = "skipped", "\n".join(state["skipped"])
        else:
            outcome, text = "passed", ""
        record = {
            "nodeid": _node_name(nodeid),
            "outcome": outcome,
            "markers": self._markers.get(nodeid, []),
            "longrepr": _cut(text),
            "sanitizer": _cut(self._take_reports()),
        }
        self._out.write(json.dumps(record, ensure_ascii=False) + "\n")
        self._out.flush()

    def _take_reports(self):
        # The judge creates the directory; a missing one is a harness error, never silence.
        if not self._sanitizer_dir:
            return ""
        texts = []
        for name in sorted(os.listdir(self._sanitizer_dir)):
            path = os.path.join(self._sanitizer_dir, name)
            if not os.path.isfile(path):
                continue
            with open(path, encoding="utf-8", errors="replace") as handle:
                texts.append(handle.read())
            os.remove(path)
        return "".join(texts)


def pytest_configure(config):
    out_path = os.environ.get("AZRI_JUDGE_OUT")
    if out_path:
        writer = _Writer(out_path, os.environ.get("AZRI_JUDGE_SANITIZER_DIR", ""))
        config.pluginmanager.register(writer, _PLUGIN_NAME)


def pytest_unconfigure(config):
    writer = config.pluginmanager.get_plugin(_PLUGIN_NAME)
    if writer is not None:
        config.pluginmanager.unregister(writer)
        writer.close()
