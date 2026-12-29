#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# release_upload.sh TAG FILE...: the release workflow's one way to add files to a release (gh release upload --clobber).
# Only a draft takes them. A release that is published (or not there) is refused, so a workflow run again after the
# release went out cannot put new packages under the signatures made for the old ones (D-09), and a draft loses the
# signatures over each file put there again (below); installer/sign-release.ps1 checks every signature of a draft against
# its file again before the draft is published.
#
# Every gh call is made up to three times, a little further apart each time: the release's check jobs add their files beside each
# other.
#
# Needs GH_TOKEN and GITHUB_REPOSITORY, as a workflow step has them.
set -eu
[ $# -ge 2 ] || { echo "usage: release_upload.sh TAG FILE..." >&2; exit 2; }
tag=$1
shift
# retry command...: NEBULA_GH_PAUSE is the pause's step in seconds.
retry() {
  attempt=1
  while :; do
    "$@" && return 0
    [ "$attempt" -lt 3 ] || return 1
    sleep $((attempt * ${NEBULA_GH_PAUSE:-5}))
    attempt=$((attempt + 1))
  done
}
draft=$(retry gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json isDraft --jq .isDraft) ||
  { echo "release_upload.sh: there is no release $tag" >&2; exit 1; }
if [ "$draft" != true ]; then
  echo "release_upload.sh: $tag is published: nothing is added to it (tag a new version, or make it a draft again first)" >&2
  exit 1
fi
# A file put there again (a run again before publishing, after installer/sign-release.ps1 signed the draft) makes what was
# signed over it stale: its <file>.sig, SHA256SUMS, and for a new unsigned Android app the signed one made from the old.
# They are taken away first, so the draft never holds a signature for another file and the signing script signs again.
assets=$(retry gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json assets --jq '.assets[].name')
for file in "$@"; do
  name=${file##*/}
  stale="$name.sig SHA256SUMS"
  case $name in *-Android-unsigned.apk) signed=${name%-unsigned.apk}.apk; stale="$stale $signed $signed.sig" ;; esac
  for asset in $stale; do
    if printf '%s\n' "$assets" | grep -qxF "$asset"; then
      tries=1
      while ! gh release delete-asset "$tag" "$asset" --repo "$GITHUB_REPOSITORY" --yes; do
        # Another package's job may have taken it away in the same moment (SHA256SUMS is all packages'): gone is what counts.
        left=$(retry gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json assets --jq '.assets[].name')
        printf '%s\n' "$left" | grep -qxF "$asset" || break
        if [ "$tries" -ge 3 ]; then
          echo "release_upload.sh: $asset, made for the $name before this one, stays on $tag" >&2
          exit 1
        fi
        sleep $((tries * ${NEBULA_GH_PAUSE:-5}))
        tries=$((tries + 1))
      done
      assets=$(printf '%s\n' "$assets" | grep -vxF "$asset" || true)
      echo "release_upload.sh: $asset was made for the $name before this one: taken away"
    fi
  done
done
# --clobber: an attempt after a broken-off one replaces what that one left, under the same name.
retry gh release upload "$tag" "$@" --repo "$GITHUB_REPOSITORY" --clobber
