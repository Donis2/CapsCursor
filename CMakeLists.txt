cmake_minimum_required(VERSION 3.20)
project(CapsCursor LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- Main program (CapsCursor.exe) ----
add_executable(CapsCursor WIN32
    src/main.cpp
    src/resources.rc
)

target_compile_definitions(CapsCursor PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0600
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(CapsCursor PRIVATE
    user32 shell32 gdi32 msimg32 ole32 oleaut32 wbemuuid
)

# MinGW: use wWinMain and statically link the runtime
if(MINGW)
    target_link_options(CapsCursor PRIVATE -municode -static)
endif()

# ---- Settings program (CapSetting.exe) ----
add_subdirectory(setting)
