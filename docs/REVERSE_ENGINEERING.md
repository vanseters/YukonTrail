# Reverse-engineering notes: The Yukon Trail (MECC, 1994)

These notes describe the original CD release and how the port reproduces the environment the game expects. Offsets
and sizes refer to the Windows/Macintosh hybrid CD (`YUKONCD.ISO`, ISO 9660 volume `YUKONCD`).

## The disc

The CD is a hybrid: an ISO 9660 file system for Windows and DOS, and an HFS partition (starting at 512-byte block 241)
holding the Macintosh version. The Windows side:

| File | Purpose |
|---|---|
| `YUKON.EXE` | the game (16-bit Windows NE executable, 404,272 bytes) |
| `YUKONRES` | the resource archive: pictures, sounds, music, conversations, maps (87,911,322 bytes) |
| `YUF_____.TTF` / `.FOT` | the *Yukon Font* TrueType font, installed into Windows by Setup |
| `YUKHELP.HLP` | WinHelp 3.1 help file |
| `YUKON.ICO`, `PRODUCT.PF` | program icon; product file read at start-up |
| `SETUP.EXE`, `YUKONCD.INF` | installer and its script (writes `YUKON.INI`, see below) |
| `DOSDEMO`, `WINDEMO`, `READINGS`, `*.BAT` | demos, classroom readings and DOS menu, not used by the game |

There are no CD-audio tracks; all music is digitized audio in `YUKONRES`. The game does not read anything from the
CD once installed: it opens `YUKONRES` relative to its working directory.

### YUKON.INI

`YUKONCD.INF` writes these defaults into `WINDOWS\YUKON.INI`; the port writes the same on first launch:

```ini
[Game Configuration]
Allow music=1
Allow sound=1
Allow voice=1
Game Dir=C:\MECC\YUKON

[High Score List]
Entries=5
Name0=The Berrys      Score0=140000
Name1=T.S. Lippy      Score1=65000
Name2=Timothy Bell    Score2=31000
Name3=William Kulju   Score3=17000
Name4=Albert Fox      Score4=5100
```

The game itself adds `Password=MECC`, `Clue=Creator of Yukon Trail`, `Allow wagering`, `Allow card game`,
`Metric units` and `Date0..4` the first time it runs. `Game Dir` is written by Setup but never read by the game.

## YUKON.EXE

* NE executable, expected Windows version 3.10, 13 segments, built with Microsoft C/C++.
  Code uses 386 instructions (32-bit registers and addressing in 16-bit segments) and x87 floating point through
  the `WIN87EM` emulator interface (`INT 34h`–`3Dh` fix-ups).
* Imports 187 functions: USER 87, GDI 48, KERNEL 39, MMSYSTEM 10, COMMDLG 2 (`GetOpenFileName`,
  `GetSaveFileName`), WIN87EM 1 (`__fpMath`).
* Resources: the menu (File, Edit, Game, Management, Help), dialogs (name entry, reading speed, time out, high scores,
  management password, preferences), cursors, the icon, accelerators, and the 256-colour palette as a RIFF `PAL `
  file in resource type 2000.
* Requires a 256-colour display: the game realizes its own palette and draws its 8-bit images with
  `StretchDIBits`/`BitBlt`, so the screen must behave like a Windows 3.1 palette device, with the 20 static system
  colours at indices 0–9 and 246–255.
* Sound: `waveOut` opened as 22,050 Hz, 8-bit, mono PCM with `CALLBACK_WINDOW`; the game queues buffers and
  `MM_WOM_DONE` messages drive the stream.
* `KERNEL` constants that matter: `__AHINCR` = 8 and `__WINFLAGS` = `WF_PMODE | WF_ENHANCED | WF_CPU386 | WF_80x87`
  (0x0425).

## YUKONRES

A big-endian archive (the format comes from the Macintosh tools MECC used).

```
0x00  ...       header
0x54  u16       number of resource types
0x56  u16       number of entries
0x58  8 bytes   per type: 4-character code, two 16-bit fields
...   14 bytes  per entry: 4-character code, u16 id, u32 size, u32 file offset
```

`tools/yres.py` lists it. The 2,522 entries (the content column is a best guess from the class names in the Mac
build, except where noted):

| Type | Count | Probable content |
|---|---|---|
| `PSND` | 871 | digitized sound: music, speech and effects (72 MB; confirmed) |
| `TREE` | 510 | conversation trees (who says what, player responses, actions) |
| `CBMP` | 331 | compressed bitmaps: scenes, faces, sprites, maps (confirmed, see below) |
| `ACEL` | 173 | sprite animation steps |
| `ASEQ` | 159 | animation sequences |
| `SPRT` | 140 | sprite placement for scenes |
| `CONV` | 137 | conversation index per character |
| `CMIN` | 40 | |
| `SCRP` | 34 | scene scripts |
| `HSPT` | 31 | clickable hot spots per scene |
| `SCNE` | 30 | scene definitions |
| `SNDQ` | 21 | sound cue lists |
| `RLEA` | 18 | run-length encoded animations |
| `CSTR` | 15 | string tables |
| `BLCK`, `WRLD`, `FMAP`, `SMAP`, `FNTL` | 2 each | rafting world and block maps, map data, font lists |
| `CLMN`, `VERS` | 1 each | |

The port never needs to decode any of these: the original game code does. The formats were identified to understand
what the game was doing while debugging the runtime.

### CBMP images

MECC's "CUpk" codec. Header (little-endian in the PC build): `u16` header size, flags byte at offset 3 (bit 0: a
symbol table follows the header), `u32` uncompressed size at offset 8. The image is split into 8×8 tiles stored
**top to bottom, then left to right**. Each tile starts with a 2-bit mode:

* `0`, `1`: 64 pixel symbols coded with one of two variable-length codes, each parameterized by two 3-bit widths;
  with a symbol table, a 2-bit selector picks the full palette, a delta-coded subset, or a run-coded subset;
* `2`: a 24-bit bit offset of an earlier tile to repeat;
* `3`: a solid tile of one colour, optionally repeated for the next *n* tiles (16-bit count).

The decoder was recovered from the Macintosh build (`CCbmp::Unpack` in 68k CODE resource 12); `tools/cbmp.py` is a
reference implementation.

## The Macintosh build

The HFS partition holds the Mac version of the same game. Its 68k `CODE` resources still contain MacsBug symbol
names: 1,334 function names in Cfront-mangled form, such as `ShowShells__13CConversationFii` or
`TravelTrail__11CRaftTravelFv`. The class structure is the same on both platforms (`CModuleManager`, `CScene`,
`CTravel`/`CFootTravel`/`CRaftTravel`/`CShipTravel`, `CConversation`, `CCardGame`, `CShellGame`, `CArcade`,
`CRafting`, `CMgmtOptions`, `CMECCLib` for `YUKONRES` access, `CCbmp`, `CSndUpkStrm` …). Matching the Windows code's
behaviour to these names made it practical to tell which game subsystem was calling which Windows function.

## The runtime

The port is a Windows 3.1 environment with exactly the surface this game uses.

### CPU and memory

* An interpreter for the 386 instruction set in 16-bit protected mode (with 32-bit operand/address prefixes) and an
  x87 FPU. Segments are selectors in a local descriptor table; `GlobalAlloc` hands out selector-tiled blocks so that
  `__AHINCR` huge-pointer arithmetic works.
* The NE loader applies relocations (internal references, imported ordinals and names; `OSFIXUP` records for the
  emulated FPU are left alone so the `INT 34h`–`3Dh` instructions remain and are executed as FPU opcodes), builds the
  PSP and environment, and sets up the registers like `KERNEL`'s loader does.
* Calls into Windows land on per-module thunk segments: the offset of the far call is the function's index, which
  traps into a native C++ handler. Each handler pops the Pascal-convention arguments (argument byte counts checked
  against Wine's `.spec` files: a wrong count silently corrupts the stack). Callbacks from Windows into the game
  (window procedures, dialog procedures, timer and waveOut callbacks) run nested in the interpreter.

### USER

* Window tree with Windows 3.1 rules: new child windows go to the **bottom** of the z-order; siblings only clip each
  other with `WS_CLIPSIBLINGS`; a parent's repaint invalidates the children it overlaps; group boxes are transparent
  (neither painted inside nor hit-tested).
* `GetMessage`/`PeekMessage` honour the `wMsgFilterMin`/`Max` range. The game's quit loop depends on this: it peeks
  for a specific message range and would otherwise loop forever.
* Win3.1 non-client drawing, menus (menu bar, popup class `#32768`, keyboard navigation), scroll bars, timers and
  cursors from the executable's resources.
* Built-in controls: `BUTTON` (push, check, radio, group), `STATIC`, `EDIT` (single and multi-line, selection),
  `LISTBOX`, and the dialog manager (dialog templates with `DS_SETFONT`, dialog base units 6×13 for 8-point
  MS Sans Serif, `IsDialogMessage` tab order and default button). Focus after `WM_INITDIALOG` follows Windows exactly
  (e.g. the management password dialog focuses the *Enable* button because its dialog procedure returns TRUE).
* `WinHelp`: a reader for WinHelp 3.1 files (internal B+-tree file system, `|SYSTEM`, `|TOPIC` blocks followed through
  the TOPICLINK `NextBlock` chain, `|CONTEXT` and `|TTLBTREE`; pictures from embedded DIBs and metafiles) and a small
  viewer window with Contents/Back/Close and hyperlinks.

### GDI

* An 8-bit screen with a system palette: 20 static colours plus 236 entries the game realizes. Logical palettes,
  `SelectPalette`/`RealizePalette`, and the colour cycling of the MECC logo.
* Regions as sorted rectangle lists, clipping (visible region × clip region), `BitBlt`/`StretchBlt`/`StretchDIBits`
  (bottom-up DIBs) with the raster operations the game uses, monochrome ↔ colour conversion, `PatBlt`, lines,
  rectangles, `ScrollDC`, `InvertRect`.
* Text with FreeType in monochrome (no anti-aliasing, like Windows 3.1): the game's own *Yukon Font* from the CD, and
  open-licensed look-alikes for MS Sans Serif and Times New Roman, with Windows-style synthetic bold and italic.

### KERNEL / DOS

File access goes through `INT 21h` and `_lopen`/`_lread`/`OpenFile` to a virtual `C:` drive (`C:\MECC\YUKON` for the
game, `C:\WINDOWS` for `YUKON.INI` and `WIN.INI`), mapped case-insensitively to the port's data folder. Private
profile (INI) functions, resources (`FindResource`/`LoadResource`/`LockResource`), global/local heaps, and
`GetTickCount`/`timeGetTime`.

### Presentation

The game's main window is shown without the Windows desktop: the SDL window shows the main window's menu bar and
client area (602×421), extended to cover any popup that leaves it (dialogs, the help viewer), scaled with
nearest-neighbour filtering. The caption text becomes the SDL window title.

## Testing

`--headless --script` drives the game without a window: clicks, keys, menu commands (`menu "File/Save Game"`),
window-tree dumps (`tree`) and screenshots (`shot`). Verified so far: start-up, MECC logo and intro, name entry,
Seattle (wharf, downtown, outfitter, ticket office), conversations with speech balloons and faces, the journal,
all menus and dialogs, saving and loading, music and speech, and the help viewer.
