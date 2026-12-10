#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Download large installers in resumable, independently verified ranges.
set -euo pipefail
url=$1
sha=$2
dest=$3
chunk=${DOWNLOAD_CHUNK_BYTES:-67108864}
headers=$(mktemp)
part="$dest.part"
trap 'rm -f -- "$headers" "$part"' EXIT
file_size() {
    stat -c %s "$1" 2>/dev/null || stat -f %z "$1"
}
curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
    --connect-timeout 30 --max-time 120 "$url" -o "$headers" -I
size=$(awk 'tolower($1) == "content-length:" {value=$2} END {gsub("\\r", "", value); print value}' "$headers")
[[ $size =~ ^[0-9]+$ ]] || { echo "Missing Content-Length for $url" >&2; exit 1; }
offset=$(file_size "$dest" 2>/dev/null || echo 0)
while (( offset < size )); do
    end=$((offset + chunk - 1))
    (( end < size )) || end=$((size - 1))
    expected=$((end - offset + 1))
    for attempt in 1 2 3 4; do
        echo "Downloading $dest bytes $offset-$end/$size (attempt $attempt/4)"
        if curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
                --connect-timeout 30 --max-time 600 --range "$offset-$end" "$url" -o "$part" &&
                [[ $(file_size "$part") == "$expected" ]]; then
            break
        fi
        [[ $attempt != 4 ]] || { echo "Failed range $offset-$end for $url" >&2; exit 1; }
        sleep $((attempt * 5))
    done
    cat "$part" >> "$dest"
    rm -f "$part"
    offset=$((end + 1))
done
if command -v sha256sum >/dev/null; then
    echo "$sha  $dest" | sha256sum -c -
else
    echo "$sha  $dest" | shasum -a 256 -c -
fi
