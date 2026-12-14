#!/bin/sh
# Put a version of Jotter out: the tests, the packages made here (AppImage and
# .tar.gz, the Windows installer), a GitHub release holding them, and the new
# Jotter in ~/.local/bin.
#   packaging/release.sh 0.3.3            what is new: the commits since the last version
#   packaging/release.sh 0.3.3 new.md     ...or the lines of new.md
#   packaging/release.sh -n               build and test everything here, send nothing anywhere
#   packaging/release.sh --mac            the Mac disk image of the newest version, added to its release
#   packaging/release.sh --mac 0.3.3      ...or of that one
# What goes out is master as it is committed: it is built in a clean copy of
# it (build/release), so nothing lying about in this folder gets in. Needs
# Docker and a gh that is logged in.
#
# The Mac is built on GitHub (macos.yml), which takes a quarter of an hour: so
# not with every version, but with --mac once a version has been tried. Until
# then a release carries the newest Mac disk image there is, shown as what it
# is ("Jotter 0.3.2 for Mac"): the download on the site goes on working, and a
# Mac that checks for updates is told of the version it can have.
set -e
FROM=$PWD
cd "$(dirname "$0")/.."
REPO=LMSBAND/jotter
TOP=$PWD
COPY=$TOP/build/release

# The newest run of the Mac build there is.
newest() { gh run list --repo $REPO --workflow macos.yml --limit 1 --json databaseId --jq '.[0].databaseId'; }

if [ "$1" = --mac ]; then
    gh auth status >/dev/null 2>&1 || { echo "gh is not logged in."; exit 1; }
    TAG=${2:+v$2}
    [ -n "$TAG" ] || TAG=$(gh release view --repo $REPO --json tagName --jq .tagName)
    gh release view "$TAG" --repo $REPO >/dev/null 2>&1 || { echo "There is no $TAG to add the Mac build to."; exit 1; }
    VERSION=${TAG#v}
    before=$(newest)
    gh workflow run macos.yml --repo $REPO --ref "$TAG"     # (the version as it was put out, not master as it is now)
    RUN=$before
    for try in 1 2 3 4 5 6 7 8 9 10 11 12; do
        sleep 5
        RUN=$(newest)
        [ "$RUN" = "$before" ] || break
    done
    [ "$RUN" != "$before" ] || { echo "The Mac build did not start."; exit 1; }
    echo "== the Mac build of Jotter $VERSION: https://github.com/$REPO/actions/runs/$RUN"
    gh run watch "$RUN" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Mac build failed: https://github.com/$REPO/actions/runs/$RUN"; exit 1; }
    MAC=$TOP/build/mac
    rm -rf "$MAC"
    mkdir -p "$MAC"
    gh run download "$RUN" --repo $REPO --name Jotter-arm64 --dir "$MAC"
    # The release's list of checksums, with this file's in place of the one it carried.
    gh release download "$TAG" --repo $REPO --pattern SHA256SUMS --dir "$MAC"
    (cd "$MAC" && { grep -v ' Jotter-arm64.dmg$' SHA256SUMS >sums || true; } && sha256sum Jotter-arm64.dmg >>sums && mv sums SHA256SUMS)
    gh release upload "$TAG" --repo $REPO --clobber "$MAC/Jotter-arm64.dmg" "$MAC/SHA256SUMS"
    # ...and what the release says of the Mac: that it is this version now.
    gh release view "$TAG" --repo $REPO --json body --jq .body \
        | sed 's/^\*\*Mac (Apple silicon, macOS 15 or newer):\*\*.*$/**Mac (Apple silicon, macOS 15 or newer):** `Jotter-arm64.dmg`. Open it and drag Jotter to Applications. It is signed and notarized by Apple./' \
        >"$MAC/notes.md"
    gh release edit "$TAG" --repo $REPO --notes-file "$MAC/notes.md" >/dev/null
    mkdir -p "$TOP/dist"
    cp "$MAC/Jotter-arm64.dmg" "$TOP/dist/"
    echo "== Jotter $VERSION for the Mac is out"
    exit 0
fi

TRY=
if [ "$1" = -n ]; then
    TRY=1
    shift
fi
VERSION=$1
NEW=$2
case $NEW in
    /* | "") ;;
    *) NEW=$FROM/$NEW ;;
esac
HAS=$(sed -n 's/^project(jotter VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
if [ -n "$TRY" ]; then
    VERSION=$HAS
else
    case $VERSION in
        [0-9]*.[0-9]*.[0-9]*) ;;
        *) echo "usage: packaging/release.sh 0.3.3 [new.md]   (the version now is $HAS)"; exit 1 ;;
    esac
    [ -z "$NEW" ] || [ -f "$NEW" ] || { echo "No such file: $NEW"; exit 1; }
    [ "$(git branch --show-current)" = master ] || { echo "Not on master."; exit 1; }
    if git rev-parse -q --verify "refs/tags/v$VERSION" >/dev/null; then
        echo "There is a v$VERSION already."
        exit 1
    fi
    gh auth status >/dev/null 2>&1 || { echo "gh is not logged in."; exit 1; }
    if [ "$HAS" != "$VERSION" ]; then
        git diff --quiet HEAD -- CMakeLists.txt || { echo "CMakeLists.txt has changes that are not committed."; exit 1; }
        sed -i "s/^project(jotter VERSION $HAS /project(jotter VERSION $VERSION /" CMakeLists.txt
        git commit -q -m "Version $VERSION" CMakeLists.txt
    fi
fi
COMMIT=$(git rev-parse HEAD)

# The clean copy.
git worktree remove --force "$COPY" 2>/dev/null || rm -rf "$COPY"
git worktree prune
git worktree add -q --detach "$COPY" "$COMMIT"
trap 'cd "$TOP"; git worktree remove --force "$COPY" 2>/dev/null || true' EXIT
cd "$COPY"

echo "== Jotter $VERSION ($(git rev-parse --short HEAD)): the tests"
packaging/local.sh test >"$TOP/build/release-tests.log" 2>&1 || { tail -30 "$TOP/build/release-tests.log"; exit 1; }
tail -1 "$TOP/build/release-tests.log"

[ -n "$TRY" ] || git push -q origin master

echo "== the AppImage and the .tar.gz"
packaging/appimage.sh >"$TOP/build/release-appimage.log" 2>&1 || { tail -30 "$TOP/build/release-appimage.log"; exit 1; }
echo "== the Windows installer"
packaging/windows.sh >"$TOP/build/release-windows.log" 2>&1 || { tail -30 "$TOP/build/release-windows.log"; exit 1; }
built=$(dist/Jotter-x86_64.AppImage --version)
[ "$built" = "jotter $VERSION" ] || { echo "The AppImage says \"$built\", not $VERSION."; exit 1; }

# The Mac disk image is not made now (see the top): the release carries the
# one the release before it has, shown as the version it is.
MACIS=
INTELIS=
if [ -z "$TRY" ]; then
    was=$(gh release view --repo $REPO --json tagName --jq .tagName 2>/dev/null || true)
    if [ -n "$was" ] && gh release download "$was" --repo $REPO --pattern Jotter-arm64.dmg --dir dist 2>/dev/null; then
        MACIS=$(gh release view "$was" --repo $REPO --json assets --jq '.assets[] | select(.name == "Jotter-arm64.dmg") | .label // ""')
        case $MACIS in
            "Jotter "*" for Mac") ;;                # (that one carried it too)
            *) MACIS="Jotter ${was#v} for Mac" ;;
        esac
        echo "== the Mac disk image is the one there was: $MACIS"
    fi
    # ...and the one for Intel Macs and older macOS, if it has one
    if [ -n "$was" ] && gh release download "$was" --repo $REPO --pattern Jotter-x86_64.dmg --dir dist 2>/dev/null; then
        INTELIS=$(gh release view "$was" --repo $REPO --json assets --jq '.assets[] | select(.name == "Jotter-x86_64.dmg") | .label // ""')
        case $INTELIS in
            "Jotter "[0-9]*" for Intel Macs") ;;
            *) INTELIS="Jotter ${was#v} for Intel Macs" ;;
        esac
        echo "== the Intel Mac disk image is the one there was: $INTELIS"
    fi
fi
# What Help > Check for Updates checks a download against before it installs it.
(cd dist && sha256sum Jotter-Setup-x86_64.exe Jotter-x86_64.AppImage Jotter-x86_64.tar.gz $( [ -n "$MACIS" ] && echo Jotter-arm64.dmg ) $( [ -n "$INTELIS" ] && echo Jotter-x86_64.dmg ) >SHA256SUMS)
mkdir -p "$TOP/dist"
cp dist/Jotter-* dist/SHA256SUMS "$TOP/dist/"
ls -lh dist
if [ -n "$TRY" ]; then
    echo "== built and tested, nothing sent (the packages are in dist/)"
    exit 0
fi

# What the release says.
last=$(git describe --tags --abbrev=0 --match 'v*' 2>/dev/null || true)
{
    cat <<'EOF'
A word processor with runnable code cells. Nothing else needs installing: Python with numpy and matplotlib, SQLite and a dictionary are inside.

**Windows 10/11:** `Jotter-Setup-x86_64.exe`. It is not signed, so Windows asks first: "More info", then "Run anyway".

EOF
    if [ -n "$MACIS" ]; then
        printf '**Mac (Apple silicon, macOS 15 or newer):** `Jotter-arm64.dmg` is %s for now: the Mac build of this version follows once it has been tried. Open it and drag Jotter to Applications. It is signed and notarized by Apple.\n\n' "${MACIS% for Mac}"
    fi
    if [ -n "$INTELIS" ]; then
        printf '**Mac (Intel, macOS 10.13 or newer):** `Jotter-x86_64.dmg` is %s, for older Macs.\n\n' "${INTELIS% for Intel Macs}"
    fi
    cat <<'EOF'
**Linux:** `Jotter-x86_64.AppImage` (`chmod +x`, then run it), or `Jotter-x86_64.tar.gz` (unpack, run `Jotter/AppRun`).

New in this version:
EOF
    if [ -n "$NEW" ]; then
        cat "$NEW"
    else
        git log --no-merges --format='- %s' ${last:+$last..}HEAD | grep -v '^- Version [0-9.]*$' || true
    fi
    printf '\nComing from an earlier version: Help > Check for Updates.\n'
} >"$TOP/build/release-notes.md"

echo "== the release"
git tag "v$VERSION" "$COMMIT"
git push -q origin "v$VERSION"
set -- dist/Jotter-Setup-x86_64.exe dist/Jotter-x86_64.AppImage dist/Jotter-x86_64.tar.gz
[ -z "$MACIS" ] || set -- "$@" "dist/Jotter-arm64.dmg#$MACIS"
[ -z "$INTELIS" ] || set -- "$@" "dist/Jotter-x86_64.dmg#$INTELIS"
gh release create "v$VERSION" --repo $REPO --title "Jotter $VERSION" --notes-file "$TOP/build/release-notes.md" "$@" dist/SHA256SUMS

packaging/local.sh
echo "== Jotter $VERSION is out"
