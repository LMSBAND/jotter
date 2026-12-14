# What Jotter is shipped with

Jotter's own source is under the licence in `LICENSE`. What is listed here is
the work of others: it stays under its own licences, which `LICENSE` does not
change. The texts of the GNU licences named below are in `licenses/`.

## Linked by Jotter

| | version shipped | licence |
| --- | --- | --- |
| [Qt](https://www.qt.io) (Core, Gui, Widgets, Svg, Network, DBus, the platform plugins) | 5.15.3 (Linux), 5.15.2 (Windows), 5.15.19 (Mac) | LGPL-3.0 (`licenses/LGPL-3.0.txt`, with `licenses/GPL-3.0.txt`, which it builds on) |
| [KSyntaxHighlighting](https://invent.kde.org/frameworks/syntax-highlighting) | 5.92, 5.116 (Mac) | MIT; the syntax definitions inside it are under their own licences, mostly MIT and LGPL |
| [Hunspell](https://hunspell.github.io) | 1.7.0, 1.7.6 (Mac) | LGPL-2.1, GPL-2.0 or MPL-1.1, at your choice (`licenses/LGPL-2.1.txt`) |
| [MD4C](https://github.com/mity/md4c) | 0.4.8 | MIT |

Qt, KSyntaxHighlighting and Hunspell are separate files beside the program
(`.so` in the AppImage and the tarball, `.dll` on Windows, in
`Contents/Frameworks` of the Mac's `Jotter.app`), not part of it. You
may put builds of your own in their place: unpack the AppImage with
`--appimage-extract` (or use the tarball, the installed folder on Windows, or
the app's folder on a Mac) and replace the files. Everything Jotter is built and packed with is in
`packaging/`, so the whole of it can be built again from source.

Where their source is:

- Linux: they are Ubuntu 22.04's packages, unchanged. `apt source
  qtbase-opensource-src` (and `qtsvg-opensource-src`, `qtwayland-opensource-src`,
  `ksyntax-highlighting`, `hunspell`, `md4c`) on Ubuntu 22.04, or
  https://packages.ubuntu.com/jammy/.
- Windows: Qt 5.15.2 as the Qt Project built it with MinGW; its source is at
  https://download.qt.io/archive/qt/5.15/5.15.2/. The other three are built
  from Ubuntu 22.04's sources by `packaging/windows/Dockerfile`.
- Mac: Qt and Hunspell as [Homebrew](https://brew.sh) builds them (`brew fetch
  --build-from-source qt@5 hunspell` gives their source), with the other
  libraries of Homebrew's that Qt uses there (glib, PCRE2, FreeType, the
  picture formats and so on), each under its own licence. KSyntaxHighlighting
  5.116 and MD4C 0.4.8 are built from their own source by `packaging/macos.sh`.

## Built into the program

| | licence |
| --- | --- |
| Icons from KDE's [Breeze](https://invent.kde.org/frameworks/breeze-icons) theme (`data/icons/`), used where the desktop's theme lacks one | LGPL-3.0-or-later |
| The thesaurus (`data/words/thesaurus.txt`), from LibreOffice's English thesaurus, which is [WordNet](https://wordnet.princeton.edu)'s | WordNet's licence (`licenses/WordNet.txt`) |
| The rhyming dictionary (`data/words/rhymes.txt`), from [the CMU Pronouncing Dictionary](https://github.com/cmusphinx/cmudict) | BSD-2-Clause (`licenses/CMUdict.txt`) |
| The text faces (`data/fonts/`): Anton (for memes), Atkinson Hyperlegible Next, Computer Modern Unicode, Comic Relief, Courier Prime, EB Garamond, Roboto, Source Serif 4 | SIL Open Font License 1.1; each face's licence is in its folder, and is installed with Jotter |

They are files in this source tree, under their own licences there, and the
program can be built again with others in their place.

## Shipped beside it, as programs and data of their own

| | version shipped | licence |
| --- | --- | --- |
| [Python](https://www.python.org), from [python-build-standalone](https://github.com/astral-sh/python-build-standalone) | 3.12 | PSF-2.0 |
| [NumPy](https://numpy.org) | 2.x | BSD-3-Clause |
| [Matplotlib](https://matplotlib.org) | 3.x | the Matplotlib licence (PSF-based) |
| What those two need: contourpy, cycler, fonttools, kiwisolver, packaging, Pillow, pyparsing, python-dateutil, tzdata | | BSD, MIT, Apache-2.0 and HPND; each has its licence in its `.dist-info` folder inside the Python |
| [pip](https://pip.pypa.io), so that libraries can be installed from a cell | as python-build-standalone has it | MIT |
| [R](https://www.r-project.org) and the packages it comes with (base and recommended), as built by [Posit](https://github.com/rstudio/r-builds) (Linux) and by [CRAN](https://cran.r-project.org) (Windows, Mac); on Linux also the libraries it is linked against, as Ubuntu 22.04 has them | 4.6 | GPL-2.0 or GPL-3.0 (`licenses/GPL-2.0.txt`, `licenses/GPL-3.0.txt`); R's own `COPYING` and each package's licence are in its folder. Its source is at cran.r-project.org/src/base |
| The English dictionary (`en_US.aff`, `en_US.dic`), from [SCOWL](http://wordlist.aspell.net) | 2020.12.07 | the SCOWL licences (BSD- and MIT-like) |

## The PDF helper (Linux)

`jotter-pdf` (`src/pdfhelper.cpp`) is a separate program under the MIT licence.
It prints a page to PDF with Qt WebEngine 5.15.9 (LGPL-3.0), which holds
Chromium (BSD-3-Clause and the licences of its parts) and uses FFmpeg 4.4.2 as
Ubuntu builds it, with x264, x265 and Xvid: that build of FFmpeg is under
GPL-2.0-or-later (`licenses/GPL-2.0.txt`). Source: `apt source
qtwebengine-opensource-src ffmpeg x264 x265 xvidcore` on Ubuntu 22.04. The
Windows installer and the Mac app have no PDF helper and none of these.

## The rest of the AppImage

The AppImage and the tarball also carry the shared libraries the above depend
on (glib, cairo, pango, ICU, OpenSSL, the X11 and Wayland client libraries, the
codecs FFmpeg uses and so on), as Ubuntu 22.04 ships them and each under its
own licence: `apt source <package>` there gives the source and the licence of
any of them.

## The Windows installer

It also carries the MinGW-w64 runtime: `libgcc` and `libstdc++` (GPL-3.0 with
the GCC Runtime Library Exception, which lets them go with a program under any
licence) and `libwinpthread` (MIT and BSD). The installer is made with
[NSIS](https://nsis.sourceforge.io) (zlib licence).
