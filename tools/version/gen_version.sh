#!/bin/sh
# Writes version_gen/version_gen.h (only when it changed) and version_gen/version_time.h (every run) from git; the
# folder is gitignored and read by include/version_info.h. gen_version.ps1 is the same for Windows (MPLAB X pre-build
# step); this one is for builds on other systems. Both never fail the build and always exit 0.
#
#   gen_version.sh [--release]
#
# Rules (the same in both scripts, and the same as in the UD3 firmware's generator):
#   git is used only if it is on PATH and the repository root has its own .git (a zip unpacked inside another
#   repository does not take that repository's information).
#   FIBERNET_FW_VERSION  nearest tag vX.Y.Z (also old tags without "v", like 0.8) reachable from HEAD, "v" removed;
#                   include/version_base.h when there is no git, no .git or no reachable tag (shallow clone)
#   FIBERNET_FW_COMMIT   git rev-parse --short=7 HEAD, else "unknown"
#   FIBERNET_FW_AHEAD    commits after that tag, "unknown" without git or tag
#   FIBERNET_FW_DIRTY    "1" if tracked files differ from HEAD, or a submodule is at another commit or has modified
#                   tracked files. Untracked files, the generated headers (gitignored) and what MPLAB X writes
#                   by itself don't count: nbproject/private (what it has open) and nbproject/Makefile-*,
#                   Package-* (generated makefiles; some are in git), in both projects. "unknown" without git
#   FIBERNET_FW_BUILD    "release" only if asked (--release, -Release or FIBERNET_RELEASE_BUILD=1, which
#                   tools/release.ps1 sets) AND the tree is clean AND HEAD is exactly on a v[0-9]* tag; otherwise
#                   "custom" (with a warning if release was asked for)
#   FIBERNET_FW_DESCRIPTION  "0.9.0 (release, abc1234)", "custom, based on 0.8 (+65, dd58f81, modified)",
#                   "custom, based on 0.8 (dd58f81)" (no tag), "custom, based on 0.8 (no git information)"
#   FIBERNET_BUILD_DATE/TIME  local time of the run, like __DATE__ / __TIME__ ("Dec  5 2026", "14:02:07"): one build
#                   time for the whole build. Only the files that include version_info.h are compiled again for it.

ROOT=$(cd "$(dirname "$0")/../.." 2>/dev/null && pwd -P)
[ -n "$ROOT" ] || exit 0
OUT="$ROOT/version_gen"
mkdir -p "$OUT" 2>/dev/null

BASE=$(sed -n 's/^#define FIBERNET_FW_BASE_VERSION "\([^"]*\)".*/\1/p' "$ROOT/include/version_base.h" 2>/dev/null | head -n 1)
[ -n "$BASE" ] || BASE=unknown

RELEASE_REQ=0
[ "$1" = "--release" ] && RELEASE_REQ=1
[ "$FIBERNET_RELEASE_BUILD" = "1" ] && RELEASE_REQ=1

is_version() {
    echo "$1" | grep -Eq '^[0-9]+(\.[0-9]+){0,3}$'
}

VERSION=$BASE
BUILD=custom
COMMIT=unknown
AHEAD=unknown
DIRTY=unknown
HAVE_GIT=0

if command -v git >/dev/null 2>&1; then
    # only this repository (.git folder, or .git file of a worktree/submodule): a zip unpacked inside some other
    # repository must not take that repository's information
    if [ -e "$ROOT/.git" ]; then
        C=$(git -C "$ROOT" rev-parse --short=7 HEAD 2>/dev/null)
        if [ -n "$C" ]; then
            HAVE_GIT=1
            COMMIT=$C
            if S=$(git -C "$ROOT" status --porcelain --untracked-files=no --ignore-submodules=untracked -- . ':(exclude,glob)**/nbproject/private/**' ':(exclude,glob)**/nbproject/Makefile-*' ':(exclude,glob)**/nbproject/Package-*' 2>/dev/null); then
                if [ -z "$S" ]; then DIRTY=0; else DIRTY=1; fi
            fi
            D=$(git -C "$ROOT" describe --tags --long --match 'v[0-9]*' --match '[0-9]*' HEAD 2>/dev/null)
            T=$(echo "$D" | sed -n 's/^\(.*\)-\([0-9][0-9]*\)-g[0-9a-f][0-9a-f]*$/\1/p')
            A=$(echo "$D" | sed -n 's/^\(.*\)-\([0-9][0-9]*\)-g[0-9a-f][0-9a-f]*$/\2/p')
            if [ -n "$T" ] && is_version "${T#v}"; then
                VERSION=${T#v}
                AHEAD=$A
            fi
            if [ $RELEASE_REQ = 1 ]; then
                X=$(git -C "$ROOT" describe --tags --exact-match --match 'v[0-9]*' HEAD 2>/dev/null)
                if [ "$DIRTY" = 0 ] && [ -n "$X" ] && is_version "${X#v}"; then
                    BUILD=release
                    VERSION=${X#v}
                    AHEAD=0
                else
                    echo "gen_version: release build requested, but the tree is modified or HEAD is not on a v* tag: custom" >&2
                fi
            fi
        fi
    fi
fi
if [ $RELEASE_REQ = 1 ] && [ $HAVE_GIT = 0 ]; then
    echo "gen_version: release build requested, but there is no git information: custom" >&2
fi

if [ "$BUILD" = release ]; then
    DESC="$VERSION (release, $COMMIT)"
else
    P=""
    add() { if [ -z "$P" ]; then P=$1; else P="$P, $1"; fi; }
    if [ $HAVE_GIT = 1 ]; then
        [ "$AHEAD" != unknown ] && add "+$AHEAD"
        add "$COMMIT"
        [ "$DIRTY" = 1 ] && add "modified"
    else
        add "no git information"
    fi
    DESC="custom, based on $VERSION ($P)"
fi

# values are used inside C strings and inside the discovery reply (fields "key=value;")
clean() { echo "$1" | tr -d '"\\\r\n;='; }

NEW=$(printf '%s\n' \
"/* Written by tools/version/gen_version at build time from git; not in git. See include/version_info.h. */" \
"#ifndef VERSION_GEN_H" \
"#define VERSION_GEN_H" \
"#define FIBERNET_FW_VERSION \"$(clean "$VERSION")\"" \
"#define FIBERNET_FW_BUILD \"$(clean "$BUILD")\"" \
"#define FIBERNET_FW_COMMIT \"$(clean "$COMMIT")\"" \
"#define FIBERNET_FW_AHEAD \"$(clean "$AHEAD")\"" \
"#define FIBERNET_FW_DIRTY \"$(clean "$DIRTY")\"" \
"#define FIBERNET_FW_DESCRIPTION \"$(clean "$DESC")\"" \
"#endif")
OLD=$(cat "$OUT/version_gen.h" 2>/dev/null)
if [ "$NEW" != "$OLD" ]; then
    printf '%s\n' "$NEW" > "$OUT/version_gen.h.tmp" 2>/dev/null && mv -f "$OUT/version_gen.h.tmp" "$OUT/version_gen.h" 2>/dev/null \
        || echo "gen_version: cannot write $OUT/version_gen.h" >&2
fi

DATE=$(LC_ALL=C date '+%b %e %Y' 2>/dev/null)
TIME=$(LC_ALL=C date '+%H:%M:%S' 2>/dev/null)
printf '%s\n' \
"/* Written by tools/version/gen_version at every build: one build time for the whole build. Not in git. */" \
"#ifndef VERSION_TIME_H" \
"#define VERSION_TIME_H" \
"#define FIBERNET_BUILD_DATE \"$DATE\"" \
"#define FIBERNET_BUILD_TIME \"$TIME\"" \
"#endif" > "$OUT/version_time.h" 2>/dev/null || echo "gen_version: cannot write $OUT/version_time.h" >&2

echo "gen_version: Fibernet firmware $DESC" >&2
exit 0
