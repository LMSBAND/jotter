#!/bin/sh
# Build dist/Jotter-arm64.dmg, on a Mac: Jotter.app holding Jotter and what it
# needs to run (Qt, Python with numpy and matplotlib, a dictionary), in a disk
# image to drag it out of. (Homebrew's Qt has no browser engine, so there is no
# jotter-pdf: PDF export uses a Chrome or Edge that is installed.)
# Needs Homebrew and Xcode's command line tools; .github/workflows/macos.yml
# runs this on GitHub. Qt and the libraries are Homebrew's, which are built for
# the macOS they are installed on: the app runs on that macOS and newer ones.
#
# On an Intel Mac it builds dist/Jotter-x86_64.dmg instead, for older Macs:
# Homebrew's libraries would tie it to the macOS it is built on, so Qt is the
# Qt Company's own 5.15.2 (which runs from macOS 10.13 on), the spelling
# library is built here, and everything is built for JOTTER_MACOS_MIN (10.13
# if it is not said). The R inside is CRAN's, which wants macOS 11: on an
# older one Jotter runs, and R cells do not.
#
# Signing. With MACOS_SIGN_IDENTITY set (the name of a "Developer ID
# Application" certificate in a keychain that is open), the app and the disk
# image are signed with it, with the hardened runtime; with APPLE_API_KEY_PATH,
# APPLE_API_KEY_ID and APPLE_API_ISSUER_ID as well (an App Store Connect key),
# the disk image is sent to Apple to be notarized and the answer stapled to
# it, so that a Mac opens it without asking. Without them the app is signed
# "ad hoc" (an Apple-silicon Mac runs nothing unsigned), and macOS asks first.
set -e
cd "$(dirname "$0")/.."
SRC=$PWD
WORK=$SRC/build/macos
DEPS=$WORK/deps
APP=$WORK/Jotter.app
C=$APP/Contents
ARCH=$(uname -m)
JOBS=$(sysctl -n hw.ncpu)
KF5=v5.116.0
mkdir -p "$WORK" dist

export HOMEBREW_NO_INSTALL_CLEANUP=1 HOMEBREW_NO_ENV_HINTS=1
if [ "$ARCH" = x86_64 ]; then
    OLD=1
    export MACOSX_DEPLOYMENT_TARGET=${JOTTER_MACOS_MIN:-10.13}     # (every compiler and CMake go by this)
    brew install pkgconf cmake
    QT=$WORK/qt/5.15.2/clang_64
    if [ ! -x "$QT/bin/macdeployqt" ]; then
        python3 -m venv "$WORK/aqt"
        "$WORK/aqt/bin/pip" install --quiet aqtinstall
        "$WORK/aqt/bin/aqt" install-qt mac desktop 5.15.2 clang_64 -O "$WORK/qt"
    fi
    # Hunspell, as a library inside the program.
    if [ ! -f "$DEPS/lib/pkgconfig/hunspell.pc" ]; then
        rm -rf "$WORK/hunspell-src" && mkdir -p "$WORK/hunspell-src"
        curl -fsSL https://github.com/hunspell/hunspell/releases/download/v1.7.2/hunspell-1.7.2.tar.gz \
            | tar -xz -C "$WORK/hunspell-src" --strip-components 1
        (cd "$WORK/hunspell-src" && ./configure --quiet --prefix="$DEPS" --disable-shared --enable-static --disable-nls \
            && make -s -j"$JOBS" && make -s install)
    fi
else
    OLD=
    brew install qt@5 hunspell pkgconf cmake
    QT=$(brew --prefix qt@5)
fi

# MD4C as Jotter ships it everywhere (newer ones read "$" differently), built
# into the program.
if [ ! -f "$DEPS/lib/pkgconfig/md4c.pc" ]; then
    rm -rf "$WORK/md4c"
    git clone -q --depth 1 --branch release-0.4.8 https://github.com/mity/md4c "$WORK/md4c"
    cmake -S "$WORK/md4c" -B "$WORK/md4c/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=OFF
    cmake --build "$WORK/md4c/build" && cmake --install "$WORK/md4c/build"
fi
export PKG_CONFIG_PATH="$DEPS/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

# KDE's syntax highlighting is not in Homebrew for Qt 5: built here from its
# source, with the build scripts (ECM) of the same release.
if [ ! -f "$DEPS/lib/cmake/KF5SyntaxHighlighting/KF5SyntaxHighlightingConfig.cmake" ]; then
    rm -rf "$WORK/kde" && mkdir -p "$WORK/kde" && cd "$WORK/kde"
    git clone -q --depth 1 --branch $KF5 https://github.com/KDE/extra-cmake-modules ecm
    git clone -q --depth 1 --branch $KF5 https://github.com/KDE/syntax-highlighting ksh
    cmake -S ecm -B ecm-build -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DBUILD_TESTING=OFF -DBUILD_HTML_DOCS=OFF -DBUILD_MAN_DOCS=OFF -DBUILD_QTHELP_DOCS=OFF
    cmake --build ecm-build && cmake --install ecm-build
    cmake -S ksh -B ksh-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
        -DCMAKE_PREFIX_PATH="$DEPS;$QT" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_TESTING=OFF
    cmake --build ksh-build -j"$JOBS" && cmake --install ksh-build
    cd "$SRC"
fi

cmake -S "$SRC" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$DEPS;$QT"
cmake --build "$WORK/build" -j"$JOBS"

# A relocatable Python (python-build-standalone) with what plots need, and
# without what a read-only, plotting Python never uses. pip stays: `pip install`
# in a cell puts libraries in a folder of Jotter's own (librariesDir in kernel.cpp).
if [ ! -x "$WORK/python/bin/python3" ]; then
    [ "$ARCH" = arm64 ] && PYARCH=aarch64 || PYARCH=$ARCH
    url=$(curl -fsSL ${GITHUB_TOKEN:+-H "Authorization: Bearer $GITHUB_TOKEN"} \
              https://api.github.com/repos/astral-sh/python-build-standalone/releases/latest \
        | grep -o "https://[^\"]*cpython-3\.12\.[0-9]*[^\"/]*$PYARCH-apple-darwin-install_only_stripped\.tar\.gz" | head -1)
    test -n "$url"
    curl -fsSL -o "$WORK/python.tar.gz" "$url"
    rm -rf "$WORK/python" && tar -xzf "$WORK/python.tar.gz" -C "$WORK" && rm "$WORK/python.tar.gz"
    if [ -n "$OLD" ]; then
        # (pip would take what suits this machine's macOS: it is told which one they are for)
        "$WORK/python/bin/python3" -m pip install --no-cache-dir --only-binary=:all: \
            --platform "macosx_$(echo "$MACOSX_DEPLOYMENT_TARGET" | tr . _)_x86_64" \
            --target "$WORK/python/lib/python3.12/site-packages" numpy matplotlib
    else
        "$WORK/python/bin/python3" -m pip install --no-cache-dir --only-binary=:all: numpy matplotlib
    fi
    (cd "$WORK/python" \
        && rm -rf lib/python3.12/test lib/python3.12/idlelib lib/python3.12/tkinter lib/python3.12/turtledemo \
                  lib/python3.12/ensurepip lib/python3.12/lib2to3 lib/tcl* lib/tk* lib/itcl* lib/thread* \
                  lib/libtcl* lib/libtk* share/man include \
                  bin/pip* \
        && find lib/python3.12/site-packages -type d \( -name tests -o -name sample_data \) -prune -exec rm -rf {} + \
        && (bin/python3 -m compileall -q lib/python3.12 || true))
fi

# An R: CRAN's own for the Mac. That is an installer for /Library/Frameworks;
# the R in it is taken out instead and, in the script that starts it, told to
# go by where it is. (What it is linked against it names by where the installer
# would have put it; R looks for those beside itself when they are not there.
# Rscript goes by RHOME, which Jotter sets: rEnvironment in kernel.cpp.)
if [ ! -x "$WORK/R/bin/Rscript" ]; then
    pkg=$(curl -fsSL https://cloud.r-project.org/bin/macosx/ | grep -o "href=\"[^\"]*$ARCH[^\"]*\.pkg\"" | head -1 | sed 's/^href="//; s/"$//')
    test -n "$pkg" || echo "CRAN has no R for $ARCH: the app is built without one."
fi
if [ ! -x "$WORK/R/bin/Rscript" ] && [ -n "$pkg" ]; then
    curl -fsSL -o "$WORK/R.pkg" "https://cloud.r-project.org/bin/macosx/$pkg"
    rm -rf "$WORK/Rpkg" "$WORK/R"
    pkgutil --expand-full "$WORK/R.pkg" "$WORK/Rpkg"
    home=$(find "$WORK/Rpkg" -type d -path '*/R.framework/Versions/*/Resources' | head -1)
    test -n "$home"
    mkdir -p "$WORK/R/bin" "$WORK/R/lib"
    cp -R "$home" "$WORK/R/lib/R"
    rm -rf "$WORK/Rpkg" "$WORK/R.pkg" "$WORK/R/lib/R/tests"
    sed -i '' -e 's|^R_HOME_DIR=.*|R_HOME_DIR="$(cd "$(dirname "$0")/.." \&\& pwd -P)"|' \
        -e 's|^R_SHARE_DIR=.*|R_SHARE_DIR="${R_HOME}/share"|' -e 's|^R_INCLUDE_DIR=.*|R_INCLUDE_DIR="${R_HOME}/include"|' \
        -e 's|^R_DOC_DIR=.*|R_DOC_DIR="${R_HOME}/doc"|' "$WORK/R/lib/R/bin/R"
    cp "$WORK/R/lib/R/bin/Rscript" "$WORK/R/bin/Rscript"
    printf '#!/bin/sh\nexec "$(cd "$(dirname "$0")/../lib/R/bin" && pwd -P)/R" "$@"\n' > "$WORK/R/bin/R"
    chmod +x "$WORK/R/bin/R"
    echo "$pkg" | sed 's|.*/R-||; s|-.*||' > "$WORK/R/VERSION"
fi

# The dictionary Jotter ships everywhere: SCOWL's en_US, as its makers publish it.
if [ ! -f "$WORK/hunspell/en_US.dic" ]; then
    curl -fsSL -o "$WORK/en_US.zip" https://downloads.sourceforge.net/wordlist/hunspell-en_US-2020.12.07.zip
    mkdir -p "$WORK/hunspell" && unzip -o -q "$WORK/en_US.zip" en_US.aff en_US.dic -d "$WORK/hunspell" && rm "$WORK/en_US.zip"
fi

# The app: the programs, and beside them what they look for (see bundledPython,
# findDictionary, pdfHelper).
rm -rf "$APP"
mkdir -p "$C/MacOS" "$C/Resources" "$C/share/hunspell"
VERSION=$(sed -n 's/^project(jotter VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
sed -e "s/@VERSION@/$VERSION/g" -e "s/@MACOS@/${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}/" \
    packaging/macos/Info.plist > "$C/Info.plist"
cp packaging/macos/Jotter.icns "$C/Resources/"
cp "$WORK/build/jotter" "$C/MacOS/"
cp -a "$WORK/python" "$C/python"
[ ! -d "$WORK/R" ] || cp -a "$WORK/R" "$C/R"
cp "$WORK/hunspell/en_US.aff" "$WORK/hunspell/en_US.dic" "$C/share/hunspell/"

# Jotter's licence, and those of what it is shipped with.
mkdir -p "$C/Resources/licenses"
cp LICENSE THIRD-PARTY.md "$C/Resources/licenses/"
cp -R licenses "$C/Resources/licenses/licenses"
for licence in data/fonts/*/OFL.txt data/fonts/*/LICENSE.md; do
    [ -f "$licence" ] || continue
    mkdir -p "$C/Resources/licenses/fonts/$(basename "$(dirname "$licence")")"
    cp "$licence" "$C/Resources/licenses/fonts/$(basename "$(dirname "$licence")")/"
done

# Qt and the other libraries, with every path to them rewritten to inside the
# app. macdeployqt brings what the main program links; the PDF helper and the
# plugins it would leave out (SVG for the icons, "offscreen" for the helper,
# which shows nothing) are named to it.
P=$C/PlugIns
mkdir -p "$P/platforms" "$P/imageformats" "$P/iconengines"
cp "$QT/plugins/platforms/libqoffscreen.dylib" "$P/platforms/"
cp "$QT/plugins/imageformats/libqsvg.dylib" "$QT/plugins/imageformats/libqgif.dylib" "$P/imageformats/"
cp "$QT/plugins/iconengines/libqsvgicon.dylib" "$P/iconengines/"
chmod u+w "$P"/*/*.dylib
set -- "-executable=$P/platforms/libqoffscreen.dylib" "-executable=$P/imageformats/libqsvg.dylib" \
       "-executable=$P/imageformats/libqgif.dylib" \
       "-executable=$P/iconengines/libqsvgicon.dylib"
if [ -f "$WORK/build/jotter-pdf" ]; then
    cp "$WORK/build/jotter-pdf" "$C/MacOS/"
    set -- "$@" "-executable=$C/MacOS/jotter-pdf"
fi
"$QT/bin/macdeployqt" "$APP" -verbose=1 "-libpath=$DEPS/lib" "$@"

# Homebrew's libraries name some of their own kind by "@rpath" (or by where
# Homebrew has them), which macdeployqt does not follow: those are brought too,
# and named by where they now are.
F=$C/Frameworks
while :; do
    more=
    for lib in "$F"/*.dylib; do
        for dep in $(otool -L "$lib" | sed 1d | awk '{print $1}' | grep -E '^(@rpath/lib[^/]*\.dylib|(/opt/homebrew|/usr/local)/.*\.dylib)$' || true); do
            name=$(basename "$dep")
            [ "$name" = "$(basename "$lib")" ] && continue      # (its own name)
            if [ ! -f "$F/$name" ]; then
                case $dep in
                    @rpath/*) cp "$(brew --prefix)/lib/$name" "$F/$name" ;;
                    *) cp "$dep" "$F/$name" ;;
                esac
                chmod u+w "$F/$name"
                more=1
            fi
            install_name_tool -change "$dep" "@loader_path/$name" "$lib" 2>/dev/null
        done
    done
    [ -n "$more" ] || break
done

# Nothing in the app may still point at this machine's Homebrew or build folder.
left=$(find "$C/MacOS" "$C/Frameworks" "$C/PlugIns" -type f | while read -r f; do
    file -b "$f" | grep -q Mach-O || continue
    own=$(otool -D "$f" | sed 1d)
    otool -L "$f" | sed 1d | awk '{print $1}' | grep -v -x -F "${own:-none}" \
        | grep -E "^(/opt/homebrew|/usr/local|$WORK)" | sed "s|^|$f: |"
done)
if [ -n "$left" ]; then
    echo "Still pointing outside the app:"
    echo "$left"
    exit 1
fi

# The oldest macOS each part of the app says it runs on (the highest of what
# its programs and libraries say), so that what was built can be seen to be
# for the Macs it is meant for.
echo "Oldest macOS, by part of the app:"
for part in MacOS Frameworks PlugIns python R; do
    [ -d "$C/$part" ] || continue
    find "$C/$part" -type f \( -perm -u+x -o -name '*.dylib' -o -name '*.so' \) | while read -r f; do
        file -b "$f" | grep -q Mach-O || continue
        otool -l "$f" | awk '/LC_VERSION_MIN_MACOSX/ { getline; getline; print $2 } /LC_BUILD_VERSION/ { getline; getline; getline; print $2 }'
    done | sort -t. -k1,1n -k2,2n | tail -1 | sed "s|^|  $part: |"
done

if [ -n "$MACOS_SIGN_IDENTITY" ]; then
    # Python and R load libraries that are not Apple's or this developer's (what
    # pip and install.packages() bring later), and R finds its own by a DYLD
    # variable: the hardened runtime has to be told to let them.
    cat > "$WORK/interpreter.entitlements" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.cs.disable-library-validation</key>
    <true/>
    <key>com.apple.security.cs.allow-dyld-environment-variables</key>
    <true/>
    <key>com.apple.security.cs.allow-unsigned-executable-memory</key>
    <true/>
</dict>
</plist>
PLIST
    # Links that lead nowhere (R has some, to where its installer would have put
    # it) cannot be sealed into a signature: they go.
    find "$C" -type l | while read -r link; do
        if [ ! -e "$link" ]; then
            echo "A link to nowhere, removed: $link -> $(readlink "$link")"
            rm "$link"
        fi
    done
    # Every program and library in it (the app's own programs last, with the
    # app), then the frameworks, then the app: inside out, as codesign wants.
    find "$C" -type f | while read -r f; do
        case $f in
            "$C/MacOS/"*) continue ;;
        esac
        kind=$(file -b "$f")
        case $kind in
            *Mach-O*executable*)
                codesign --force --options runtime --timestamp --entitlements "$WORK/interpreter.entitlements" --sign "$MACOS_SIGN_IDENTITY" "$f" ;;
            *Mach-O*)
                codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$f" ;;
        esac
    done
    for framework in "$C/Frameworks"/*.framework; do
        if [ -d "$framework" ]; then
            codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$framework"
        fi
    done
    for program in "$C/MacOS"/*; do
        [ "$program" = "$C/MacOS/jotter" ] || codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$program"
    done
    codesign --force --options runtime --timestamp --sign "$MACOS_SIGN_IDENTITY" "$APP"
    codesign --verify --deep --strict --verbose=2 "$APP"
    echo "Signed as: $MACOS_SIGN_IDENTITY"
else
    codesign --force --deep --sign - "$APP"
    echo "Signed ad hoc (no MACOS_SIGN_IDENTITY)."
fi

# The disk image: the app, and the folder to drag it to.
rm -rf "$WORK/dmg" "dist/Jotter-$ARCH.dmg"
mkdir "$WORK/dmg"
cp -a "$APP" "$WORK/dmg/"
ln -s /Applications "$WORK/dmg/Applications"
for try in 1 2 3; do        # (the first try now and then finds the folder "busy")
    hdiutil create -quiet -volname Jotter -srcfolder "$WORK/dmg" -ov -format UDZO "dist/Jotter-$ARCH.dmg" && break
    sleep 5
done

if [ -n "$MACOS_SIGN_IDENTITY" ]; then
    codesign --force --timestamp --sign "$MACOS_SIGN_IDENTITY" "dist/Jotter-$ARCH.dmg"
fi
if [ -n "$MACOS_SIGN_IDENTITY" ] && [ -n "$APPLE_API_KEY_PATH" ]; then
    # Apple looks it over (a few minutes); what it says is stapled to the image, so it opens offline too.
    xcrun notarytool submit "dist/Jotter-$ARCH.dmg" --key "$APPLE_API_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" \
        --wait 2>&1 | tee "$WORK/notary.log"
    if ! grep -q "status: Accepted" "$WORK/notary.log"; then
        id=$(sed -n 's/^ *id: *//p' "$WORK/notary.log" | head -1)
        [ -z "$id" ] || xcrun notarytool log "$id" --key "$APPLE_API_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" || true
        echo "Apple did not notarize it."
        exit 1
    fi
    xcrun stapler staple "dist/Jotter-$ARCH.dmg"
    spctl --assess --type open --context context:primary-signature --verbose=2 "dist/Jotter-$ARCH.dmg"
    echo "Notarized."
fi
ls -lh "dist/Jotter-$ARCH.dmg"
