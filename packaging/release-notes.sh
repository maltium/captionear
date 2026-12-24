#!/bin/bash
# Prints what CHANGELOG.md says about a version. Usage: packaging/release-notes.sh 0.1.0
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."
notes=$(awk -v title="## $1" '/^## / {inside = ($0 == title); next} inside' CHANGELOG.md | sed '/./,$!d')
if [ -z "$notes" ]; then
    echo "CHANGELOG.md has no section \"## $1\"" >&2
    exit 1
fi
printf '%s\n' "$notes"
