#!/usr/bin/env bash
# Local Linux CI: builds the image azri-ci-linux (Ubuntu 24.04, GCC 14) and runs
# `cmake --workflow --preset gnu` on a copy of the tree inside a throw-away
# container. Nothing is written to the host's out/. The exit code is the
# workflow's. Needs Docker.
#
# The tested tree is `git stash create` (tracked files with uncommitted
# changes) or HEAD when that prints nothing. Untracked files are NOT tested.
set -euo pipefail

root="$(git rev-parse --show-toplevel)"
cd "$root"

docker build -t azri-ci-linux tools/ci

tree="$(git stash create)"
if [ -z "$tree" ]; then
    tree=HEAD
fi

git archive --format=tar "$tree" |
    docker run --rm -i azri-ci-linux \
        bash -c 'mkdir /src && cd /src && tar xf - && cmake --workflow --preset gnu'
