# The Yukon Trail: native port

**The Yukon Trail** (MECC, 1994) for modern **macOS (Apple Silicon)** and **Windows 10/11**, built by
reverse-engineering the original 16-bit Windows 3.1 release.

![The Seattle wharf in The Yukon Trail, running in the port](docs/screenshot.jpg)

*The Seattle wharf, running in the port. Game artwork © 1994 MECC.*

**You need your own CD.** Apart from the screenshot above, nothing from the game is included in this repository or
in the downloads. On first launch the app asks for an image of your disc (`YUKONCD.ISO`, or a `.cue`/`.bin` pair)
and copies the game files out of it.

## Play it

### What you need

* A Mac with Apple Silicon (M1 or newer) running macOS 11 Big Sur or later, **or** a 64-bit Windows 10/11 PC.
* Your copy of the original *The Yukon Trail* CD as a disc image: **`YUKONCD.ISO`** (a `.cue` + `.bin` rip works too).

### Download and install

Get the latest version from the **[download page](https://github.com/vanseters/YukonTrail/releases/latest)**:

**Mac**
1. Download **YukonTrail-Mac.dmg** and open it.
2. Drag **The Yukon Trail** onto the **Applications** folder, then open it from Applications.
3. The first time, macOS says it can't verify the app. Click **Done**, open **System Settings → Privacy & Security**,
   scroll down and click **Open Anyway** (enter your Mac password if asked). You only need to do this once.

**Windows**
1. Download **YukonTrail-Windows.exe**. If your browser warns about it, choose **Keep**.
   Put it anywhere you like (e.g. the Desktop). There is nothing to install.
2. Double-click it. If a blue *"Windows protected your PC"* box appears, click **More info → Run anyway**.
   You only need to do this once.

These warnings appear because the builds aren't signed with a paid Apple or Microsoft developer certificate,
not because anything is wrong with them.

### First launch: import your CD

The game asks for your disc image once. Click **Choose CD image…** and select **`YUKONCD.ISO`** (or the `.cue` file).
You can also drag the file onto the window. The game copies the files it needs (about 90 MB) and starts.

After that the disc image is no longer needed. Updating to a new version keeps your imported data, settings, high
scores and saved games.

The app has no artwork of its own. Once the files are imported, it uses the game's pick-and-shovel icon from your
disc for its window, the Dock and the taskbar. On the Mac it also gives **The Yukon Trail.app** that icon in Finder.

## Playing

Everything works as on a 1994 PC: the mouse does almost everything, and the **File**, **Edit**, **Game**,
**Management** and **Help** menus (with their keyboard shortcuts, such as Ctrl+S to save) are the originals.
A few things worth knowing:

* **Window size:** the game is drawn at 2× (or 1× on small screens) with sharp pixels. Resize the window freely,
  or press **F11** / **Alt+Enter** for fullscreen (on a Mac also **⌘ Ctrl F**). **⌘ Q** quits on a Mac.
* **Saved games** (*File → Save Game*) and exported journals (*File → Save Journal…*) go into the game's own folder
  (below), like on the original.
* **Management** menu (settings for teachers and parents, such as turning off wagering or the card game):
  *Enable Management…* asks for a password. The default is `MECC`.
* **Help → Help Contents** opens the original help file in a built-in viewer.

### Where your data lives

The imported game files, settings (`C/WINDOWS/YUKON.INI`, which includes the high scores), saved games
(`C/MECC/YUKON/*.GAM`) and a log file (`yukon.log`) are kept in:

* Mac: `~/Library/Application Support/MECC/The Yukon Trail/` (in Finder: **Go → Go to Folder…** and paste the path)
* Windows: `%APPDATA%\MECC\The Yukon Trail\` (paste into the File Explorer address bar)

## Troubleshooting

* **Mac: "The Yukon Trail is damaged and can't be opened."** macOS says this about some downloaded apps that aren't
  signed with a paid certificate. Open **Terminal** and run `xattr -cr "/Applications/The Yukon Trail.app"`,
  then open the app again.
* **"Could not import the CD image."** Make sure you chose the image of *The Yukon Trail* CD. For a `.cue`/`.bin` rip,
  keep both files in the same folder.
* **Start over / re-import the CD:** quit the game and delete the folder above (back up your `.GAM` files first if
  you want to keep them), then launch the game again.
* **Other problems:** [report it here](https://github.com/vanseters/YukonTrail/issues/new/choose). The form asks for
  `yukon.log` from the folder above. Please don't attach game files, disc images or saved games.

## How it works

The Yukon Trail is a 16-bit Windows 3.1 program (`YUKON.EXE`, 386 code built with Microsoft C/C++) that draws an
8-bit palettized screen, plays digitized music and speech through `waveOut`, and keeps all its pictures, sounds and
conversations in one 88 MB archive (`YUKONRES`).

Instead of a line-by-line rewrite of the game's logic, this port runs the **game's own code from your CD** inside a
small, purpose-built 16-bit Windows: an x86 interpreter plus native reimplementations of the parts of Windows 3.1 the
game uses (KERNEL, USER, GDI, MMSYSTEM, COMMDLG, WinHelp and the WIN87EM floating-point library), drawn with SDL2.
That makes every scene, conversation, minigame and rule exactly as MECC wrote them, including the bugs.

The parts of Windows were rebuilt from the game's actual behaviour, checked against Windows 3.1 conventions
(window z-order and clipping, dialog units, palette realization, menu and dialog keyboard handling, the help file
format). The Mac release on the same CD, whose code still contains 1,300+ function names, helped identify what the
Windows code is doing. Details are in [docs/REVERSE_ENGINEERING.md](docs/REVERSE_ENGINEERING.md).

### What's different from the original

* The game runs in its own window (menu bar + 602×421 play area) instead of a 640×480 Windows desktop, so there is no
  Program Manager behind it. The window caption is shown as the title of the app window.
* Dialogs, menus and the help viewer use open-licensed look-alike fonts for MS Sans Serif / Times New Roman; the
  game's own *Yukon* font comes from your CD.
* The *Open*/*Save* dialogs only show the game folder (where the original installer put saved games anyway).
* The CD audio tracks are not used, as in the original: all music comes from `YUKONRES`.

## Building from source

You need CMake 3.20 or newer and a C++17 compiler. SDL2 and FreeType are downloaded and built automatically.

```sh
# macOS (Apple Silicon): needs the Xcode command line tools (xcode-select --install)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build -j
open build/YukonTrail.app

# Windows: Visual Studio 2022 (Desktop development with C++) or the VS Build Tools
cmake -S . -B build -A x64
cmake --build build --config Release
build\Release\YukonTrail.exe

# Linux: needs the SDL2 build dependencies (see .github/workflows/build.yml)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/YukonTrail
```

Command-line options:

| Option | Meaning |
|---|---|
| `--import <YUKONCD.ISO or .cue>` | import a disc image (a bare `.iso`/`.cue` path works too, e.g. drag onto the app) |
| `--data <folder>` | keep the imported game, settings and saves in this folder instead of the default |
| `--scale <n>` | initial window scale |

For testing and bug reports: `--headless` (no window or sound), `--script <file>` (scripted input, one
`<milliseconds> <command>` per line: `click x y`, `rclick x y`, `move x y`, `key <vk>`, `type <text>`,
`menu File/Save Game`, `shot file.ppm`, `tree`, `quit`), `--max-ms <ms>`, `--timescale <x>` (run the clock faster),
`--trace` and `--trace-api <Name,Name,…>` (log Windows calls to `yukon.log`).

Every push is built for macOS, Windows and Linux by GitHub Actions (`.github/workflows/build.yml`). To publish a
release, raise the version in `CMakeLists.txt` and add a section for it to `CHANGELOG.md` in the same push: the build
then creates release `vX.Y.Z` with the Mac and Windows downloads. Pushes that only change documentation aren't built.

### Repository layout

```
src/        the 16-bit Windows runtime and platform layer (C++17, SDL2, FreeType)
  cpu.*       386 + x87 interpreter          ne.cpp      NE executable loader
  kernel.cpp  KERNEL, DOS calls, WIN87EM     user.cpp    windows, messages, input
  gdi.cpp     drawing, palettes, regions     font.cpp    TrueType text
  menu.cpp    menus                          controls.cpp, dialog.cpp  dialogs, COMMDLG
  mmsystem.cpp waveOut sound                 winhelp.cpp help files and viewer
  importer.cpp, welcome.cpp  CD import and first-run screen
  gameicon.cpp  the game's icon from your disc   platform*.cpp/.mm  file picker, Finder icon
res/        Windows resources (version from CMakeLists.txt), macOS Info.plist
fonts/      open-licensed UI fonts (SIL OFL 1.1, see fonts/LICENSE-OFL.txt)
tools/      yres.py (YUKONRES archive lister), cbmp.py (reference image decoder)
docs/       REVERSE_ENGINEERING.md, screenshot.jpg
```

## License and legal

The source code in this repository is licensed under the **GNU General Public License v3.0** (see [LICENSE](LICENSE)).
SDL2 is used under the zlib license and FreeType under the FreeType License. The fonts in `fonts/` are
renamed subsets of the Liberation fonts, under the SIL Open Font License 1.1.

This is an unofficial fan project. It is not affiliated with or endorsed by MECC, The Learning Company, or any current
rights holder. *The Yukon Trail* is a trademark of its respective owner. Apart from the screenshot in `docs/`, the
repository and downloads contain no original game material; you need your own copy of the game to play.
