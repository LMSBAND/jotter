#!/bin/sh
# Put a version of Jotter out: the tests, the four packages (AppImage and
# .tar.gz, the Windows installer, the Mac disk image), a GitHub release holding
# them, and the new Jotter in ~/.local/bin.
#   packaging/release.sh 0.3.3            what is new: the commits since the last version
#   packaging/release.sh 0.3.3 new.md     ...or the lines of new.md
#   packaging/release.sh -n               build and test everything here, send nothing anywhere
# What goes out is master as it is committed: it is built in a clean copy of
# it (build/release), so nothing lying about in this folder gets in. Needs
# Docker and a gh that is logged in; the Mac is built on GitHub (macos.yml).
set -e
FROM=$PWD
cd "$(dirname "$0")/.."
REPO=LMSBAND/jotter
TOP=$PWD
COPY=$TOP/build/release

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

# The Mac build takes the longest and runs elsewhere: started first.
if [ -z "$TRY" ]; then
    git push -q origin master
    newest() { gh run list --repo $REPO --workflow macos.yml --limit 1 --json databaseId --jq '.[0].databaseId'; }
    before=$(newest)
    gh workflow run macos.yml --repo $REPO --ref master
    RUN=$before
    for try in 1 2 3 4 5 6 7 8 9 10 11 12; do
        sleep 5
        RUN=$(newest)
        [ "$RUN" = "$before" ] || break
    done
    [ "$RUN" != "$before" ] || { echo "The Mac build did not start."; exit 1; }
    echo "== the Mac build: https://github.com/$REPO/actions/runs/$RUN"
fi

echo "== the AppImage and the .tar.gz"
packaging/appimage.sh >"$TOP/build/release-appimage.log" 2>&1 || { tail -30 "$TOP/build/release-appimage.log"; exit 1; }
echo "== the Windows installer"
packaging/windows.sh >"$TOP/build/release-windows.log" 2>&1 || { tail -30 "$TOP/build/release-windows.log"; exit 1; }
built=$(dist/Jotter-x86_64.AppImage --version)
[ "$built" = "jotter $VERSION" ] || { echo "The AppImage says \"$built\", not $VERSION."; exit 1; }

if [ -z "$TRY" ]; then
    echo "== waiting for the Mac build"
    gh run watch "$RUN" --repo $REPO --interval 30 --exit-status >/dev/null 2>&1 \
        || { echo "The Mac build failed: https://github.com/$REPO/actions/runs/$RUN"; exit 1; }
    gh run download "$RUN" --repo $REPO --name Jotter-arm64 --dir dist
fi
# What Help > Check for Updates checks a download against before it installs it.
(cd dist && sha256sum Jotter-Setup-x86_64.exe Jotter-x86_64.AppImage Jotter-x86_64.tar.gz $( [ -z "$TRY" ] && echo Jotter-arm64.dmg ) >SHA256SUMS)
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

**Mac (Apple silicon, macOS 15 or newer):** `Jotter-arm64.dmg`. Open it and drag Jotter to Applications. It is not signed with an Apple developer certificate, so the first start is refused: System Settings > Privacy & Security > "Open Anyway".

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
gh release create "v$VERSION" --repo $REPO --title "Jotter $VERSION" --notes-file "$TOP/build/release-notes.md" \
    dist/Jotter-Setup-x86_64.exe dist/Jotter-x86_64.AppImage dist/Jotter-x86_64.tar.gz dist/Jotter-arm64.dmg dist/SHA256SUMS

packaging/local.sh
echo "== Jotter $VERSION is out"
