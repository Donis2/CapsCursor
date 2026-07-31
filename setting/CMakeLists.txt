cmake_minimum_required(VERSION 3.20)
project(setting LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Generate embedded www data from Vue dist
set(SETTING_DIST_INDEX_HTML "${CMAKE_CURRENT_SOURCE_DIR}/dist/index.html")
if(NOT EXISTS ${SETTING_DIST_INDEX_HTML})
    message(FATAL_ERROR "The setting UI dist/ directory is missing. "
                        "Please run 'npm run build' in ${CMAKE_CURRENT_SOURCE_DIR} first.")
endif()

add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/embedded_data.cpp"
    COMMAND ${CMAKE_COMMAND}
        -D "WWW_DIR=${CMAKE_CURRENT_SOURCE_DIR}/dist"
        -D "OUTPUT_CPP=${CMAKE_CURRENT_BINARY_DIR}/embedded_data.cpp"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/generate_embedded.cmake"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/generate_embedded.cmake"
        ${SETTING_DIST_INDEX_HTML}
    COMMENT "Generating embedded www data..."
)

add_executable(setting WIN32
    main.cpp
    resources.rc
    "${CMAKE_CURRENT_BINARY_DIR}/embedded_data.cpp"
)

# 输出文件名改为 CapSetting.exe（避免与系统中的 setting 进程名冲突）
set_target_properties(setting PROPERTIES OUTPUT_NAME "CapSetting")

target_compile_definitions(setting PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0600
    WIN32_LEAN_AND_MEAN
)

target_include_directories(setting PRIVATE
    "${CMAKE_SOURCE_DIR}/webview2_sdk/build/native/include"
    "${CMAKE_CURRENT_BINARY_DIR}"
)

target_link_libraries(setting PRIVATE
    user32 shell32 ws2_32 dwmapi
    "${CMAKE_SOURCE_DIR}/webview2_sdk/libWebView2Loader.a"
)

# MinGW: use wWinMain and statically link the runtime
if(MINGW)
    target_link_options(setting PRIVATE -municode -static)
endif()

# Copy CapSetting.exe to the main build output directory
add_custom_command(TARGET setting POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:setting>"
    "${CMAKE_BINARY_DIR}/CapSetting.exe"
    COMMENT "Copying CapSetting.exe to main build output"
)