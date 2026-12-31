#!/usr/bin/env bash
# Host test of the scripts that decide what CI looks at, on a made-up repository:
# tools/check-no-firmware.sh --new, and tools/needs-build.sh.
# Usage: test_ci_scripts.sh <scratch dir>
set -euo pipefail
T="$(realpath -m "$1")"
TOOLS="$(cd "$(dirname "$0")/../../tools" && pwd)"
rm -rf "$T"
mkdir -p "$T/repo/docs/boards/ib01" "$T/repo/src"
cd "$T/repo"
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.invalid GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.invalid
checks=0 fails=0
commit() { git add -A && git commit -qm "$1"; }
back() { git reset -q --hard base; }
scan() { # <what> <0 passes, 1 is refused> [commit]
    local rc=0
    checks=$((checks + 1))
    "$TOOLS/check-no-firmware.sh" --new "${3:-base}" > "$T/scan.log" 2>&1 || rc=$?
    [[ $rc == "$2" ]] || { fails=$((fails + 1)); echo "FAIL test_ci_scripts: scan, $1: $rc, not $2"; }
}
build() { # <what> <true or false> [commit]
    local got
    checks=$((checks + 1))
    got=$("$TOOLS/needs-build.sh" "${3:-base}")
    [[ $got == "build=$2" ]] || { fails=$((fails + 1)); echo "FAIL test_ci_scripts: $1: $got"; }
}

git init -q -b main .
echo 'int a;' > src/a.c
echo note > docs/note.md
echo guide > docs/boards/ib01/install.md
commit base
git tag base

scan "nothing new" 0
build "nothing new" false

echo more >> docs/note.md; echo x > README.md; echo x > docs/tool.tcl; commit notes
scan "notes" 0
build "notes" false
back
echo more >> docs/boards/ib01/install.md; commit guide
build "the guide that tests run" true
back
git mv src/a.c docs/a.md; commit moved
build "code moved to the notes" true
back
echo 'int b;' > src/b.c; commit code; echo more >> docs/note.md; commit notes
scan "code" 0
build "code, then notes" true
build "a commit that is not there" true 0000000000000000000000000000000000000000
back

echo x > key.pem; commit key; git rm -q key.pem; commit "key removed"
scan "a key added and removed again" 1
back
git mv src/a.c src/a.bin; commit renamed
scan "a known file under a refused name" 1
back
printf 'a\0b' > src/c.c; commit binary
scan "a binary" 1
back
git checkout -qb side; echo x > dump.raw; commit side
git checkout -q main; echo 'int c;' > src/c.c; commit main; git merge -q --no-edit side
scan "a dump on a merged branch" 1
scan "a commit that is not there" 128 nothing
back

echo "test_ci_scripts: $checks checks, $fails failed"
[[ $fails == 0 ]]
