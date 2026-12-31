#!/usr/bin/env bash
# For CI: prints build=false if nothing but notes changed between a commit and HEAD, else
# build=true. A commit that is not there, as before a branch's first push, counts as true.
#   tools/needs-build.sh <commit>
set -euo pipefail
if ! git cat-file -e "${1:?usage: $0 <commit>}^{commit}" 2> /dev/null; then
    echo build=true
    exit 0
fi
# Host tests run the commands of install.md, so it is no mere note.
code=$(git diff --name-only --no-renames "$1" HEAD | awk '
    $0 == "docs/boards/ib01/install.md" { print; next }
    /\.md$/ || /^docs\// { next }
    { print }')
if [[ -n $code ]]; then echo build=true; else echo build=false; fi
