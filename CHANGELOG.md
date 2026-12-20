# Changelog

## 1.3

### New Features
- SFTP dock: the download dialogs open in the folder used for the last
  download (the Downloads folder the first time), also after a restart.
- **SFTP dock, dragging files out**: on Windows any files and folders
  (up to 50,000 at a time), of any size, can be dragged to Explorer or the desktop. The drag
  starts at once: nothing is downloaded first, Windows fetches the files after
  the drop, with its own progress window, while lvdterm stays usable. The
  pointer shows what is being dragged (icon and name, or how many items).
  Programs that only accept files already on disk refuse the drop. On Linux
  several files can be dragged, up to 5 MB in all.
- **SFTP dock, Download** takes several selected files and folders: one folder
  to put them in, and one question if some are already there (Replace, Skip
  or Cancel). Right-clicking one of the selected rows keeps the selection.

### Bugfix
- Scrolling up in a terminal: the last character of a line could be drawn far
  to the right of its place (since 1.2), and text could stay visible where the
  lines scrolled to are empty.
- SFTP downloads of folders: a name Windows can't store (with `:` or `?`, say)
  no longer stops the download - such characters become `_` - and a name with
  `\` in it can't end up outside the chosen folder. On Windows, two names
  that differ only in upper and lower case no longer overwrite each other.

## 1.2

### New Features
- **Font ligatures** setting (Settings > General): programming ligatures such
  as `->` or `!=` drawn as one symbol by fonts like Cascadia Code or Fira Code
  are now off by default, and can be turned on.
- **Line spacing** setting: extra space between the terminal's rows.
- **Split pane picker** redesigned: the pane that asks what to open after Split
  Right / Down now shows the saved connections as the same folder tree as the
  Saved Connections dock, with a search box that has the keyboard from the
  start. Typing filters by name, folder, host, user or type (every word must
  match, so `prod db` finds `Production/db-01`); Up / Down move through the
  matches, Enter connects, Esc cancels. On top: the same connection as the pane
  being split, a local shell or a new SSH, Telnet, Serial, VNC or RDP
  connection, and the connections used last.
- **Saved Connections dock**: a filter box, an icon per connection type, folders
  remember whether they were closed, and More > Import / Export Connections to
  move the connections to another computer (saved passwords are left out unless
  asked for).
- **Zoom**: Ctrl+wheel, Ctrl+`+`, Ctrl+`-` and Ctrl+0 change the terminal font
  size (also in the View menu).
- **Keyboard navigation**: Ctrl+Tab / Ctrl+Shift+Tab for the next / previous tab,
  Alt+1...9 for a tab by number, Ctrl+Alt+arrows to move between split panes.
  All can be changed in Settings > Keyboard Shortcuts.
- **Find in scrollback**: every match on screen is highlighted, the bar shows
  how many there are and which one is selected ("3 of 17"), and has Match case
  and Regular expression switches. The text is now searched as typed; turn on
  Regular expression for the previous behaviour. Enter goes to the previous
  match, Shift+Enter to the next.
- **Scrollback size** setting (Settings > General > Terminal), 100 to 1,000,000
  lines; it applies to the open terminals too.
- **Paste guard**: pasting more than one line asks first, showing the text.
  It can be turned off in Settings.
- **Bell**: a bell from the remote program flashes the tab (its halo) and the
  taskbar entry; Settings can add the system sound or turn it off.
- **Tab title from the remote program** (Settings, off by default): the tab
  shows the title the shell or program sets, unless the tab was renamed by hand.
- **Per-connection look**: a saved connection can have its own colour scheme
  and font size (Edit Connection), for instance to tell production from test.
  Zooming such a pane changes that pane only.
- **Disconnect** (pane menu, status strip menu): closes the connection and
  keeps the pane and its output, with a Reconnect button. **Reconnect** keeps
  the output too. **Connection > Reconnect All** reconnects every pane that
  lost its connection.
- **Remote desktops (VNC, RDP)**: Send Ctrl+Alt+Del, Fit to Pane / Actual Size
  (a desktop larger than the pane slides under the mouse) and Full Screen, in
  the pane menu (Shift+right-click). A padlock in the pane's status strip
  marks an encrypted VNC session. A VNC password typed at the prompt is kept
  for that pane's reconnects.
- **Full Screen** (View menu, F11): the current tab over the whole screen.
- **Pane buttons**: at the right of each pane's title strip - Clear Screen and
  Clear Buffer (terminals), Split Horizontally, Split Vertically and Close
  Pane. They step aside when the pane is narrow.
- **SSH agent**: a new authentication choice for SSH connections - the keys
  held by a running agent (Pageant or the OpenSSH agent on Windows, ssh-agent
  on Linux), so no key file or passphrase is kept in lvdterm.
- **SSH verification codes (2FA)**: questions the server asks while logging in
  (a one-time code, a second password) are shown in a prompt and answered by
  you, instead of every question being answered with the saved password. A
  server that wants a key and then a code is handled too.
- **Links**: web and e-mail addresses in the terminal are underlined under the
  mouse; Ctrl+click opens one, and the pane menu offers Open Link and Copy
  Link Address.
- **Send Input to All Panes** (pane menu of a split tab): what you type in one
  pane goes to every terminal pane of the tab, marked in their status strips.
- **Serial**: Send Break, DTR and RTS in the pane menu; per connection, what
  Enter sends (CR, LF or CR+LF), local echo, and the state of DTR / RTS when
  the port is opened.
- **Session log names**: a saved connection's log file name can contain `%D`
  (date), `%T` (time), `%H` (host or port) and `%N` (the connection's name),
  e.g. `logs/%N_%D_%T.log` for a new file each session; missing folders are
  created. "New log file every ... MB" starts a new file at that size and
  keeps the last five (`.1` to `.5`).
- **SFTP dock**: Cancel beside the progress bar stops the transfer under way
  and drops those waiting after it (nothing half-written is left behind);
  the status line tells how many are waiting. **Permissions...** in a file's
  or folder's menu changes its permissions (check boxes or the number).
- **Command line**: `lvdterm --profile NAME` opens a saved connection;
  `lvdterm ssh user@host[:port]`, `telnet host[:port]`, `serial COM3 115200`,
  `vnc host[:display]` and `rdp user@host` open a new one. Several can be
  given, each in its own tab; `lvdterm --help` lists them. Passwords are
  never taken from the command line.
- Strike-out and overline text attributes are shown.

### Bugfix
- Remote desktops (VNC, RDP): the Full Screen key (F11) went to the remote
  machine, so there was no key to leave full screen. It now always belongs to
  lvdterm; every other key still goes to the remote desktop.
- SSH and SFTP: a host reachable only over IPv6 could not be connected to, and
  "localhost" failed when the server listened on only one of 127.0.0.1 and
  ::1. Every address of the host is now tried.
- Find in scrollback: with more output than fits on screen, the match found
  was selected on the wrong line (or not shown at all), and the search could
  crash.
- Terminal fonts: text no longer drifts away from the cursor and the selection
  with fonts or display scales (125%, 150%) where a character isn't a whole
  number of pixels wide. Every character is now drawn in its own cell.
- Fonts without a real bold (Lucida Console, for instance): bold text was wider
  than its cells and ran over what followed. Such fonts now show bold with the
  bright colour only.
- Characters taken from another font (symbols, arrows, CJK, emoji) are centred
  in their cell, or made smaller when too wide, instead of overlapping their
  neighbours; tall ones no longer leave marks in the rows above and below.
- Block and shade characters (progress bars, `htop` meters) are drawn without
  gaps or uneven steps.
- Windows: characters above U+FFFF (emoji, mathematical letters) took the wrong
  number of columns and could be split in two; letters with combining accents
  could be shown wrong.
- Settings: changing the colour scheme or the font size could replace the
  terminal font with another one when the saved font was not in the list. A
  saved font that isn't installed is now reported instead.
- Fonts that are not strictly fixed-width are laid out on the same grid, so
  columns and mouse positions agree.
- The hex view and the SFTP file editor use the terminal font and follow it
  when it is changed.

### Other
- Windows build: OpenSSL updated to 4.1.1.
- Qt 6.7 or newer is required; the AppImage is built with Qt 6.8.
- Tests: `-DLVDTERM_BUILD_TESTS=ON` builds three test programs run by `ctest`
  (command line, saved connections, session logs, the terminal view, the
  split picker). See `tests/CMakeLists.txt`.

## 1.1

### New Features
- **Encrypted VNC**: VNC servers that require encryption now connect - TLS
  (security type 18) and VeNCrypt (type 19) with its TLS and X509 variants, with
  a VNC password, a username and password, or no login inside the encrypted
  session. An X509 server's certificate is shown the first time (Trust Always /
  Trust Once / Reject) and a changed one is warned about, like an SSH host key.
  Encryption is preferred whenever the server offers it.
- **Tab activity halo**: a tab whose terminal (any of them, when split) prints
  something while you're looking elsewhere gets a glowing halo around its LED,
  until you open it. Output during the first seconds of a connection (banner,
  prompt) doesn't count. Settings > General > Tab activity turns it off.

### Bugfix
- The terminal size given to the remote side didn't match the pane after a
  reconnect (or respawn / changed settings) until the window was resized: the new
  connection started at 80x24. It now gets the pane's real size, and the size is
  sent again once connected.
- Connection dialogs: Tab now moves through the fields in the order they are
  shown (Name, Folder, Type, then the type's own fields such as Host and Port,
  then the general options); it used to jump to the options at the bottom
  right after Type. Also Browse... (SSH key) and Refresh (serial port) now come
  right after the field they belong to.
- The Saved Connections and SFTP docks can be made much narrower; in a narrow
  SFTP dock the toolbar shows icons only instead of a tall stack of buttons.

## 1.0

### Bugfix
- Closing any SSH or SFTP connection could kill the other live connections on
  Windows (a Winsock reference-count bug). It showed up as panes reconnecting and
  the SFTP dock dropping, for instance when switching between panes of different hosts.
- SFTP dock: follows its terminal again. It notices a dead connection (also while
  idle), reconnects by itself, reconnects as soon as its terminal does, and picks up
  a password corrected at the terminal's prompt. A login that was refused or a host
  key that was rejected isn't retried on its own; Refresh tries again.
- New host: one host key prompt, not one each for the terminal and the SFTP dock.
- Freezes: a burst of terminal output, a large paste into a local shell that isn't
  reading, closing a local shell, and closing or reconnecting an RDP pane could each
  block the whole window, the last two possibly for good. Connecting to a host that
  accepts the connection but never answers now times out, and so does a dead SFTP
  connection, instead of waiting forever.
- Connection prompts (host key, password, RDP/VNC credentials) can no longer open
  behind other windows and leave the main window ignoring clicks.
- SSH X11 forwarding: fixed memory corruption when a remote X program started while
  others were running, and a stalled paste into a busy remote program.

### New Features
- If the window ever stops responding for 10 seconds, where it is stuck is written
  to hang.log in the application data folder.

## 0.7

### New Features
- **VNC connections**: Connection > New VNC Connection..., or a saved connection of
  type VNC, shown in a pane. lvdterm's own VNC client: VNC password login, Tight
  (zlib and JPEG), ZRLE, Hextile, CopyRect and Raw encodings, mouse, keyboard and
  two-way clipboard text (copied text is offered to the remote machine as soon as it
  is copied, so Ctrl+V there pastes it). The picture is scaled to fit; Shift+right-click opens the
  pane menu (a plain right-click goes to the remote machine).
- **RDP connections**: Connection > New RDP Connection..., or a saved connection of
  type RDP, shown in a pane (NLA/TLS login, mouse and keyboard, scaled to fit).
  Built on the vendored FreeRDP library, with text clipboard in both directions
  (Ctrl+C / Ctrl+V work across the two machines). No audio or drive redirection
  yet, and the server certificate is not verified.
- **Detach a tab into its own window**: tab right-click > "Detach Tab to New
  Window", keeping its live connections; "Move Tab to Main Window" puts it back.
  Detached tabs are restored as ordinary tabs on the next launch.
- **SSH X11 forwarding**: a per-connection "Forward X11" option (on by default)
  that displays remote graphical programs on the local X server named by $DISPLAY.
  lvdterm includes no X server: Linux uses the desktop's own; on Windows install
  one such as VcXsrv (the connection form links to it).

### Bugfix
- SFTP dock: switching between panes of different SSH hosts logged in to the new
  host again every time (and dropped the previous login). Sessions now stay
  connected while their pane is open, so switching back is instant; a closed pane's
  session is disconnected. Also fixed upload requests being connected once more on
  every switch.
- RDP: credentials typed at the prompt are remembered for that pane's reconnects
  instead of being asked for again each time the session drops, and the pane now
  says why the server ended a session (e.g. another connection with the same
  account took it over).

### Notes
- New third-party components, all statically linked: FreeRDP (Apache-2.0), zlib
  (Windows build) and stb_image (MIT / public domain). See THIRD_PARTY_LICENSES.md.
- Not supported yet: VNC encrypted logins (VeNCrypt/TLS, e.g. security type 18),
  RDP virtual channels.

## 0.6

### New Features
- Settings > Keyboard Shortcuts: a dedicated page listing every shortcut, with
  change / clear / reset per command, and custom shortcuts that type a piece of
  text into the active terminal. Changes apply immediately and persist.
- Copy / Paste on Ctrl+Shift+C / Ctrl+Shift+V (plain Ctrl+C still reaches the
  running program).
- Find in scrollback on Ctrl+Shift+F, now also searching hex-viewer panes.
- Drag a pane by its title strip to move it (split on an edge, swap in the
  middle); "Respawn Terminal" and "Change Settings..." in the pane menu.

### Bugfix
- Ctrl+F did nothing in a terminal pane: it was bound twice, which Qt treats as
  ambiguous and fires neither. There is now one binding per command.
- Linux (GNOME/Wayland): windows had no minimize/maximize/close buttons when
  started from a shell with a stale session D-Bus address (the bus had restarted
  since the shell began, so Qt refused to connect and never learned the button
  layout). The address is now repaired at startup.

## 0.5

### New Features
- Local terminal tabs (cmd/PowerShell/shell), with shortcuts to open and close
  windows.
- A sub-menu inside each window with Split and Close.
- SFTP: create new files, a built-in file editor with syntax highlighting, and
  find; Del key and media/back-forward button navigation in the file list.
- Copy on select in the terminal.
- Connection folder selection and management reworked.
- UI/UX refresh across the application.

### Bugfix
- SFTP pane layout at small sizes.

## 0.4

### New Features
- Linux support: builds and runs on Linux, packaged as a .deb and an AppImage.

## 0.3.2

### New Features
- SSH wrong password: in case of wrong password inserted popups to ask it again
- Connection dialog polish

### Bugfix
- Allow not to specify any password for SSH

## 0.3.1

### Bugfix
- SFTP upload could fail due to socket timeout handling


## 0.3

### New features
- a status bar context menu on every pane (Reconnect, Clear
  Screen, Clear Buffer).
- the terminal's own right-click context menu is gone -
  right-click now pastes directly, as it did before that menu existed.
- per-connection session logging to a file, with an option to
  prefix each line with a timestamp.
- a per-connection viewer setting - Terminal (default) or Hex, for inspecting raw/binary data streams.
- byte/word/dword grouping in the hex viewer.


### Bugfix
- improved auto-reconnect and reconnect
- more robust async use of SSH workers
- SFTP uploads/downloads could spuriously fail (reported as "...: OK")
  on any transfer slower than 15s - a socket timeout meant to bound
  connecting was being left on for the whole session



## 0.2

- Initial public release.
