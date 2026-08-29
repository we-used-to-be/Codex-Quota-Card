cmake_minimum_required(VERSION 3.24)
project(CodexQuotaCard VERSION 1.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(CodexQuotaCore STATIC
    native/src/app_core.cpp
)
target_include_directories(CodexQuotaCore PUBLIC native/include)
target_compile_definitions(CodexQuotaCore PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(CodexQuotaCore PRIVATE /utf-8)
target_link_libraries(CodexQuotaCore PUBLIC windowsapp winhttp crypt32)

add_executable(CodexQuotaCard WIN32
    native/src/main.cpp
    native/resources/CodexQuotaCard.rc
)
target_compile_definitions(CodexQuotaCard PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(CodexQuotaCard PRIVATE /utf-8)
target_link_libraries(CodexQuotaCard PRIVATE CodexQuotaCore gdiplus dwmapi shell32 shlwapi comctl32)

add_executable(CodexQuotaCardTests native/tests/tests.cpp)
target_compile_definitions(CodexQuotaCardTests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(CodexQuotaCardTests PRIVATE /utf-8)
target_link_libraries(CodexQuotaCardTests PRIVATE CodexQuotaCore)

enable_testing()
add_test(NAME native-core COMMAND CodexQuotaCardTests)

install(TARGETS CodexQuotaCard RUNTIME DESTINATION .)
