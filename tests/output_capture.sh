#!/usr/bin/env bash
# Plays to several outputs at once and checks that "all audio" hears each of
# them, but nothing twice. All of it happens in a private copy of the sound
# system. Usage: tests/output_capture.sh [path/to/captionear-cli]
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
fail() { echo "FAIL: $1"; pw-link -l; tail -n 6 "$work"/*.txt "$work"/*.err; exit 1; }

device() {  # name, class
    pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=$1 node.description=\"Test $1\"
        media.class=$2 audio.position=[MONO] object.linger=true }" >/dev/null
}
device Speakers Audio/Sink
device Headset Audio/Sink
device Mic Audio/Source/Virtual
pw-metadata -n default 0 default.configured.audio.sink '{ "name": "Speakers" }' Spa:String:JSON >/dev/null
sleep 1
if pw-cli ls Node | grep -q 'alsa_'; then fail "a real sound device is in reach"; fi

espeak-ng -v en-us -s 140 -w "$work/second.wav" "The library opens at nine in the morning. Please return your books."
python3 -c 'import sys, wave
with wave.open(sys.argv[1], "wb") as f:
    f.setparams((1, 2, 16000, 0, "NONE", ""))
    f.writeframes(bytes(16000 * 2 * 90))' "$work/silence.wav"
speech=$root/build/_deps/whisper-src/samples/jfk.wav
"$bin" --lang en >"$work/all.txt" 2>"$work/all.err" &
for _ in $(seq 80); do grep -q listening "$work/all.err" && break; sleep 0.5; done

# What it listens to, in alphabetical order.
heard() { pw-link -l | awk '/^[^ ]/ {port = $1} /\|-> captionear:/ {sub(/:.*/, "", port); print port}' | LC_ALL=C sort | xargs; }
expect() {  # outputs, what is going on
    for _ in $(seq 20); do [ "$(heard)" = "$1" ] && break; sleep 0.1; done
    sleep 0.3
    [ "$(heard)" = "$1" ] || fail "$2: it should listen to '$1', not '$(heard)'"
}
state() { pw-dump | awk -v name="\"node.name\": \"$1\"" '/"state":/ {state = $2} index($0, name) {print state}'; }
silence() { exec pw-cat -p --target "$1" -P "{ node.name = \"${2:-player}\" }" "$work/silence.wav"; }

expect Speakers "nothing playing"
silence Speakers & only=$!
sleep 1
[[ $(state Speakers) == *running* && $(state Headset) != *running* ]] || fail "an output that isn't used should stay asleep"
silence Headset & other=$!
expect "Headset Speakers" "two outputs in use"
kill "$other"
expect Speakers "the second output no longer in use"
kill "$only"

pw-loopback -m '[ MONO ]' --capture-props='media.class=Audio/Sink node.name=Equaliser' \
    --playback-props='node.name=EqualiserOut target.object=Headset' >/dev/null 2>&1 & virtual=$!
sleep 1
silence Equaliser & through=$!
expect "Headset Speakers" "a virtual output passing sound to the headset"
equaliser=$(pw-cli ls Node | awk '$1 == "id" {id = $2} /node.name = "Equaliser"/ {sub(",", "", id); print id}')
wpctl set-mute "$equaliser" 1
expect "Equaliser Headset Speakers" "that virtual output muted, so nothing comes out of it"
wpctl set-mute "$equaliser" 0
expect "Headset Speakers" "and no longer muted"
silence Headset & direct=$!
expect "Headset Speakers" "the headset also playing something of its own"
kill "$through" "$direct" "$virtual"
expect Speakers "all of that gone"

# Two outputs that share a feed, and each play something else too. Listening to
# both would repeat the feed, so one of them gives way to its other sounds.
connect() {
    for _ in $(seq 40); do pw-link "$1" "$2" 2>/dev/null && return; sleep 0.1; done
    fail "the test couldn't connect $1 to $2"
}
pw-loopback -m '[ MONO ]' --capture-props='media.class=Audio/Sink node.name=Both' \
    --playback-props='node.name=BothOut target.object=Headset' >/dev/null 2>&1 & virtual=$!
connect BothOut:output_MONO Speakers:playback_MONO
silence Both shared & shared=$!
silence Speakers left & left=$!
silence Headset right & right=$!
expect "Speakers right" "a virtual output feeding two outputs in use"
kill "$right"
expect Speakers "only one of them still playing something else"
kill "$shared" "$left" "$virtual"
expect Speakers "that gone too"
silence Speakers twice & twice=$!
connect twice:output_MONO Headset:playback_MONO
expect Speakers "one app connected to two outputs"
kill "$twice"
expect Speakers "nothing playing again"

pw-cat -p --target Speakers "$speech"
pw-cat -p --target Headset "$work/second.wav"
for _ in $(seq 60); do grep -qi books "$work/all.txt" && break; sleep 0.5; done
cat "$work/all.txt"
grep -qi 'fellow americans' "$work/all.txt" || fail "the default output wasn't heard"
grep -qi library "$work/all.txt" || fail "the second output wasn't heard"
echo PASS
