#!/usr/bin/env bash
# Speaks into fake microphones while a fake app plays something else, and checks
# that each captionear instance hears only what it should. All of it happens in a
# private copy of the sound system, so real microphones stay off.
# Usage: tests/microphone_capture.sh [path/to/captionear-cli]
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
if [ -z "${CAPTIONEAR_PRIVATE_AUDIO:-}" ]; then
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    mkdir -p "$work"/{run,config/wireplumber/main.lua.d,config/wireplumber/bluetooth.lua.d,state}
    chmod 700 "$work/run"
    printf '%s\n' 'alsa_monitor.enabled = false' 'v4l2_monitor.enabled = false' 'libcamera_monitor.enabled = false' \
        >"$work/config/wireplumber/main.lua.d/51-no-devices.lua"
    echo 'bluez_monitor.enabled = false' >"$work/config/wireplumber/bluetooth.lua.d/51-no-devices.lua"
    GVFS_DISABLE_FUSE=1 CAPTIONEAR_PRIVATE_AUDIO=$work XDG_RUNTIME_DIR=$work/run PIPEWIRE_RUNTIME_DIR=$work/run \
        XDG_CONFIG_HOME=$work/config XDG_STATE_HOME=$work/state dbus-run-session -- "$0" "$@"
    exit
fi

work=$CAPTIONEAR_PRIVATE_AUDIO
bin=${1:-$root/build/src/captionear-cli}
trap 'kill $(jobs -p) 2>/dev/null || true' EXIT
pipewire >"$work/pipewire.log" 2>&1 &
sleep 0.5
wireplumber >"$work/wireplumber.log" 2>&1 &
sleep 1.5
fail() { echo "FAIL: $1"; tail -n 4 "$work"/*.txt "$work"/*.err; exit 1; }

device() {  # name, class
    pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=$1 node.description=\"Test $1\"
        media.class=$2 audio.position=[MONO] object.linger=true }" >/dev/null
}
device MicA Audio/Source/Virtual
device MicB Audio/Source/Virtual
device Speakers Audio/Sink
default() { pw-metadata -n default 0 "default.configured.audio.$1" "{ \"name\": \"$2\" }" Spa:String:JSON >/dev/null; }
default sink Speakers
default source MicA
sleep 1
if pw-cli ls Node | grep -q 'alsa_'; then fail "a real sound device is in reach"; fi

espeak-ng -v en-us -s 140 -w "$work/app.wav" "The library opens at nine in the morning. Please return your books."
espeak-ng -v en-us -s 140 -w "$work/second.wav" "The weather will be sunny on Sunday, with a gentle wind from the sea."
speech=$root/build/_deps/whisper-src/samples/jfk.wav

[ "$("$bin" --list | grep -c '^Mic[AB]  (Test Mic[AB])$')" = 2 ] || fail "both microphones should be listed"
speak() {  # microphone, file: nothing plays into one by itself, so connect it by hand
    pw-cat -p --target 0 -P "{ node.name = \"into$1\" }" "$2" &
    for _ in $(seq 40); do
        pw-link "into$1:output_MONO" "$1:input_MONO" 2>/dev/null && break
        sleep 0.1
    done
    wait $!
}
start() {  # name, arguments
    local name=$1
    shift
    "$bin" --lang en "$@" >"$work/$name.txt" 2>"$work/$name.err" &
}
start default --mic
start second --mic=MicB
start missing --mic=Unplugged
start system
for _ in $(seq 80); do
    [ "$(cat "$work"/{default,second,system}.err | grep -c listening)" = 3 ] && grep -q waiting "$work/missing.err" && break
    sleep 0.5
done
speak MicA "$speech" & a=$!
pw-cat -p --target Speakers "$work/app.wav" & b=$!
wait "$a" "$b"
sleep 2
default source MicB  # as if another microphone was plugged in and chosen
sleep 1
pw-metadata -n default 0 default.audio.source | grep -q MicB || fail "the test couldn't change the default microphone"
speak MicB "$work/second.wav"
for _ in $(seq 60); do
    grep -qi weather "$work/default.txt" && grep -qi weather "$work/second.txt" && break
    sleep 0.5
done
sleep 1
for name in default second missing system; do echo "--- $name"; cat "$work/$name.err" "$work/$name.txt"; done
pw-link -l | grep -q 'MicB:capture' || fail "it should still be listening"
pkill -INT -P $$ -f -- "--lang en"
sleep 1.5
! pw-link -l | grep -q captionear || fail "a microphone is still in use after stopping"

heard() { grep -qi "$2" "$work/$1.txt"; }
heard default 'fellow americans' || fail "the default microphone wasn't heard"
heard default weather || fail "it didn't follow the default microphone"
heard second weather || fail "the chosen microphone wasn't heard"
! heard second americans || fail "the other microphone was heard"
heard system library || fail "the app wasn't heard"
! heard system 'americans\|weather' || fail "a microphone was heard without being asked for"
! heard default library || fail "the app was heard through the microphone"
[ ! -s "$work/missing.txt" ] || fail "a microphone that isn't there was replaced by another"
echo PASS
