cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION_RAW)
string(STRIP "${APP_VERSION_RAW}" APP_VERSION_STR)

project(MSIAppMirror VERSION ${APP_VERSION_STR} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Enforce /Z7 across all MSVC build configurations (never spawn mspdbsrv.exe via /Zi)
if(MSVC)
    foreach(flag_var
        CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE
        CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_MINSIZEREL
        CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELEASE
        CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_MINSIZEREL)
        if(${flag_var} MATCHES "/Zi")
            string(REGEX REPLACE "/Zi" "/Z7" ${flag_var} "${${flag_var}}")
        endif()
    endforeach()
    add_compile_options(/Z7 /W4 /EHsc /utf-8 /MP /permissive-)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
    @ONLY
)

set(APP_SOURCES
    src/main.cpp
    src/webview_host.cpp
    src/h264_decoder.cpp
    src/mp4_recorder.cpp

    src/app_window/app_window_helpers.cpp
    src/app_window/app_window_core.cpp
    src/app_window/app_window_layout.cpp
    src/app_window/app_window_state.cpp
    src/app_window/app_window_media.cpp
    src/app_window/app_window_settings.cpp
    src/app_window/app_window_apps.cpp
    src/app_window/app_window_web_messages.cpp
    src/app_window/app_window_wndproc.cpp

    src/d3d11_renderer/d3d11_shaders.cpp
    src/d3d11_renderer/d3d11_init.cpp
    src/d3d11_renderer/d3d11_render.cpp

    src/adb_client/adb_helpers.cpp
    src/adb_client/adb_process.cpp
    src/adb_client/adb_apps.cpp
    src/adb_client/adb_device.cpp

    src/scrcpy_session/scrcpy_helpers.cpp
    src/scrcpy_session/scrcpy_connection.cpp
    src/scrcpy_session/scrcpy_audio.cpp
    src/scrcpy_session/scrcpy_control.cpp

    src/input_engine/input_helpers.cpp
    src/input_engine/input_profiles.cpp
    src/input_engine/input_scripts.cpp
    src/input_engine/input_keyboard_mouse.cpp
    src/input_engine/input_macros.cpp

    resources/app.rc
    resources/app.manifest
)

add_executable(MSIAppMirror WIN32 ${APP_SOURCES})

target_include_directories(MSIAppMirror PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(MSIAppMirror PRIVATE
    d3d11
    dxgi
    d3dcompiler
    mfplat
    mfuuid
    mfreadwrite
    strmiids
    ws2_32
    xinput
    dwmapi
    shlwapi
    comdlg32
    ole32
    oleaut32
    shell32
    uuid
    windowscodecs
    psapi
    mmdevapi
    winmm
    user32
    gdi32
    gdiplus
    winhttp
)

# Locate WebView2Loader.dll (x64) to bundle alongside MSIAppMirror.exe
set(WEBVIEW2_LOADER_CANDIDATES
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/WebView2Loader.dll"
    "C:/Program Files/Microsoft Visual Studio/18/Insiders/Common7/IDE/PrivateAssemblies/WebView2Loader.dll"
    "C:/Program Files (x86)/Windows Kits/10/Windows Performance Toolkit/WebView2Loader.dll"
)
set(FOUND_WEBVIEW2_LOADER "")
foreach(cand ${WEBVIEW2_LOADER_CANDIDATES})
    if(EXISTS "${cand}")
        set(FOUND_WEBVIEW2_LOADER "${cand}")
        break()
    endif()
endforeach()

if(FOUND_WEBVIEW2_LOADER)
    message(STATUS "Found WebView2Loader.dll: ${FOUND_WEBVIEW2_LOADER}")
    add_custom_command(TARGET MSIAppMirror POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${FOUND_WEBVIEW2_LOADER}"
            "$<TARGET_FILE_DIR:MSIAppMirror>/WebView2Loader.dll"
        COMMENT "Copying WebView2Loader.dll to output directory"
    )
endif()

# Sync UI assets alongside MSIAppMirror.exe on every build (UI-only edits do not relink the exe)
add_custom_target(sync_ui ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/ui"
        "${CMAKE_CURRENT_BINARY_DIR}/ui"
    COMMENT "Syncing WebView2 UI assets to output directory"
)
add_dependencies(MSIAppMirror sync_ui)

# Build scrcpy-server DEX JAR from Java source if javac + Android SDK d8.jar are present
find_program(JAVAC_EXE javac PATHS "C:/Program Files/Eclipse Adoptium/jdk-25.0.4.101-hotspot/bin")
find_program(JAVA_EXE java PATHS "C:/Program Files/Eclipse Adoptium/jdk-25.0.4.101-hotspot/bin")
set(ANDROID_JAR "C:/Users/vezinduna/AppData/Local/Android/Sdk/platforms/android-34/android.jar")
set(D8_JAR "C:/Users/vezinduna/AppData/Local/Android/Sdk/build-tools/36.0.0/lib/d8.jar")

if(JAVAC_EXE AND JAVA_EXE AND EXISTS "${ANDROID_JAR}" AND EXISTS "${D8_JAR}")
    set(SERVER_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/server_classes")
    set(SERVER_JAR_OUT "${CMAKE_CURRENT_BINARY_DIR}/scrcpy-server")
    add_custom_command(
        OUTPUT "${SERVER_JAR_OUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${SERVER_CLASSES_DIR}"
        COMMAND "${JAVAC_EXE}" --release 11 -cp "${ANDROID_JAR}" -d "${SERVER_CLASSES_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/server/src/com/genymobile/scrcpy/Server.java"
            "${CMAKE_CURRENT_SOURCE_DIR}/server/src/com/genymobile/scrcpy/AppListExporter.java"
        COMMAND "${JAVA_EXE}" -cp "${D8_JAR}" com.android.tools.r8.D8
            --lib "${ANDROID_JAR}"
            --output "${SERVER_JAR_OUT}.zip"
            "${SERVER_CLASSES_DIR}/com/genymobile/scrcpy/Server.class"
            "${SERVER_CLASSES_DIR}/com/genymobile/scrcpy/Server$PointerSlot.class"
            "${SERVER_CLASSES_DIR}/com/genymobile/scrcpy/Server$FakeContext.class"
            "${SERVER_CLASSES_DIR}/com/genymobile/scrcpy/AppListExporter.class"
            "${SERVER_CLASSES_DIR}/com/genymobile/scrcpy/AppListExporter$1Entry.class"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SERVER_JAR_OUT}.zip" "${SERVER_JAR_OUT}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/server/src/com/genymobile/scrcpy/Server.java"
            "${CMAKE_CURRENT_SOURCE_DIR}/server/src/com/genymobile/scrcpy/AppListExporter.java"
        COMMENT "Compiling Android scrcpy-server DEX payload"
        VERBATIM
    )
    add_custom_target(scrcpy_server_target ALL DEPENDS "${SERVER_JAR_OUT}")
    add_dependencies(MSIAppMirror scrcpy_server_target)
endif()
