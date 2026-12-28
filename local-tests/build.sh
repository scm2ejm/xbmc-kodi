#!/bin/bash
# Local unit tests, not meant to be pushed: compiles the functions that extract.py cuts out of the product source, with the test, and runs it.
# usage: build.sh <kodi source tree> <build folder>
# Runs in the container image localhost/kodi-master, see ~/upstream-prs/run/unit-tests.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); tree=$(cd "$1" && pwd); mkdir -p "$2"; out=$(cd "$2" && pwd)
python3 -I "$here/extract.py" "$tree" "$out"
g++ -std=c++20 -O1 -g1 -Wall -DTARGET_POSIX -DTARGET_LINUX -D_GNU_SOURCE -I"$out" -I"$tree/xbmc" \
  "$here/TestScriptDoor.cpp" "$tree/xbmc/platform/posix/threads/RecursiveMutex.cpp" -o "$out/test" -lgtest -lgtest_main -pthread
timeout -k 5 300 "$out/test" --gtest_color=no --gtest_output="xml:$out/result.xml"
