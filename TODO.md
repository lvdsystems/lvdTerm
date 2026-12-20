# TODO

Concrete, unclaimed work a contributor could pick up. Not a full roadmap —
see the README for the broader feature picture and what's deliberately
out of scope for now. Open an issue before starting on any of these
(see [CONTRIBUTING.md](CONTRIBUTING.md)) so effort doesn't collide.

## Plan for release 1.2

Done in this order; each phase ends with a Windows build and a Linux
build. The version is bumped to 1.2 only at the very end (phase 5).

### Phase 0 - Toolchain

- **T1. Qt >= 6.7 everywhere.** *Done: CMake requires 6.7; the AppImage
  is built with Qt 6.8.3 (glibc ceiling 2.28, starts on X11). Still to
  try on a real Ubuntu 22.04 desktop.* `find_package(Qt6 6.7 REQUIRED ...)` in
  the root `CMakeLists.txt`, so no `#if QT_VERSION` guards are needed
  (F3 uses `QFont::setFeature()`, new in 6.7). The AppImage build machine
  (WSL Ubuntu 20.04) moves from Qt 6.5.3 to the current 6.8 LTS via
  `aqtinstall`; update `packaging/linux/README.md` and the build script.
  Re-check afterwards: the AppImage's glibc ceiling (`objdump -T`, must
  stay <= 2.31) and that it still starts on the Ubuntu 22.04 target.
  Consequence: a `.deb` can only be built on distros shipping Qt >= 6.7
  (Debian 13, Ubuntu 24.10+).
- **T2. Newer OpenSSL for the Windows build.** *Done: 4.1.1 (libssh2 and
  FreeRDP build against it unchanged; one `const` fix in `VncTls.cpp`).
  Checked at run time: SSH with ed25519/RSA/ECDSA and passphrase-protected
  keys, every key exchange and host key type, AES-GCM/CTR, SFTP, VNC
  TLS/X509 with and without password, RDP over TLS. Not checked: RDP with
  NLA against a Windows host. Saved passwords use DPAPI on Windows, not
  OpenSSL.* Replace the vendored
  3.5.8 static libraries in `third_party/openssl-prebuilt/` with the
  latest stable release, following `BUILDING.md` (update it with the new
  version and anything that changed). If the latest is a new major
  version, first check libssh2 and FreeRDP build against it; otherwise
  stay on the newest release of the current LTS line. Re-test: SSH
  (password, key, ed25519), SFTP, RDP (NLA/TLS), VNC TLS (types 18/19),
  saved-password decryption. Update `THIRD_PARTY_LICENSES.md`.

### Phase 1 - Terminal font fixes (F1-F9)

*Done (F1-F9), checked with the harness on Consolas, Cascadia Code / Mono,
Courier New, Lucida Console, DejaVu Sans Mono and Segoe UI (not fixed
pitch) at 100 / 125 / 150 %. How it was done differs from the notes below
in two points: text is kept on the grid with letter spacing plus per-cell
drawing of the unusual characters (F2, F7), and too-wide glyphs are scaled
down instead of clipped (F4). See `third_party/qtermwidget/VENDORING.md`.
Still to look at in the real app: the Settings page, and fonts with
ligatures other than Cascadia (Fira Code, JetBrains Mono are not installed
here).*

Verified with an offscreen harness that renders the real
`TerminalDisplay` to an image with several fonts (Consolas, Cascadia
Code, Fira Code, JetBrains Mono, a Nerd Font, DejaVu Sans Mono) at 100 /
125 / 150 % scale, before and after.

- **F1. Bold wider than the cell.** In `fontChange()` measure the bold
  face too; if its advance differs from the regular one, don't switch to
  bold (intense colour only).
- **F2. Fractional advance.** Measure with `QFontMetricsF`; when the real
  advance isn't the integer cell width, draw one character per cell
  instead of whole runs, so text can't drift from cursor and selection.
- **F3. Ligatures.** Turn `liga`/`calt`/`clig` off on the terminal font
  (`QFont::setFeature()`), with a Settings option to turn them back on.
- **F4. Fallback glyphs.** Centre narrower fallback glyphs in their cell,
  clip wider ones to it; draw block elements U+2580-259F ourselves, like
  the box-drawing range, so bars and shades have no seams.
- **F5. Characters above U+FFFF on Windows.** `Character::character` is
  a 16-bit `wchar_t` there: widen it to `char32_t` and follow it through
  the emulation (decode, width, extended-char table, selection/copy,
  search). The biggest item of this phase; confirm the bug with the
  harness first.
- **F6. Font overwritten by an unrelated setting.** Split
  `SettingsDialog::applyTerminalAppearance()`: colour scheme, font family
  and size each save only themselves. A saved family that isn't installed
  is shown as such instead of silently replaced.
- **F7. Fonts failing the fixed-pitch test.** With F2 in place, treat
  them through the per-cell path so columns and mouse positions agree;
  keep them out of the font list if they can't be laid out on a grid.
- **F8. Cell height.** Clip each run to its row; take the cell height
  from ascent + descent of the main font and add a "line spacing"
  setting.
- **F9. Hex viewer font.** `HexDumpWidget` (and the SFTP file editor)
  follow the terminal font and react to changes live.

### Phase 2 - Usability

Done (U1-U11). Checked with offscreen harnesses: the split picker, the
shared tree and its filter, import / export, find (count, highlight,
options), scrollback size, title and bell signals, per-connection look,
Disconnect / Reconnect. Still to be tried by hand in the real window: zoom
and keyboard navigation keys, the Settings and Edit Connection rows, the
paste prompt, Full Screen, and the VNC / RDP pane menu (Ctrl+Alt+Del, Actual
Size, the padlock, the remembered VNC password).

Changed from the plan: U5 has no "unlimited, on file" choice - the vendored
file-backed history reads the whole file back for every access since the
Windows port, so the scrollback goes up to 1,000,000 lines in memory instead.

- **U1. Zoom:** Ctrl+wheel, Ctrl+`+` / Ctrl+`-` / Ctrl+0 on the focused
  terminal (changes the global size).
- **U2. Keyboard navigation:** next / previous tab, tab by number, move
  focus to the pane left / right / up / down - as rebindable commands.
- **U3. Tab title and bell:** optionally follow the title the remote
  program sets (unless the tab was renamed by hand); bell = flash the
  tab LED / taskbar, optional sound.
- **U4. Saved connections:** filter box above the tree, "Duplicate",
  import / export to a file (passwords excluded unless asked).
- **U5. Scrollback size** in Settings (default 5000, up to unlimited
  on file).
- **U6. Per-connection look:** optional colour scheme and font size in
  the connection (e.g. red for production).
- **U7. Find:** highlight all matches, match count, case / regex toggles.
- **U8. Paste guard:** confirm before pasting several lines (optional).
- **U9. Pane actions:** Disconnect without closing; Reconnect All.
- **U10. VNC / RDP view:** full screen, send Ctrl+Alt+Del, fit / actual
  size, a lock icon when the VNC session is encrypted, VNC password kept
  for that pane's reconnects.
- **U11. Split pane: choosing the session.** Redesign `SplitPicker`, the
  picker a new pane shows after Split Right / Down. Today it is a flat
  list of "folder/name" labels with no search worth the name. New design:
  - the saved connections as the same folder tree as the Connections
    dock (same icons per type, same order, folders remember whether they
    were open);
  - a search box on top, focused when the picker opens: typing filters
    the tree as you type, matching name, folder, host and user, case
    insensitive, every word typed must match (so "prod db" finds
    "Production/db-01"); matching folders open, the first match is
    selected, Up / Down move through matches without leaving the box,
    Enter connects, Esc cancels;
  - the quick choices kept on top of the tree: "Same as this pane"
    (duplicate), recently used connections, new SSH / Telnet / Serial /
    RDP / VNC / local shell;
  - usable in a small pane (no fixed minimum bigger than the pane).
  The filter logic is shared with U4's filter box of the Connections
  dock.

### Phase 3 - Missing features

- **M1. SSH authentication:** agent (Pageant / OpenSSH agent on Windows,
  ssh-agent on Linux); real keyboard-interactive prompts (2FA codes)
  instead of answering every prompt with the password.
- **M2. SSH jump host / proxy:** connect through another saved SSH
  connection (direct-tcpip), or a SOCKS5 / HTTP proxy.
- **M3. SSH port forwarding:** local, remote and dynamic (SOCKS), per
  connection, with a list of active forwards.
- **M4. Terminal:** clickable URLs (Ctrl+click); send input to all panes
  of a tab; startup commands / macros (see "Macro automation" below).
- **M5. Serial:** DTR / RTS toggles, send BREAK, local echo, line-ending
  choice; X/Y/ZMODEM file transfer.
- **M6. Logging:** file-name pattern with date, time and host; rotation
  by size.
- **M7. SFTP:** transfer queue with progress, cancel and resume; change
  permissions.
- **M8. RDP:** verify the server certificate the same trust-on-first-use
  way as VNC (reuses the VNC prompt); audio and drive redirection (needs
  FreeRDP virtual channels built in - check size and licensing impact
  first).
- **M9. Application:** command line (`lvdterm ssh user@host`, `--profile
  NAME`); Italian translation (Qt Linguist, language choice in Settings);
  "new version available" check (off by default, GitHub releases).
- **M10. Tests:** a `tests/` target run by CTest - VNC handshake against
  a scripted server, VT100 rendering snapshots (the phase 1 harness),
  profile store round-trip, tab order of the dialogs.

Phase 3 is large. If 1.2 has to ship sooner, M2, M3, M8 and the ZMODEM
part of M5 are the ones to move to a later version.

Status for 1.2:

- **Done:** M1, M4 (links, input to all panes), M5 (lines, break, echo,
  line ending), M6, M7 (cancel, waiting count, permissions), M9 (command
  line), M10 (`tests/`: `test_core`, `test_terminal`, `test_picker`).
- **Moved to a later version** (1.3 only has the terminal scrolling fix and the
  SFTP dock's drag-out and multiple downloads, see `CHANGELOG.md`): M2, M3, M8; X/Y/ZMODEM (M5); resuming an interrupted
  SFTP transfer (M7); startup commands / macros (M4, see "Macro
  automation"); Italian translation and the new-version check (M9 - the
  interface strings are `QStringLiteral`s today and have to become `tr()`
  first); of M10, the VNC handshake against a scripted server, VT100
  rendering snapshots and the dialogs' tab order.
- **Checked against real servers / with the tests:** keyboard-interactive
  and key + keyboard-interactive logins, the IPv6 / localhost fix, SFTP
  cancel and permissions (OpenSSH in WSL); links, user input, log names
  and rotation, serial line ending, the command-line parser.
- **Not checked, needs hardware or a hand:** a login through a running SSH
  agent (none on the build machine); a 2FA server asking several
  questions at once; DTR / RTS / Break and local echo on a real serial
  port; Ctrl+click on a link and "Send Input to All Panes" in the real
  window; the Permissions dialog and the Cancel button by hand; opening
  connections from the command line in the real window (the parser and
  `--help` / `--version` are checked).

### Phase 4 - Documentation

README (features, requirements: Qt >= 6.7), CHANGELOG, this file,
`THIRD_PARTY_LICENSES.md`, `packaging/linux/README.md`.

### Phase 5 - Release 1.2

Version 1.2 in `CMakeLists.txt` and `installer/lvdterm.iss`; CHANGELOG
"Unreleased" becomes "1.2"; installer, portable zip, AppImage (and .deb
if wanted); tag.

Done, except the tag (and the commit): `dist/lvdterm-setup-1.2.exe`,
`dist/lvdterm-1.2-portable.zip`, `dist/lvdterm-1.2-x86_64.AppImage`. No .deb
was built.

## Build OpenSSL from source instead of vendoring a prebuilt binary

`third_party/openssl-prebuilt/` currently ships committed `libcrypto.a`/
`libssl.a` binaries (and their public headers) rather than being built by
this project's own CMake, unlike every other vendored dependency
(`third_party/libssh2/`, `third_party/qtermwidget/`). The full recipe
that produced them - including the exact problems hit along the way - is
documented in
[`third_party/openssl-prebuilt/BUILDING.md`](third_party/openssl-prebuilt/BUILDING.md):

- OpenSSL's build system is a Perl `Configure` script + generated
  `Makefile`, not CMake.
- Git for Windows' bundled Perl is missing several CPAN modules
  `Configure` needs, and its `cpan` tool is itself broken on this
  machine - the recipe works around this by vendoring a handful of
  pure-Perl module trees and pointing `PERL5LIB` at them by hand.
- A `PERL=` `make` command-line override is needed instead of the
  `PERL5LIB` environment variable, because Git Bash/MSYS mangles POSIX
  paths in env vars when launching a native (non-MSYS) `mingw32-make.exe`.

**Why this matters**: a prebuilt binary in the repo is exactly the kind
of thing a security-conscious build/review process flags - nobody
downstream can verify what actually went into it just by reading this
repo's own build scripts, and the multi-step Perl workaround being
undocumented-in-CMake means it only exists in one person's head (now
written down, but not automated).

**The actual task**: turn that manual recipe into a CMake step that runs
automatically as part of configuring/building lvdterm - most likely
`ExternalProject_Add` invoking `Configure`/`make` with the same flags,
gated behind whatever Perl-availability checks are needed, replacing the
committed binaries with a real build. Bonus points for finding a way to
avoid the Perl-module vendoring workaround entirely (a newer/different
Perl on the build machine, or an alternate build path OpenSSL supports)
rather than reproducing it as-is in CMake.

## Linux packaging ✅ .deb and AppImage both done

lvdterm now builds and runs on Linux from source (`linux`/`linux-release`
CMake presets - see the README's "Building from source" section).

**`.deb` - done**: `CMakeLists.txt` wires up CPack's Debian generator
(gated `if(NOT WIN32)` - Windows packaging still goes entirely through
`windeployqt`/`installer/lvdterm.iss`, untouched). `cmake --build
--preset linux-release && cpack` (run from inside `build/linux-release/`)
produces `lvdterm-<version>-Linux.deb`, installing to `/usr/bin/lvdterm`
+ the `.desktop`/icon from `packaging/linux/` via proper `install()`
rules (new - there were none before this). Runtime dependencies
(`libqt6core6t64`, `libssl3t64`, `libsecret-1-0`, etc.) are auto-detected
from the actual built binary via `dpkg-shlibdeps`
(`CPACK_DEBIAN_PACKAGE_SHLIBDEPS`) rather than hand-listed - deliberately,
since distros rename these across releases (Debian trixie's own
time64-transition renames being a real, caught-in-testing example of
exactly why hardcoding would silently go stale). `libssh2`/`qtermwidget`
(statically linked, nothing of their own to ship) are excluded from the
install set via `add_subdirectory(... EXCLUDE_FROM_ALL)` - without it,
libssh2's own stale `install()` rules (referencing a `NEWS` file this
vendored copy doesn't have) broke packaging outright.

Verified end-to-end in a real environment (not just "it configures"):
built, packaged, `dpkg -i`'d, launched the actually-installed
`/usr/bin/lvdterm` (not just the build-tree binary), confirmed the
`.desktop`/icon landed in the right XDG locations, then `dpkg -r`'d and
confirmed a fully clean removal. One real snag found along the way:
building/packaging from a Windows-mounted drive under WSL (DrvFs, no
`metadata` mount option) silently reports every file as `777` - `cmake
--install`'s `PERMISSIONS` arguments are now explicit for exactly this
reason, but the actual package has to be *built* from a native Linux
filesystem to get correct permissions at all (DrvFs can't store real
Unix permission bits no matter what CMake asks for) - worth remembering
if this gets wired into CI on a Windows runner someday, though a normal
Linux CI runner/dev machine never hits this.

**AppImage - done**: bundles the binary + its Qt/OpenSSL/libsecret/glib
runtime deps into a single, distro-agnostic, no-install-needed file, the
closest Linux equivalent to the Windows portable zip
(`installer/build-portable.bat`) - unlike the `.deb`, which needs the
distro's own matching packages already present. Built with `linuxdeploy`
+ `linuxdeploy-plugin-qt` (downloaded tools, not vendored - no CMake
integration for this one, it's a separate manual step for now):

```sh
cmake --install build/linux-release --prefix AppDir/usr
QMAKE=/usr/bin/qmake6 APPIMAGE_EXTRACT_AND_RUN=1 linuxdeploy-x86_64.AppImage \
  --appdir AppDir --plugin qt --output appimage
```

(`APPIMAGE_EXTRACT_AND_RUN=1` rather than the `--appimage-extract-and-run`
CLI flag - linuxdeploy invokes the Qt plugin as its own subprocess
AppImage, and only the env var reaches that child process too; WSL has
no FUSE by default, which either form works around.)

Verified two ways, not just "it built": (1) confirmed the running
process actually loads its libraries from the AppImage's own extracted
`usr/lib/`, not the system's copies (checked `/proc/<pid>/maps`) - this
machine already has every runtime dependency installed system-wide, so a
successful launch alone wouldn't have proven real self-containment, only
this did; (2) a live SSH connection test (see below) exercised the exact
same binary inside the AppImage.

Reuses the existing `packaging/linux/lvdterm.desktop` +
`src/resources/icons/app_icon.svg` rather than duplicating them.

**A real compatibility bug found by actually testing on a second
machine, not just the build machine**: the first AppImage (built on
Debian trixie, a rolling/bleeding-edge distro) failed to even start
elsewhere - `GLIBC_2.38' not found`, `GLIBCXX_3.4.32' not found` - on a
real Ubuntu 22.04 target (glibc 2.35). glibc symbol versioning is
forward-only, so a bundled Qt/OpenSSL/glib doesn't help if the *build
machine's own* glibc/libstdc++ ceiling is higher than the target's -
and a brand-new distro is exactly the wrong choice of build machine for
something meant to run broadly. Rebuilt instead on Ubuntu 20.04 LTS
(glibc 2.31, GCC 9) using Qt's own official prebuilt binaries via
`aqtinstall` (`pip install aqtinstall && aqt install-qt linux desktop
6.5.3 gcc_64 -m qtserialport`) rather than that distro's packages, since
Ubuntu 20.04 predates Qt6 in its own repos entirely - and Qt's official
Linux builds are themselves built against an old RHEL baseline
specifically for broad compatibility (`libQt6Core.so.6` needs glibc
2.28 at most, lower than Ubuntu 20.04's *own* 2.31). Checked what was
actually produced rather than assuming
(`objdump -T dist/lvdterm | grep -oE 'GLIBC(XX)?_[0-9.]+|CXXABI_[0-9.]+'
| sort -V`): max requirement `GLIBC_2.25`/`GLIBCXX_3.4.22`/
`CXXABI_1.3.9`, comfortably below the failing target's 2.35. Full recipe
in [`packaging/linux/README.md`](packaging/linux/README.md).

Re-verified on the actual host that originally failed (not just
reasoned about it): copied the rebuilt AppImage over, ran it there - no
glibc errors at all this time, and it launched fully against that
machine's own real local X display (not a mock/headless check),
reaching the same successful-startup log output seen on every other
platform this project runs on.

**A real end-to-end functional test, not just a launch check**: built a
small standalone program linking this project's actual `SshTransport`/
libssh2 code (the same classes the real app uses, not a mock) and used
it to connect to a real SSH server with password auth - genuinely
connected, correctly showed and auto-accepted the known-hosts prompt for
a never-before-seen host (the real first-connection path, not special-
cased around), received the real shell banner, sent a command, and got
the exact expected output back. Confirms the Linux build's SSH stack
isn't just compiling - it works against a real remote host.

## Macro automation

Noted directly as a gap versus Tera Term (its own scripting language,
TTL) - lvdterm has neither
today. Rough shape, open for a contributor to actually design:

- Record and replay a sequence of keystrokes/commands sent to a pane
  (the simplest version), and/or
- Run a predefined command sequence automatically once a connection
  reaches `Connected` (useful for e.g. `sudo -i`, `cd` into a working
  directory, or setting up a remote tmux/screen session every time).

Whatever shape this takes, it should compose with panes the same way
everything else does - `TerminalSession`/`TerminalView` are the layer
that already owns writing bytes to a `Transport`, so a macro is really
"another source of bytes to send," not a new architectural layer.
