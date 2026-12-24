cmake_minimum_required(VERSION 3.28)
project(DJSync VERSION 0.1.0 LANGUAGES C CXX)

if(NOT MSVC)
  message(FATAL_ERROR "DJSync builds with MSVC only.")
endif()
if(MSVC_TOOLSET_VERSION LESS 145)
  message(FATAL_ERROR "DJSync needs the Visual Studio 2026 toolset (v145).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(sqlite3mc STATIC third_party/sqlite3mc/sqlite3mc_amalgamation.c)
target_include_directories(sqlite3mc SYSTEM PUBLIC third_party/sqlite3mc)
target_compile_definitions(sqlite3mc PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
target_compile_options(sqlite3mc PRIVATE /W0)

add_library(djsync_core STATIC
  src/core/win.cpp src/core/serato.cpp src/core/tagfile.cpp src/core/tagwrite.cpp src/core/mpeg.cpp src/core/rekordbox.cpp src/core/rbwrite.cpp src/core/journal.cpp src/core/library.cpp src/core/sync.cpp src/core/engine.cpp)
target_include_directories(djsync_core PUBLIC src)
target_compile_definitions(djsync_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(djsync_core PUBLIC /utf-8 /W4 /permissive-)
target_link_libraries(djsync_core PUBLIC sqlite3mc bcrypt)

add_executable(djsync-cli src/cli/main.cpp)
target_link_libraries(djsync-cli PRIVATE djsync_core)

enable_testing()
add_executable(djsync-tests tests/test_formats.cpp tests/test_write.cpp tests/test_sync.cpp)
target_include_directories(djsync-tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(djsync-tests PRIVATE djsync_core)
# Independent groups, so ctest -j can run them side by side. Together they cover every test.
add_test(NAME formats-and-writing COMMAND djsync-tests -sfe=*test_sync.cpp)
add_test(NAME sync-1 COMMAND djsync-tests -sf=*test_sync.cpp "-tce=killed*,a *")
add_test(NAME sync-2 COMMAND djsync-tests -sf=*test_sync.cpp "-tc=a *")
add_test(NAME crash-files COMMAND djsync-tests "-tc=killed*music file")
add_test(NAME crash-database COMMAND djsync-tests "-tc=killed*rekordbox database")
add_test(NAME crash-random-1 COMMAND djsync-tests "-tc=killed*part 1")
add_test(NAME crash-random-2 COMMAND djsync-tests "-tc=killed*part 2")
