# lvdterm's tests: small programs that check the application's own
# classes without a screen, run by CTest.
#
#   cmake -DLVDTERM_BUILD_TESTS=ON <build folder>
#   cmake --build <build folder>
#   ctest --test-dir <build folder> --output-on-failure
#
# Each is linked against the very objects lvdterm itself is made of
# (everything but main.cpp), so nothing is compiled twice and nothing is
# tested that is not what ships. They never show a window (the offscreen
# platform) and never touch your settings or saved connections: Qt's test
# mode and a work folder under the build folder are used instead.
find_package(Qt6 REQUIRED COMPONENTS Test)

# lvdterm's own libraries are linked again below; the imported ones among
# them are only known in the folder that looked for them (src/), so they
# are looked for here too.
find_package(OpenSSL REQUIRED)
if(NOT WIN32)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBSECRET REQUIRED IMPORTED_TARGET libsecret-1)
endif()

set(LVDTERM_APP_OBJECTS "$<FILTER:$<TARGET_OBJECTS:lvdterm>,EXCLUDE,app/main\\.cpp|app\\.rc>")

function(lvdterm_add_test name)
    add_executable(${name} ${name}.cpp ${LVDTERM_APP_OBJECTS})
    add_dependencies(${name} lvdterm)
    set_target_properties(${name} PROPERTIES AUTOMOC OFF AUTORCC OFF)
    target_include_directories(${name} PRIVATE "$<TARGET_PROPERTY:lvdterm,INCLUDE_DIRECTORIES>")
    target_compile_definitions(${name} PRIVATE "$<TARGET_PROPERTY:lvdterm,COMPILE_DEFINITIONS>")
    target_link_libraries(${name} PRIVATE "$<TARGET_PROPERTY:lvdterm,LINK_LIBRARIES>" Qt6::Test)

    add_test(NAME ${name} COMMAND ${name} "${CMAKE_CURRENT_BINARY_DIR}/work/${name}")
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    if(WIN32)
        # lvdterm's objects are compiled as a GUI program's, where Qt renames
        # main(); this is the piece that calls it. The tests stay console
        # programs, so that what they print is seen.
        target_link_libraries(${name} PRIVATE Qt6::EntryPointPrivate)
        # Qt's DLLs: the ones of the Qt this was built with.
        set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
endfunction()

lvdterm_add_test(test_core)     # command line, saved connection <-> JSON, serial line ending, session logs
lvdterm_add_test(test_terminal) # TerminalView: find, title, bell, zoom, scrollback, reconnect, links
lvdterm_add_test(test_picker)   # split picker, saved-connections tree, export / import
if(WIN32)
    lvdterm_add_test(test_dragout) # files dragged out of the SFTP dock, taken by Explorer's own drop target
    set_target_properties(test_dragout PROPERTIES AUTOMOC ON)
    target_link_libraries(test_dragout PRIVATE shlwapi)
endif()
