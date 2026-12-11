cmake_minimum_required(VERSION 3.24)
project(WindowPiles LANGUAGES CXX RC)  # product name: Sideck (file names stay WindowPiles)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: the shipped product is a single exe with no redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")

add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
                    $<$<COMPILE_LANGUAGE:CXX>:/EHsc> $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus> $<$<COMPILE_LANGUAGE:CXX>:/MP>)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)

# ---------------------------------------------------------------------------
# The app (MVP): single exe, also runs as its own watchdog (--watchdog <pid>)
# ---------------------------------------------------------------------------
add_executable(WindowPiles WIN32
    src/app/app.rc
    src/app/main.cpp
    src/app/app.cpp
    src/app/app_icon.cpp
    src/app/background.cpp
    src/app/relaunch.cpp
    src/common/win_util.cpp
    src/common/canvas.cpp
    src/common/displays.cpp
    src/common/image_codec.cpp
    src/common/json.cpp
    src/recovery/journal.cpp
    src/groups/pile_store.cpp
    src/groups/unread.cpp
    src/groups/pile_context.cpp
    src/activity/activity_log.cpp
    src/activity/context_journal.cpp
    src/preview/snapshot.cpp
    src/surface/pile_window.cpp
    src/surface/organizer.cpp
    src/surface/messenger.cpp
    src/surface/clipboard_shelf.cpp
    src/surface/window_marks.cpp
    src/notes/memo_format.cpp
    src/notes/memo_store.cpp
    src/notes/memo_window.cpp
    src/notes/memo_list_window.cpp
    src/notes/memo_peek.cpp
    src/interaction/drag_watcher.cpp
    src/ui/popup_base.cpp
    src/ui/list_popup.cpp
    src/ui/menu.cpp
    src/ui/guide_window.cpp
    src/ui/pile_editor.cpp
    src/ui/close_confirm.cpp
    src/ui/undo_toast.cpp
    src/ui/resume_card.cpp
    src/ui/inline_rename.cpp
    src/ui/stats_window.cpp
    src/ui/work_frame.cpp
    src/ui/wordmark.cpp)
target_include_directories(WindowPiles PRIVATE src)
target_link_libraries(WindowPiles PRIVATE user32 gdi32 dwmapi shell32 shlwapi shcore advapi32 comdlg32 wtsapi32 kernel32 d3d11 dxgi windowsapp ole32 oleaut32 version windowscodecs)

# The browser extension's native messaging host (app/browser_protocol.h): a console program, as Chrome expects
# (it starts hosts hidden, with their stdin/stdout as the channel). Ships next to WindowPiles.exe.
add_executable(WindowPilesHost src/host/browser_host.cpp)
target_include_directories(WindowPilesHost PRIVATE src)
target_link_libraries(WindowPilesHost PRIVATE user32 kernel32)
add_dependencies(WindowPiles WindowPilesHost)

# The exe's icon (Explorer, shortcuts, pinned items) is generated at build time from the same drawing
# code the app uses at runtime (DrawMark), so there is no binary .ico in the repo to keep in sync.
add_executable(make_icon tests/tools/make_icon.cpp src/app/app_icon.cpp src/common/canvas.cpp)
target_include_directories(make_icon PRIVATE src)
target_link_libraries(make_icon PRIVATE user32 gdi32 advapi32 ole32 windowscodecs)
set(APP_ICO "${CMAKE_BINARY_DIR}/gen/app.ico")
add_custom_command(OUTPUT "${APP_ICO}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/gen"
    COMMAND make_icon "${APP_ICO}"
    DEPENDS make_icon VERBATIM)
target_sources(WindowPiles PRIVATE "${APP_ICO}")
target_include_directories(WindowPiles PRIVATE "${CMAKE_BINARY_DIR}/gen")  # app.rc finds app.ico here
# The embedded UI font (assets/fonts), found through the repo root.
target_include_directories(WindowPiles PRIVATE "${CMAKE_SOURCE_DIR}")
set(UI_FONTS "${CMAKE_SOURCE_DIR}/assets/fonts/Pretendard-Regular.ttf;${CMAKE_SOURCE_DIR}/assets/fonts/Pretendard-SemiBold.ttf")
set_source_files_properties(src/app/app.rc PROPERTIES OBJECT_DEPENDS "${APP_ICO};${UI_FONTS}")

# ---------------------------------------------------------------------------
# P0 PoC helpers (screen sampling, window lookup, timing, OS info)
# ---------------------------------------------------------------------------
add_library(poc_common STATIC poc/common/poc_common.cpp)
target_include_directories(poc_common PUBLIC poc/common)
target_link_libraries(poc_common PUBLIC user32 gdi32 dwmapi psapi shell32 advapi32)

# Test window generator used by every PoC and later by integration tests.
add_executable(TestWindows tests/harness/TestWindows.cpp)
target_link_libraries(TestWindows PRIVATE poc_common)

# End-to-end check of WindowPiles.exe with injected mouse input.
add_executable(e2e_piles tests/e2e/e2e_piles.cpp)
target_link_libraries(e2e_piles PRIVATE poc_common)

# Notification badges on pile cards (no mouse input).
add_executable(e2e_badges tests/e2e/e2e_badges.cpp)
target_link_libraries(e2e_badges PRIVATE poc_common)

# The 끼어들기 key: fold what is on the desk, bundle an interruption and go back (no mouse input).
add_executable(e2e_interrupt tests/e2e/e2e_interrupt.cpp)
target_link_libraries(e2e_interrupt PRIVATE poc_common)

# Stacking order of windows in a pile and of overlapping cards is kept (no mouse input).
add_executable(e2e_order tests/e2e/e2e_order.cpp)
target_link_libraries(e2e_order PRIVATE poc_common)

# Edge organizer: docked piles, the tray, opening and folding from it (no mouse input).
add_executable(e2e_organizer tests/e2e/e2e_organizer.cpp)
target_link_libraries(e2e_organizer PRIVATE poc_common)

# Load measurement: many big windows in one pile (no mouse input).
add_executable(e2e_perf tests/e2e/e2e_perf.cpp)
target_link_libraries(e2e_perf PRIVATE poc_common)

# Unit test: unread counts in window titles.
add_executable(unread_test tests/unit/unread_test.cpp src/groups/unread.cpp)
target_include_directories(unread_test PRIVATE src)

# A window gone after a reboot is started again with its remembered command line and rejoins (no mouse input).
add_executable(e2e_relaunch tests/e2e/e2e_relaunch.cpp)
target_link_libraries(e2e_relaunch PRIVATE poc_common)

# Tool: checks how windows would be started again (browser profiles, Explorer folders, Store app ids).
add_executable(relaunch_check tests/tools/relaunch_check.cpp src/app/relaunch.cpp src/common/win_util.cpp)
target_include_directories(relaunch_check PRIVATE src)
target_link_libraries(relaunch_check PRIVATE user32 shell32 shlwapi shcore advapi32 ole32 oleaut32)

# Tool: renders the app mark and tray icons into one image for review (icon_preview out.bmp).
add_executable(icon_preview tests/tools/icon_preview.cpp src/app/app_icon.cpp src/common/canvas.cpp src/ui/wordmark.cpp)
target_include_directories(icon_preview PRIVATE src)
target_link_libraries(icon_preview PRIVATE user32 gdi32 advapi32)

# Unit test: memo formatting rules (headings, lists, Enter continuing a list, titles).
add_executable(memo_test tests/unit/memo_test.cpp src/notes/memo_format.cpp)
target_include_directories(memo_test PRIVATE src)

# Unit test: Canvas fast paths draw exactly what the plain per-pixel loops draw.
add_executable(canvas_test tests/unit/canvas_test.cpp src/common/canvas.cpp)
target_include_directories(canvas_test PRIVATE src)
target_link_libraries(canvas_test PRIVATE user32 gdi32)

# Unit test: activity log parsing and time-per-pile computation.
add_executable(activity_test tests/unit/activity_test.cpp src/activity/activity_log.cpp src/common/win_util.cpp)
target_include_directories(activity_test PRIVATE src)
target_link_libraries(activity_test PRIVATE shell32 shcore user32 advapi32)

# Restart / crash / logoff-with-frozen-app / reboot lifecycle check (no mouse input).
add_executable(e2e_lifecycle tests/e2e/e2e_lifecycle.cpp)
target_link_libraries(e2e_lifecycle PRIVATE poc_common)

# PoC-01/02: DWM thumbnails of other windows, incl. hidden/minimized sources.
add_executable(poc_dwm poc/poc01_dwm_thumbnail.cpp)
target_link_libraries(poc_dwm PRIVATE poc_common)

# PoC-03: WGC one-shot snapshot -> downscale -> hide -> show snapshot -> restore.
add_executable(poc_wgc poc/poc03_wgc_snapshot.cpp)
target_link_libraries(poc_wgc PRIVATE poc_common d3d11 dxgi windowsapp)

# PoC-04: recovery journal + watchdog process restoring hidden windows after a crash.
add_executable(poc_watchdog poc/poc04_watchdog.cpp)
target_link_libraries(poc_watchdog PRIVATE poc_common)

# PoC-05: window drag detection via WinEvent hooks + drop bar prototype.
add_executable(poc_drag poc/poc05_drag_probe.cpp)
target_link_libraries(poc_drag PRIVATE poc_common)

# Check: an app whose every window is put away steps back (memory priority, EcoQoS) and gets its settings back.
add_executable(background_check tests/tools/background_check.cpp src/app/background.cpp src/common/win_util.cpp)
target_include_directories(background_check PRIVATE src)
target_link_libraries(background_check PRIVATE user32 dwmapi ole32 advapi32 shell32 shlwapi shcore)

add_executable(messenger_check tests/tools/messenger_check.cpp src/surface/messenger.cpp src/groups/unread.cpp src/common/win_util.cpp)
target_include_directories(messenger_check PRIVATE src)
target_link_libraries(messenger_check PRIVATE user32 dwmapi ole32 advapi32 shell32 shlwapi shcore comctl32 version propsys)
