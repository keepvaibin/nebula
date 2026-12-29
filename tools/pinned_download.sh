#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Fetches one file whose SHA-256 is pinned: it is there whole and as pinned, or not at all.
#
#   tools/pinned_download.sh <url> <sha256> <file>
#
# NEBULA_DOWNLOADS names a folder that keeps such files (GitHub's jobs keep it between runs, .github/actions/downloads). One
# found there is held against the SHA-256 as a fetched one is: other bytes are deleted, and the file is fetched.
set -eu
[ $# -eq 3 ] || { sed -n '6p' "$0" >&2; exit 2; }
url=$1
want=$2
file=$3
if [ ${#want} -ne 64 ] || [ -n "$(printf %s "$want" | tr -d '0-9a-f')" ]; then
    echo "pinned_download.sh: '$want' is no SHA-256 ($url)" >&2
    exit 2
fi
if command -v sha256sum > /dev/null 2>&1; then sum=sha256sum; else sum="shasum -a 256"; fi
sha256() { $sum < "$1" | cut -c1-64; }

kept=${NEBULA_DOWNLOADS:+$NEBULA_DOWNLOADS/$want}
rm -f "$file"
if [ -n "$kept" ] && [ -f "$kept" ]; then
    cp "$kept" "$file"
    if [ "$(sha256 "$file")" = "$want" ]; then
        echo "kept from an earlier run: $url"
        exit 0
    fi
    echo "the kept copy of $url is not the pinned file: fetched again"
    rm -f "$file" "$kept"
fi
echo "fetching $url"
# A transfer under 1 MB/s for 30 s is ended and started again: most often the next one is fast. After three such the network
# itself is slow (one of GitHub's machines, 12-28), and the file is fetched at whatever speed there is.
curl -fsSL --retry 2 --retry-all-errors --connect-timeout 30 --speed-limit 1000000 --speed-time 30 -o "$file" "$url" ||
    curl -fsSL --retry 5 --retry-all-errors --connect-timeout 30 --speed-limit 10240 --speed-time 60 -o "$file" "$url"
got=$(sha256 "$file")
if [ "$got" != "$want" ]; then
    rm -f "$file"
    echo "pinned_download.sh: $url has SHA-256 $got, not the pinned $want: nothing kept" >&2
    exit 1
fi
if [ -n "$kept" ]; then mkdir -p "$NEBULA_DOWNLOADS" && cp "$file" "$kept"; fi
