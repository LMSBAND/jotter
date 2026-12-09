#!/bin/sh
# Runs inside the build container (started by appimage.sh): compile, lay out an
# AppDir with everything Jotter needs, pack it into one file.
set -e
SRC=/src
WORK=/work
A=$WORK/AppDir

cmake -S $SRC -B $WORK/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build $WORK/build -j"$(nproc)"
rm -rf "$A"
DESTDIR=$A cmake --install $WORK/build

# What a bare machine may not have: a Python that can plot, and a dictionary.
cp -a /opt/python $A/usr/python
mkdir -p $A/usr/share/hunspell
cp /usr/share/hunspell/en_US.aff /usr/share/hunspell/en_US.dic $A/usr/share/hunspell/

# ...and an R. Posit's build expects to be in /opt/R/<version> and says so in
# the script that starts it: there it is told to go by where it is instead.
# (Rscript goes by RHOME, which Jotter sets: rEnvironment in kernel.cpp.)
R=$(readlink -f /opt/R/current)
cp -a "$R" $A/usr/R
sed -i -e 's|^R_HOME_DIR=.*|R_HOME_DIR="$(cd "$(dirname "$(readlink -f "$0")")/.." \&\& pwd)"|' \
       -e 's|^R_SHARE_DIR=.*|R_SHARE_DIR="${R_HOME}/share"|' -e 's|^R_INCLUDE_DIR=.*|R_INCLUDE_DIR="${R_HOME}/include"|' \
       -e 's|^R_DOC_DIR=.*|R_DOC_DIR="${R_HOME}/doc"|' $A/usr/R/lib/R/bin/R
basename "$R" > $A/usr/R/VERSION
printf '#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/../lib/R/bin/R" "$@"\n' > $A/usr/R/bin/R
sed -i "s|$R/lib/R|\$(R_HOME)|g" $A/usr/R/lib/R/etc/Makeconf
! grep -q "$R" $A/usr/R/lib/R/bin/R

# Qt, its plugins (X11 and Wayland, SVG icons) and the PDF engine; and what R is linked against.
cd $WORK
rm -f Jotter*.AppImage
export QMAKE=/usr/bin/qmake
export EXTRA_QT_MODULES="svg;waylandcompositor"
export EXTRA_QT_PLUGINS="$EXTRA_QT_MODULES"     # the same setting under its older name
export EXTRA_PLATFORM_PLUGINS="libqwayland-egl.so;libqwayland-generic.so;libqoffscreen.so"
export VERSION=$(sed -n 's/^project(jotter VERSION \([0-9.]*\).*/\1/p' $SRC/CMakeLists.txt)
rdeps=        # every folder of R's that holds something compiled (each package has one of its own)
for d in $A/usr/R/lib/R/bin/exec $A/usr/R/lib/R/lib $A/usr/R/lib/R/modules $A/usr/R/lib/R/library/*/libs; do
    rdeps="$rdeps --deploy-deps-only=$d"
done
# (R's own library is found by where R is, at run time: the packer is shown it, and told it is not one to copy.)
LD_LIBRARY_PATH=$A/usr/R/lib/R/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH} \
/opt/tools/linuxdeploy --appdir $A \
    -e $A/usr/bin/jotter -e $A/usr/bin/jotter-pdf $rdeps --exclude-library='libR.so*' \
    -d $A/usr/share/applications/jotter.desktop \
    -i $A/usr/share/icons/hicolor/scalable/apps/jotter.svg \
    --plugin qt --output appimage
mv Jotter*.AppImage /out/Jotter-x86_64.AppImage

# The same thing as a folder to unpack, for where an AppImage will not start
# (no FUSE) or is not wanted: Jotter/AppRun starts it.
tar -C $WORK --transform 's,^AppDir,Jotter,' -czf /out/Jotter-x86_64.tar.gz AppDir
