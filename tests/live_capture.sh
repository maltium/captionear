#!/usr/bin/env bash
# Plays two fake "apps" into a temporary silent output and checks that each
# captionear instance hears only its own app, including after the app closes
# and reopens its stream. Usage: tests/live_capture.sh [path/to/captionear-cli]
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${1:-$root/build/src/captionear-cli}
shift || true
work=$(mktemp -d)
sink=captionear_test_$$
A=CaptionearTestA$$
B=CaptionearTestB$$
module=$(pactl load-module module-null-sink sink_name=$sink sink_properties=device.description=CaptionearTest)
pids=()
cleanup() {
    for pid in "${pids[@]}"; do kill "$pid" 2>/dev/null || true; done
    pactl unload-module "$module"
    rm -rf "$work"
}
trap cleanup EXIT

espeak-ng -v en-us -s 140 -w "$work/decoy.wav" \
    "The library opens at nine in the morning. Please return your books before Friday afternoon."
speech=$root/build/_deps/whisper-src/samples/jfk.wav
play() { pw-cat -p --target "$sink" -P "{ application.name = \"$1\" }" "$2"; }

"$bin" --app "$A" --lang en --timing "$@" >"$work/a.txt" 2>"$work/a.err" & pids+=($!); a=$!
"$bin" --app "${B,,}" --lang en --timing "$@" >"$work/b.txt" 2>"$work/b.err" & pids+=($!); b=$!
for _ in $(seq 60); do
    grep -q waiting "$work/a.err" && grep -q waiting "$work/b.err" && break
    sleep 0.5
done

play "$A" "$speech" & p1=$!
play "$B" "$work/decoy.wav" & p2=$!
wait "$p1" "$p2"
sleep 1
play "$A" "$speech"  # a brand-new stream from the same app
for _ in $(seq 120); do  # the CPU-only checker builds need longer to catch up
    [ "$(grep -ic 'for your country' "$work/a.txt")" -ge 2 ] && grep -qi library "$work/b.txt" && break
    sleep 0.5
done
sleep 1
kill -INT "$a" "$b"
code=0
wait "$a" || code=$?
wait "$b" || code=$?
pids=()

echo "--- app A"; cat "$work/a.err" "$work/a.txt"
echo "--- app B"; cat "$work/b.err" "$work/b.txt"
fail() { echo "FAIL: $1"; exit 1; }
[ "$code" = 0 ] || fail "exit code $code"
[ "$(grep -ic 'fellow americans' "$work/a.txt")" = 2 ] || fail "app A should be heard twice, before and after reopening"
grep -qi 'library' "$work/b.txt" || fail "app B wasn't heard"
! grep -qi 'library\|books' "$work/a.txt" || fail "app B leaked into app A"
! grep -qi 'americans\|country' "$work/b.txt" || fail "app A leaked into app B"
echo PASS
