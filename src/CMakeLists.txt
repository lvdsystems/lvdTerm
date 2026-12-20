# WIN32: builds as a GUI subsystem executable, so no console window pops
# up alongside the app on launch (a plain add_executable() on Windows
# defaults to the console subsystem, which allocates one even though
# nothing here uses stdin and every real diagnostic tool this project
# actually relies on - lldb, standalone test binaries - doesn't need it
# either). qDebug()/qWarning() calls keep working exactly as before; they
# just have nowhere visible to print to when nothing attaches a console.
add_executable(lvdterm WIN32
    app/main.cpp
    app/MainWindow.cpp
    app/MainWindow.h
    app/Theme.cpp
    app/Theme.h
    terminal/ColorSchemes.cpp
    terminal/ColorSchemes.h
    terminal/HexDumpWidget.cpp
    terminal/HexDumpWidget.h
    terminal/KeyboardProfiles.cpp
    terminal/KeyboardProfiles.h
    terminal/TerminalSession.cpp
    terminal/TerminalSession.h
    terminal/TerminalView.cpp
    terminal/TerminalView.h
    core/AppSettings.cpp
    core/AppSettings.h
    core/CommandLine.cpp
    core/CommandLine.h
    core/ConnectionProfile.cpp
    core/ConnectionProfile.h
    core/Crypto.cpp
    core/Crypto.h
    core/ProfileStore.cpp
    core/ProfileStore.h
    core/SessionStore.cpp
    core/SessionStore.h
    core/StateIcon.cpp
    core/StateIcon.h
    core/ReconnectPolicy.h
    core/ShortcutManager.cpp
    core/ShortcutManager.h
    core/HangWatchdog.cpp
    core/HangWatchdog.h
    core/ThreadReaper.cpp
    core/ThreadReaper.h
    core/Transport.h
    transports/local/LocalTransport.h
    transports/loopback/LoopbackTransport.h
    transports/serial/SerialPortSettings.h
    transports/serial/SerialTransport.cpp
    transports/serial/SerialTransport.h
    transports/telnet/TelnetTransport.cpp
    transports/telnet/TelnetTransport.h
    transports/raw/RawTransport.cpp
    transports/raw/RawTransport.h
    transports/ssh/SshConnectHelper.cpp
    transports/ssh/SshConnectHelper.h
    transports/ssh/SshConnectionSettings.h
    transports/ssh/SshTransport.cpp
    transports/ssh/SshTransport.h
    transports/ssh/SshWorker.cpp
    transports/ssh/SshWorker.h
    transports/ssh/X11Forwarder.cpp
    transports/ssh/X11Forwarder.h
    transports/rdp/RdpClient.cpp
    transports/rdp/RdpClient.h
    transports/rdp/RdpConnectionSettings.h
    transports/rdp/RdpTransport.cpp
    transports/rdp/RdpTransport.h
    ui/RdpConnectDialog.cpp
    ui/RdpConnectDialog.h
    ui/RdpSettingsWidget.cpp
    ui/RdpSettingsWidget.h
    ui/RdpWidget.cpp
    ui/RdpWidget.h
    transports/vnc/JpegDecoder.cpp
    transports/vnc/JpegDecoder.h
    transports/vnc/VncClient.cpp
    transports/vnc/VncClient.h
    transports/vnc/VncConnectionSettings.h
    transports/vnc/VncTls.cpp
    transports/vnc/VncTls.h
    transports/vnc/VncTransport.cpp
    transports/vnc/VncTransport.h
    ui/VncConnectDialog.cpp
    ui/VncConnectDialog.h
    ui/VncSettingsWidget.cpp
    ui/VncSettingsWidget.h
    ui/VncWidget.cpp
    ui/VncWidget.h
    sftp/SftpClient.cpp
    sftp/SftpClient.h
    sftp/SftpFileSource.cpp
    sftp/SftpFileSource.h
    sftp/SftpModel.cpp
    sftp/SftpModel.h
    sftp/SftpSession.cpp
    sftp/SftpSession.h
    ui/ConnectionEditDialog.cpp
    ui/ConnectionEditDialog.h
    ui/ConnectionTreeDock.cpp
    ui/ConnectionTreeDock.h
    ui/SerialConnectDialog.cpp
    ui/SerialConnectDialog.h
    ui/SerialSettingsWidget.cpp
    ui/SerialSettingsWidget.h
    ui/SettingsDialog.cpp
    ui/SettingsDialog.h
    ui/ShortcutsPage.cpp
    ui/ShortcutsPage.h
    ui/SftpDock.cpp
    ui/SftpDock.h
    ui/CodeEditor.cpp
    ui/CodeEditor.h
    ui/SyntaxHighlighter.cpp
    ui/SyntaxHighlighter.h
    ui/SftpFileEditor.cpp
    ui/SftpFileEditor.h
    ui/BrandingWidget.cpp
    ui/BrandingWidget.h
    ui/WelcomeWidget.cpp
    ui/WelcomeWidget.h
    ui/AboutDialog.cpp
    ui/AboutDialog.h
    ui/ProfileTreeWidget.cpp
    ui/ProfileTreeWidget.h
    ui/SplitPicker.cpp
    ui/SplitPicker.h
    resources/license.qrc
    resources/branding.qrc
    resources/icons.qrc
    ui/SshConnectDialog.cpp
    ui/SshConnectDialog.h
    ui/SshCredentialDialog.cpp
    ui/SshCredentialDialog.h
    ui/SshSettingsWidget.cpp
    ui/SshSettingsWidget.h
    ui/TelnetConnectDialog.cpp
    ui/TelnetConnectDialog.h
)

# resources/app.rc (embeds the .ico so the exe itself carries the
# taskbar/Explorer icon) is a Windows resource-compiler file - CMAKE_RC_
# COMPILER machinery doesn't exist on Linux, and listing it unconditionally
# would hard-fail a Linux Ninja build rather than silently skip it.
if(WIN32)
    target_sources(lvdterm PRIVATE resources/app.rc)
endif()

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/Version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h @ONLY)

target_include_directories(lvdterm PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/third_party/stb
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

# A dedicated output folder (rather than this dir, which is full of
# CMakeFiles/ object soup) so windeployqt's output below is immediately
# ready to zip up or hand to installer/lvdterm.iss.
set_target_properties(lvdterm PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/dist")

target_link_libraries(lvdterm PRIVATE
    Qt6::Widgets
    Qt6::Network
    Qt6::SerialPort
    qtermwidget_core
    libssh2::libssh2
    lvd_freerdp
)

if(WIN32)
    # libssh2/OpenSSL link their Windows system-lib dependencies PRIVATEly
    # to their own static-lib targets, which CMake does not chain through
    # more than one level of static linking - so lvdterm has to name them
    # again itself. ws2_32 for sockets (libssh2), gdi32/crypt32/bcrypt for
    # OpenSSL's Windows entropy/cert-store calls.
    target_link_libraries(lvdterm PRIVATE ws2_32 gdi32 crypt32 bcrypt)

    # VncClient uses OpenSSL's DES directly (VNC password challenge) and
    # libssl for VNC's TLS security types (VncTls), not just through
    # libssh2 - same vendored static OpenSSL, found via the
    # OPENSSL_ROOT_DIR the top-level CMakeLists.txt sets.
    find_package(OpenSSL REQUIRED)
    target_link_libraries(lvdterm PRIVATE OpenSSL::SSL OpenSSL::Crypto)

    # Local shells via ConPTY (the Windows counterpart of PtyTransport
    # below); the pseudo-console API itself is resolved from kernel32 at
    # runtime, so nothing extra to link.
    target_sources(lvdterm PRIVATE
        transports/conpty/ConPtyTransport.cpp
        transports/conpty/ConPtyTransport.h
    )

    # Dragging files out of the SFTP dock to Explorer: OLE drag and drop.
    target_sources(lvdterm PRIVATE
        ui/SftpDragOut.h
        ui/SftpDragOut_win.cpp
    )
    target_link_libraries(lvdterm PRIVATE ole32 shell32 uuid)
else()
    # Linux: PtyTransport (the local-shell transport) uses forkpty() -
    # libutil on older glibc (a stub on 2.34+, where it moved into libc).
    target_sources(lvdterm PRIVATE
        transports/pty/PtyTransport.cpp
        transports/pty/PtyTransport.h
    )
    target_link_libraries(lvdterm PRIVATE util)

    # Linux: Crypto.cpp's secrets-at-rest backend needs OpenSSL directly
    # (AES-GCM via EVP), not just libssh2's own private use of it, and
    # libsecret (freedesktop.org Secret Service - GNOME Keyring/KWallet)
    # to store the one master key that AES wraps around every saved
    # secret - see core/Crypto.cpp.
    find_package(OpenSSL REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBSECRET REQUIRED IMPORTED_TARGET libsecret-1)
    target_link_libraries(lvdterm PRIVATE OpenSSL::SSL OpenSSL::Crypto PkgConfig::LIBSECRET)
endif()

# Bundle the Qt runtime DLLs next to lvdterm.exe automatically, instead of
# needing a manual windeployqt run after every build. Windows-only: Linux
# has no equivalent deployment step here - it links against the system's
# own Qt6 shared libraries instead of carrying its own copies around.
if(WIN32)
    find_program(WINDEPLOYQT_EXECUTABLE
        NAMES windeployqt6 windeployqt
        HINTS "${Qt6_DIR}/../../../bin"
    )

    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET lvdterm POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}" --no-translations "$<TARGET_FILE:lvdterm>"
            COMMENT "Running windeployqt to bundle Qt runtime DLLs next to lvdterm.exe"
            VERBATIM
        )
    else()
        message(WARNING "windeployqt not found - Qt runtime DLLs won't be bundled automatically; run it manually after building")
    endif()
else()
    # install()/CPack (-> a .deb, see the root CMakeLists.txt) is a
    # Linux-only packaging path - Windows packaging goes through
    # windeployqt + installer/lvdterm.iss instead, which don't touch
    # CMake's own install() mechanism at all, so this has no effect
    # there one way or the other; kept under the same if(WIN32)/else()
    # as windeployqt above for symmetry, not because it would be unsafe
    # to leave unconditional.
    # Explicit PERMISSIONS rather than trusting whatever the source
    # filesystem reports: building from a Windows-mounted drive under
    # WSL (DrvFs) reports every file as 777, which install() otherwise
    # carries straight into the package - not something to ship.
    install(TARGETS lvdterm RUNTIME DESTINATION bin
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
    )
    install(FILES ${CMAKE_SOURCE_DIR}/packaging/linux/lvdterm.desktop DESTINATION share/applications
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    )
    install(FILES ${CMAKE_SOURCE_DIR}/src/resources/icons/app_icon.svg
        DESTINATION share/icons/hicolor/scalable/apps
        RENAME lvdterm.svg
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    )
endif()
