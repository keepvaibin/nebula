#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# release_upload.sh TAG FILE...: the release workflow's one way to add files to a release (gh release upload --clobber).
# Only a draft takes them. A release that is published (or not there) is refused, so a workflow run again after the
# release went out cannot put new packages under the signatures made for the old ones (D-09); installer/sign-release.ps1
# checks every signature of a draft against its file again before the draft is published.
#
# Needs GH_TOKEN and GITHUB_REPOSITORY, as a workflow step has them.
set -eu
[ $# -ge 2 ] || { echo "usage: release_upload.sh TAG FILE..." >&2; exit 2; }
tag=$1
shift
draft=$(gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json isDraft --jq .isDraft) ||
  { echo "release_upload.sh: there is no release $tag" >&2; exit 1; }
if [ "$draft" != true ]; then
  echo "release_upload.sh: $tag is published: nothing is added to it (tag a new version, or make it a draft again first)" >&2
  exit 1
fi
gh release upload "$tag" "$@" --repo "$GITHUB_REPOSITORY" --clobber
