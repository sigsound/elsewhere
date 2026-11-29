#!/bin/bash
# Copyright (C) 2026 Fuzz LLC
# SPDX-License-Identifier: AGPL-3.0-or-later
# Editing together over the live connection. Two Elsewhere instances ("Alice" and "Bob") open their
# own copy of a shared project. A fake cloud service copies only the connection handshake
# (Collab/live) between them, never the change logs or presence files, so everything else has to go
# over the connection: an edit (timed), undo that leaves the other person's later change alone,
# pointers, a ping, Follow and Bring Everyone Here, both editing at once, talking, a recording (its audio
# file sent over the connection), the loop, Follow playback and recording together in a live session. Passes if there are
# no NET-FAIL lines and both end up with identical projects.
#
# With NO_DIRECT=1 it instead blocks direct connections (as some networks do) and checks that both
# say they can't connect.
#
# Usage: [NO_DIRECT=1] scripts/tests/collab-network.sh <project folder containing a .elsewhere> [Debug|Release]
set -uo pipefail
cd "$(dirname "$0")/../.."
SRC="${1:?project folder}"; CONFIG="${2:-Release}"
if [ "$CONFIG" = "Debug" ]; then APP=build-xcode/Elsewhere_artefacts/Debug/Elsewhere.app/Contents/MacOS/Elsewhere
else APP=build/Elsewhere_artefacts/Release/Elsewhere.app/Contents/MacOS/Elsewhere; fi
APP="$PWD/$APP"
T=$(mktemp -d); mkdir -p "$T/a" "$T/b" "$T/out"
if [ -n "${NO_DIRECT:-}" ]; then export ELSEWHERE_TEST_NO_DIRECT=1 ELSEWHERE_TEST_CANT_CONNECT_MS=5000; fi
NAME=$(basename "$SRC"); cp -R "$SRC" "$T/a/" || { echo "Couldn't copy $SRC"; exit 1; }; PA="$T/a/$NAME"; rm -rf "$PA/.elsewhere-lock" "$PA/Collab"
EDIT=$(ls "$PA"/*.elsewhere | head -1); grep -q 'elsewhereCollab="1"' "$EDIT" || sed -i '' 's/<EDIT /<EDIT elsewhereCollab="1" /' "$EDIT"
cp -R "$PA" "$T/b/"; PB="$T/b/$NAME"; EDITB="$PB/$(basename "$EDIT")"
mkdir -p "$PA/Collab/live" "$PB/Collab/live"
( for i in $(seq 1 200); do sleep 0.5
    rsync -a --update "$PA/Collab/live/" "$PB/Collab/live/"; rsync -a --update "$PB/Collab/live/" "$PA/Collab/live/"
  done ) 2>/dev/null &
SYNC=$!
ELSEWHERE_USER_ID=aaaaaaaaaaaaaaaa ELSEWHERE_USER_NAME=Alice "$APP" --no-audio --open "$EDIT" --net-test A "$T/out" > "$T/A.log" 2>&1 &
A_PID=$!
ELSEWHERE_USER_ID=bbbbbbbbbbbbbbbb ELSEWHERE_USER_NAME=Bob "$APP" --no-audio --open "$EDITB" --net-test B "$T/out" > "$T/B.log" 2>&1 &
B_PID=$!
wait $A_PID $B_PID; kill $SYNC 2>/dev/null; wait $SYNC 2>/dev/null
grep -h "^NET" "$T/A.log" "$T/B.log"
grep -h "Assertion" "$T/A.log" "$T/B.log" | sort | uniq -c
if grep -qh "^NET-FAIL" "$T/A.log" "$T/B.log"; then echo "FAIL (see $T)"; exit 1; fi
if [ -n "${NO_DIRECT:-}" ] && [ -f "$T/out/A.xml" ] && [ -f "$T/out/B.xml" ]; then echo "PASS: both said they couldn't connect directly"; rm -rf "$T"; exit 0; fi
if cmp -s "$T/out/A.xml" "$T/out/B.xml"; then echo "PASS: edits, undo, pointers, pings, following, talking, a recording, the loop and recording together all went over the connection"; rm -rf "$T"; exit 0
else echo "FAIL: projects differ (see $T)"; diff <(xmllint --format "$T/out/A.xml") <(xmllint --format "$T/out/B.xml") | head -40; exit 1; fi
