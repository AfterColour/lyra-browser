cmake_minimum_required(VERSION 3.26)   # copy_directory_if_different
# The one place the version lives: Lyra.exe's version info, Settings > About and the
# installer all take it from here (see cmake/LyraVersion.h.in).
project(Lyra VERSION 0.9.15 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Optimised build with a .pdb, so crash offsets in tabs.log (Lyra.exe+0x...)
# can be resolved. build.bat asks for it (-DCMAKE_BUILD_TYPE=RelWithDebInfo): with clang-cl,
# project() above already picks Debug when nothing is given, so a check here came too late and
# every build until 0.4.0 was unoptimised (/Od /RTC1). Override with -DCMAKE_BUILD_TYPE=Debug.
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif ()
# RelWithDebInfo inlines only what is marked inline (/Ob1): std::string's operator[] and size()
# then stay calls in every loop. Inline as Release does.
string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")

# ----------------------------------------------------------------------------
#  WebKit (Windows port) build output
# ----------------------------------------------------------------------------
set(WEBKIT_BUILD_DIR "C:/WebKit/WebKit/WebKitBuild/ReleaseGst" CACHE PATH
    "WebKit build directory (contains bin/, lib/ and WebKit/Headers)")
set(WEBKIT_BIN_DIR "${WEBKIT_BUILD_DIR}/bin")
set(WEBKIT_LIB_DIR "${WEBKIT_BUILD_DIR}/lib")

foreach (required
        "${WEBKIT_BUILD_DIR}/WebKit/Headers/WebKit/WebKit2_C.h"
        "${WEBKIT_LIB_DIR}/WebKit2.lib"
        "${WEBKIT_LIB_DIR}/JavaScriptCore.lib"
        "${WEBKIT_BIN_DIR}/WebKit2.dll")
    if (NOT EXISTS "${required}")
        message(FATAL_ERROR "WebKit build not found: ${required}\n"
                            "Build WebKit first or pass -DWEBKIT_BUILD_DIR=<path>.")
    endif ()
endforeach ()

# Folder the browser runs from. The exe is written here directly and the WebKit
# runtime (DLLs, helper processes, resources) is kept in sync with WEBKIT_BIN_DIR,
# so run/ can never end up with DLLs from an older WebKit build.
set(LYRA_RUN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/run" CACHE PATH "Output / run folder")

# ----------------------------------------------------------------------------
#  Lyra.exe
# ----------------------------------------------------------------------------
# Sources are grouped by folder (see src/README.md):
#   app/      startup helpers: log, crash handler, environment
#   core/     settings, constants, string and URL helpers (no windows)
#   browser/  tabs and everything that talks to WebKit
#   ui/       main window, tab strip/toolbar, address bar, theme, dialogs
#   ui/settings/  the settings window
# A new .cpp/.h under src/ is picked up automatically on the next build.
file(GLOB_RECURSE LYRA_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

configure_file(cmake/LyraVersion.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/LyraVersion.h" @ONLY)

add_executable(Lyra WIN32
    ${LYRA_SOURCES}
    src/Lyra.exe.manifest     # DPI awareness, Common Controls v6, Windows 10/11
    src/Lyra.rc               # version info (Explorer > Properties > Details)
)
# Rebuild the resources when the icon changes (the resource compiler does not track it).
set_source_files_properties(src/Lyra.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/Lyra.ico")
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" FILES ${LYRA_SOURCES})

# Windows, GDI+ and WebKit headers are compiled once and reused by every source file.
target_precompile_headers(Lyra PRIVATE src/common/Platform.h)

target_include_directories(Lyra PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"     # LyraVersion.h
    "${WEBKIT_BUILD_DIR}/WebKit/Headers"
    "${WEBKIT_BUILD_DIR}/JavaScriptCore/Headers"
    "${WEBKIT_BUILD_DIR}/WTF/Headers"
)

target_compile_definitions(Lyra PRIVATE
    UNICODE _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

target_compile_options(Lyra PRIVATE
    /utf-8      # source files are UTF-8 (needed once UI strings contain Cyrillic etc.)
    /W3
    /guard:cf   # Control Flow Guard: indirect calls may only go to real function starts
)
option(LYRA_TEST_USERCHECK "For tests only: LYRA_USERCHECK=yes or no answers instead of Windows Hello" OFF)
if (LYRA_TEST_USERCHECK)
    set_property(SOURCE src/app/UserCheck.cpp APPEND PROPERTY COMPILE_DEFINITIONS LYRA_TEST_USERCHECK)
endif ()
# CFG, and CET shadow stacks: a return may only go back to where the call came from.
target_link_options(Lyra PRIVATE /guard:cf /CETCOMPAT)

# Always the release DLL CRT, like WebKit itself, even for a Debug build of Lyra.
set_target_properties(Lyra PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreadedDLL"
    RUNTIME_OUTPUT_DIRECTORY "${LYRA_RUN_DIR}$<0:>"   # $<0:> = no per-config subfolder
)

# Microsoft's WebView2: sites with protected video in a Lyra tab (src/browser/EdgeTabs.cpp). Only the
# loader is linked in; the engine itself is a part of Windows.
set(LYRA_WEBVIEW2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2")
if (NOT EXISTS "${LYRA_WEBVIEW2_DIR}/WebView2LoaderStatic.lib")
    message(FATAL_ERROR "third_party/webview2 is missing. Run python tools/get-webview2.py")
endif ()
target_include_directories(Lyra SYSTEM PRIVATE "${LYRA_WEBVIEW2_DIR}")

target_link_libraries(Lyra PRIVATE
    "${LYRA_WEBVIEW2_DIR}/WebView2LoaderStatic.lib"
    version                     # (for it)
    "${WEBKIT_LIB_DIR}/WebKit2.lib"
    "${WEBKIT_LIB_DIR}/JavaScriptCore.lib"
    user32 gdi32 gdiplus dwmapi
    shell32 shlwapi comdlg32 comctl32 winspool
    ole32 oleaut32 uuid advapi32
    cryptnet                    # revoked certificates (browser/Revocation.cpp)
    winhttp bcrypt crypt32      # updates: download, SHA-256, signature (app/Updater.cpp)
    dxgi                        # the graphics cards in a problem report (app/BugReport.cpp)
)

# ----------------------------------------------------------------------------
#  LyraSetup.exe - the installer (installer/, see installer/Setup.h)
# ----------------------------------------------------------------------------
# Built here without the files to install; tools/make-installer.py adds them as a resource
# and writes dist/LyraSetup.exe. The same exe without files is Lyra's Uninstall.exe.
add_executable(LyraSetup WIN32
    installer/main.cpp installer/Payload.cpp installer/Install.cpp installer/Ui.cpp
    installer/Setup.h installer/Setup.rc
    installer/Setup.manifest  # never asks for administrator rights; DPI aware
)
set_source_files_properties(installer/Setup.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Lyra.ico;${CMAKE_CURRENT_SOURCE_DIR}/art/lyra-icon-512.png")
target_include_directories(LyraSetup PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"      # LyraVersion.h
    "${CMAKE_CURRENT_SOURCE_DIR}/src"            # Lyra.ico
    "${CMAKE_CURRENT_SOURCE_DIR}/art"            # lyra-icon-512.png
)
target_compile_definitions(LyraSetup PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(LyraSetup PRIVATE /utf-8 /W3 /guard:cf)
target_link_options(LyraSetup PRIVATE /guard:cf /CETCOMPAT)
# The C runtime linked in: the installer must run on a PC that has nothing installed yet.
set_target_properties(LyraSetup PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/installer$<0:>"
)
target_link_libraries(LyraSetup PRIVATE
    cabinet gdiplus dwmapi user32 gdi32 shell32 shlwapi ole32 oleaut32 uuid advapi32 userenv)

# ----------------------------------------------------------------------------
#  WebKit runtime -> run/
# ----------------------------------------------------------------------------
file(GLOB WEBKIT_RUNTIME_FILES CONFIGURE_DEPENDS
    "${WEBKIT_BIN_DIR}/*.dll"
    "${WEBKIT_BIN_DIR}/WebKitWebProcess.exe"
    "${WEBKIT_BIN_DIR}/WebKitNetworkProcess.exe"
    "${WEBKIT_BIN_DIR}/WebKitGPUProcess.exe"
)
# Test harness / MiniBrowser bundles are not needed by the browser.
list(FILTER WEBKIT_RUNTIME_FILES EXCLUDE REGEX "/(Test|MiniBrowser|ImageDiff)[^/]*$")

add_custom_target(webkit_runtime ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LYRA_RUN_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${WEBKIT_RUNTIME_FILES} "${LYRA_RUN_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${WEBKIT_BIN_DIR}/WebKit.resources" "${LYRA_RUN_DIR}/WebKit.resources"
    COMMENT "Syncing WebKit runtime into ${LYRA_RUN_DIR}"
    VERBATIM
)
add_dependencies(Lyra webkit_runtime)

# ----------------------------------------------------------------------------
#  Lyra's own pages (start page, welcome screen) -> run/resources
# ----------------------------------------------------------------------------
add_custom_target(lyra_resources ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/resources" "${LYRA_RUN_DIR}/resources"
    COMMENT "Copying Lyra resources into ${LYRA_RUN_DIR}/resources"
    VERBATIM
)
add_dependencies(Lyra lyra_resources)

# ----------------------------------------------------------------------------
#  The VPN's program (tools/get-wireproxy.py puts it into third_party/)
# ----------------------------------------------------------------------------
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wireproxy.exe")
    add_custom_target(lyra_vpn ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wireproxy.exe" "${LYRA_RUN_DIR}"
        VERBATIM
    )
    add_dependencies(Lyra lyra_vpn)
else()
    message(WARNING "third_party/wireproxy.exe is missing: the VPN will not work. Run python tools/get-wireproxy.py")
endif()

# ----------------------------------------------------------------------------
#  GStreamer runtime (only when WEBKIT_BUILD_DIR is a WebKit built with
#  -DUSE_GSTREAMER=ON, see C:/WebKit/build-webkit-gst.bat)
# ----------------------------------------------------------------------------
# GStreamer loads its plugins at runtime, so neither vcpkg's app-local deployment
# nor the DLL glob above picks up the plugins or the DLLs only they need (FFmpeg...).
set(WEBKIT_VCPKG_DIR "${WEBKIT_BUILD_DIR}/vcpkg_installed/x64-windows-webkit")
if (EXISTS "${WEBKIT_VCPKG_DIR}/plugins/gstreamer")
    message(STATUS "WebKit has the GStreamer media backend: deploying GStreamer plugins")
    file(GLOB VCPKG_RUNTIME_DLLS CONFIGURE_DEPENDS "${WEBKIT_VCPKG_DIR}/bin/*.dll")
    set(_gst_commands
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${VCPKG_RUNTIME_DLLS} "${LYRA_RUN_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                "${WEBKIT_VCPKG_DIR}/plugins/gstreamer" "${LYRA_RUN_DIR}/gstreamer-1.0"
        # AMD HIP: not used for playback, and its plugin_init waits forever inside AMD's driver
        # when a web process registers it (tools/package.py leaves it out too).
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${LYRA_RUN_DIR}/gstreamer-1.0/gsthip.dll"
    )
    if (EXISTS "${WEBKIT_VCPKG_DIR}/tools/gstreamer/gst-plugin-scanner.exe")
        list(APPEND _gst_commands
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${WEBKIT_VCPKG_DIR}/tools/gstreamer/gst-plugin-scanner.exe" "${LYRA_RUN_DIR}")
    endif ()
    add_custom_target(gstreamer_runtime ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${LYRA_RUN_DIR}"
        ${_gst_commands}
        COMMENT "Syncing GStreamer runtime into ${LYRA_RUN_DIR}"
        VERBATIM
    )
    add_dependencies(Lyra gstreamer_runtime)
endif ()

# The client id of Lyra at Google, for the synchronization: the JSON file that Google gives for a "Desktop app". It stays
# outside the repository; without it (or with -DLYRA_GOOGLE_JSON=) Lyra offers the other places for the files only.
set(LYRA_GOOGLE_JSON "${CMAKE_SOURCE_DIR}/../keys/lyra-google.json" CACHE FILEPATH "OAuth client of the Google Cloud project")
set(LYRA_GOOGLE_ID "")
set(LYRA_GOOGLE_SECRET "")
if(EXISTS "${LYRA_GOOGLE_JSON}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LYRA_GOOGLE_JSON}")
    file(READ "${LYRA_GOOGLE_JSON}" google)
    string(JSON LYRA_GOOGLE_ID GET "${google}" installed client_id)
    string(JSON LYRA_GOOGLE_SECRET GET "${google}" installed client_secret)
else()
    message(STATUS "No Google client: this Lyra does not offer Google Drive for the synchronization")
endif()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated/GoogleClient.h" CONTENT [[static const char kClientId[] = "@LYRA_GOOGLE_ID@";
static const char kClientSecret[] = "@LYRA_GOOGLE_SECRET@";
]] @ONLY)
target_include_directories(Lyra PRIVATE "${CMAKE_BINARY_DIR}/generated")
