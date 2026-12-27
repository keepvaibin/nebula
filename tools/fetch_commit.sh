#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# One commit of a repository, without its history, into a new folder.
#
#   tools/fetch_commit.sh <url> <commit> <folder>
#
# The commit is named by all 40 digits and is what is checked out, or nothing is. Files byte for byte as they are kept (no
# CRLF on Windows): LumaKit's sources are packed as they are, and the release compares them. The folder must not be there
# yet: a repository that is there is never written to.
set -eu
[ $# -eq 3 ] || { sed -n '6p' "$0" >&2; exit 2; }
if [ ${#2} -ne 40 ] || [ -n "$(printf %s "$2" | tr -d '0-9a-f')" ]; then
    echo "fetch_commit.sh: '$2' is no whole commit ($1)" >&2
    exit 2
fi
[ ! -e "$3" ] || { echo "fetch_commit.sh: $3 is there already" >&2; exit 2; }
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_COMMON_DIR
git init -q "$3"
git -C "$3" config core.autocrlf false
git -C "$3" remote add origin "$1"
for try in 1 2 3; do
    if git -C "$3" fetch -q --depth 1 origin "$2"; then break; fi
    [ "$try" != 3 ] || { echo "fetch_commit.sh: $1 did not give $2" >&2; exit 1; }
done
git -C "$3" -c advice.detachedHead=false checkout -q "$2"
got=$(git -C "$3" rev-parse HEAD)
[ "$got" = "$2" ] || { echo "fetch_commit.sh: $3 holds $got, not $2" >&2; exit 1; }
echo "$1 at $2"
