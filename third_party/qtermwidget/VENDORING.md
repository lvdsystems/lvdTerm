# Vendored QTermWidget core

Source: https://github.com/lxqt/qtermwidget.git
See `../QTERMWIDGET_UPSTREAM.txt` for the exact commit.
License: GPL-2.0-or-later (see `LICENSE` in this directory, and individual
file headers - "version 2, or (at your option) any later version"). This is
one of the reasons lvdterm as a whole is licensed GPL-3.0-or-later rather
than GPL-2.0 - see `../../THIRD_PARTY_LICENSES.md` for the full reasoning
(the short version: GPLv2 is not compatible with the Apache-2.0-licensed
OpenSSL that's also statically linked into lvdterm.exe; GPLv3 fixed that
incompatibility, and this file's "or later" clause is what makes moving to
GPLv3 possible).

## What was vendored

Only the pure terminal-emulation core from `lib/`: `Emulation`,
`Vt102Emulation`, `Screen`, `ScreenWindow`, `History`/`HistorySearch`,
`KeyboardTranslator`, `Filter`/`Hyperlink`, `TerminalCharacterDecoder`,
`TerminalDisplay`, `konsole_wcwidth`, `tools`, `BlockArray`, and the small
data headers (`Character.h`, `CharacterColor.h`, `LineFont.h`,
`DefaultTranslatorText.h`, `ExtendedDefaultTranslator.h`,
`qtermwidget_interface.h`). These files are otherwise unmodified from
upstream except where noted below.

## What was intentionally dropped

- `Pty.cpp/.h`, `kpty*.cpp/.h`, `kprocess.cpp/.h` — POSIX-only local pty/
  process spawning (`openpty`, `forkpty`, `termios`, `ioctl`). Not portable
  to Windows and not needed: every lvdterm transport (SSH/Telnet/Serial) is
  a byte stream, not a local pty. A future local-shell tab would use
  Windows ConPTY, a wholly different API, so this code wouldn't have helped
  there either.
- `Session.cpp/.h` — the Pty-owning glue class. Replaced by
  `src/terminal/TerminalSession` (see that file), which wires
  `Emulation`/`TerminalDisplay` to our `Transport` interface instead of a
  `Pty`. Modeled on the signal/slot wiring in upstream `Session::addView`
  and `qtermwidget.cpp`'s constructor.
- `qtermwidget.cpp/.h` — the public facade widget (owns a `Session`,
  exposes shell-spawning API). Not applicable without a pty. Replaced by
  our own `TerminalView` (see `src/terminal/`).
- `ColorScheme.cpp/.h`, `ColorTables.h`, `SearchBar.cpp/.h/.ui` — theming
  and scrollback-search UI, replaced by lvdterm's own `src/terminal/
  ColorSchemes.cpp` and `TerminalView`'s built-in find bar respectively.
  `TerminalDisplay` has its own built-in `base_color_table` and renders
  fine without a `ColorSchemeManager`.
- `lib/kb-layouts/`, `lib/color-schemes/`, `lib/default.keytab`,
  `lib/translations/` — external data files for extra keyboard layouts,
  color schemes and translations. Not needed yet: `KeyboardTranslator`
  falls back to the compiled-in `DefaultTranslatorText.h` when no
  `default.keytab` is found on disk.

## Patches applied to vendored files

- **`KeyboardTranslator.cpp`** (`KeyboardTranslatorManager::saveTranslator()`):
  dropped its `qDebug() << "... unimplemented"`. The function is an upstream
  no-op stub and lvdterm calls it (via `addTranslator()`) once per built-in
  keyboard profile at startup, so it only added three log lines per launch.
- **`Emulation.cpp`**: removed `#include "Session.h"`. It was a vestigial,
  unused include (the only symbol from `Session.h`'s enum, `NOTIFYACTIVITY`,
  is actually defined in `Emulation.h` itself).
- **`BlockArray.cpp`**: this implements optional disk-swap for scrollback
  history using `mmap()`/`munmap()`/`getpagesize()` — none of which mingw
  provides (no `<sys/mman.h>`). Rewritten to use `lseek`/`read` into a heap
  buffer instead of `mmap`, and a fixed 4096-byte page size instead of
  `getpagesize()`. `lseek`/`read`/`write`/`close`/`dup`/`ftruncate` are all
  provided by mingw-w64's `<io.h>`/`<unistd.h>`, so no other changes were
  needed. Behavior (a temp-file-backed ring buffer of history blocks) is
  unchanged; only the read path no longer memory-maps the file.

- **`TerminalDisplay.cpp`** (`wheelEvent()` no longer sends synthetic
  Up/Down keys): upstream's wheel handling only scrolls the real scrollbar
  when `_scrollBar->maximum() > 0`; 

- **`Emulation.h`/`.cpp`** (`clearScreenAndHistory()`, new method)

- **Text drawing on the cell grid** (`TerminalDisplay.cpp`: `fontChange()`,
  `setVTFont()`, `drawCharacters()`, `drawTextFragment()`, `drawContents()`,
  new `drawGridText()` / `isPlainChar()` / `setLigatures()`). Upstream drew
  runs of text at the font's own advance and measured with integer metrics,
  so text drifted from the cursor and the selection whenever the font did
  not match the cell exactly. Now:
  - metrics are fractional (`QFontMetricsF`); the difference between the
    real advance and the (whole-pixel) cell goes into the font as letter
    spacing, so ordinary text advances by exactly one cell;
  - any character that is not "plain" (from a fallback font, wide, with
    combining marks, or any character of a font that is not fixed pitch)
    is drawn alone in its cell(s): centred if narrower, scaled down if
    wider. `_fixedFont`, `textWidth()` and the `tooWide` path are gone;
  - bold is not used when the bold face is wider than the regular one;
  - ligatures (`liga`/`clig`/`calt`/`dlig`) are off unless
    `setLigatures(true)`;
  - underline / strike-out / overline are drawn as lines over the cells;
  - each row is clipped to its own height;
  - the line spacing is split above and below the text.
  Do not try to place glyphs one by one from `QTextLine::glyphRuns()`: its
  `stringIndexes()` are not reliable enough to tell which cell a glyph
  belongs to (tried; whole groups of glyphs report the same index).
- **Block elements U+2580-259F** are drawn as rectangles
  (`drawBlockChar()`), like the box-drawing range; `Character::isLineChar()`
  and `isLineCharString()` cover U+2500-259F.
- **Characters are `char32_t`** (`Character::character`, `receiveChar()`,
  the token buffer, the decoders' strings, `konsole_wcwidth()`), no longer
  `wchar_t`. On Windows `wchar_t` is 16 bits: a character above U+FFFF was
  stored as two surrogate halves in two cells, and the hash that stands for
  a combining sequence (`RE_EXTENDED_CHAR`) was truncated.
- **`Character::rendition` is 16 bits** (also in `History.h`, `Screen.h`,
  `TerminalCharacterDecoder.h`): `RE_STRIKEOUT`, `RE_CONCEAL` and
  `RE_OVERLINE` are bits 8-10 and were lost in the upstream 8-bit field.
- These files are CRLF in the repository: do not run `sed -i` from Git
  Bash on them (it rewrites them with LF and the diff becomes the whole
  file).

## Written from scratch (not from upstream)

- **`qtermwidget_export.h`**: upstream generates this via CMake's
  `generate_export_header()` for a shared-library build. lvdterm builds
  this core as a static library baked into one executable, so this is just
  `#define QTERMWIDGET_EXPORT` (no dllexport/dllimport boundary needed).
- **`qtermwidget.h`**: upstream's real `qtermwidget.h` is the pty-aware
  facade class we dropped (see above). `TerminalDisplay.h` only needed two
  symbols from it — the `ScrollBarPosition` enum and the
  `KeyboardCursorShape` alias — so this file is a tiny compatibility shim
  providing just those, not a port of the facade.
