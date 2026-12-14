#!/usr/bin/env bash
# Downloads the UCI HAR dataset (~60 MB) into data/ucihar.
# Source: https://archive.ics.uci.edu/dataset/240 (CC BY 4.0)
set -euo pipefail
DEST="$(cd "$(dirname "$0")/.." && pwd)/data/ucihar"
URL="https://archive.ics.uci.edu/static/public/240/human+activity+recognition+using+smartphones.zip"
mkdir -p "$DEST"
cd "$DEST"
if [[ -d "UCI HAR Dataset" ]]; then echo "already present: $DEST"; exit 0; fi
curl -fL -o outer.zip "$URL"
unzip -q outer.zip
unzip -q "UCI HAR Dataset.zip"
rm -f outer.zip "UCI HAR Dataset.zip"
echo "done: $DEST/UCI HAR Dataset"
