cmake_minimum_required(VERSION 3.28)
project(DJSync VERSION 0.1.5 LANGUAGES C CXX)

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
  src/core/win.cpp src/core/serato.cpp src/core/tagfile.cpp src/core/tagwrite.cpp src/core/mpeg.cpp src/core/rekordbox.cpp src/core/rbwrite.cpp src/core/journal.cpp src/core/library.cpp src/core/sync.cpp src/core/engine.cpp src/core/watch.cpp src/core/rbxml.cpp src/core/locate.cpp src/core/update.cpp)
target_include_directories(djsync_core PUBLIC src)
target_compile_definitions(djsync_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(djsync_core PUBLIC /utf-8 /W4 /permissive-)
target_link_libraries(djsync_core PUBLIC sqlite3mc bcrypt cfgmgr32 shell32 ole32 winhttp version)

add_executable(djsync-cli src/cli/main.cpp)
target_link_libraries(djsync-cli PRIVATE djsync_core)

set(FT third_party/freetype)
add_library(freetype STATIC
  ${FT}/src/base/ftbase.c ${FT}/src/base/ftbbox.c ${FT}/src/base/ftbitmap.c ${FT}/src/base/ftdebug.c ${FT}/src/base/ftglyph.c ${FT}/src/base/ftinit.c ${FT}/src/base/ftmm.c
  ${FT}/src/base/ftsynth.c ${FT}/src/base/ftsystem.c ${FT}/src/autofit/autofit.c ${FT}/src/truetype/truetype.c ${FT}/src/cff/cff.c ${FT}/src/psaux/psaux.c
  ${FT}/src/psnames/psnames.c ${FT}/src/pshinter/pshinter.c ${FT}/src/sfnt/sfnt.c ${FT}/src/smooth/smooth.c ${FT}/src/gzip/ftgzip.c)
target_include_directories(freetype SYSTEM PUBLIC ${FT}/include)
target_compile_definitions(freetype PRIVATE FT2_BUILD_LIBRARY TT_CONFIG_OPTION_GPOS_KERNING _CRT_SECURE_NO_WARNINGS)
target_compile_options(freetype PRIVATE /W0)

set(IMGUI third_party/imgui)
add_library(imgui STATIC
  ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp ${IMGUI}/misc/freetype/imgui_freetype.cpp
  ${IMGUI}/backends/imgui_impl_win32.cpp ${IMGUI}/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${IMGUI})
target_compile_definitions(imgui PUBLIC IMGUI_DEFINE_MATH_OPERATORS IMGUI_ENABLE_FREETYPE IMGUI_USE_WCHAR32 IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS IMGUI_DISABLE_DEFAULT_FONT)
target_compile_options(imgui PRIVATE /W0)
target_link_libraries(imgui PUBLIC freetype d3d11 dxgi dwmapi)

add_library(djsync_ui STATIC src/ui/anim.cpp src/ui/draw.cpp src/ui/fonts.cpp src/ui/glass.cpp src/ui/tray.cpp src/ui/window.cpp src/app/format.cpp src/app/library_view.cpp src/app/app.cpp src/app/pages.cpp src/app/flyout.cpp)
target_include_directories(djsync_ui PUBLIC src)
target_compile_definitions(djsync_ui PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(djsync_ui PUBLIC /utf-8 /W4 /permissive-)
target_link_libraries(djsync_ui PUBLIC imgui shell32 ole32 advapi32 avrt dcomp)

# The version is written into the exe, where Windows, the update and DJSync itself read it.
configure_file(assets/app/version.rc.in version.rc @ONLY)
add_executable(DJSync WIN32 src/app/main.cpp src/app/worker.cpp assets/app/app.rc ${CMAKE_CURRENT_BINARY_DIR}/version.rc assets/app/DJSync.manifest)
target_link_libraries(DJSync PRIVATE djsync_ui djsync_core)
add_executable(djsync-shots tests/shots.cpp tests/sample.cpp assets/app/app.rc assets/app/DJSync.manifest)
target_link_libraries(djsync-shots PRIVATE djsync_ui)

enable_testing()
add_executable(djsync-tests tests/test_formats.cpp tests/test_write.cpp tests/test_sync.cpp tests/test_watch.cpp tests/test_locate.cpp tests/test_update.cpp ${CMAKE_CURRENT_BINARY_DIR}/version.rc)
target_include_directories(djsync-tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(djsync-tests PRIVATE djsync_core)
# Independent groups, so ctest -j can run them side by side. Together they cover every test.
add_test(NAME formats-and-writing COMMAND djsync-tests -sfe=*test_sync.cpp,*test_watch.cpp,*test_update.cpp)
add_test(NAME updating COMMAND djsync-tests -sf=*test_update.cpp)
add_test(NAME watching COMMAND djsync-tests -sf=*test_watch.cpp)
add_test(NAME sync-1 COMMAND djsync-tests -sf=*test_sync.cpp "-tce=killed*,a *,the *,one *,large *")
add_test(NAME sync-3 COMMAND djsync-tests -sf=*test_sync.cpp "-tc=the *,one *,large *")
add_test(NAME sync-2 COMMAND djsync-tests -sf=*test_sync.cpp "-tc=a *")
add_test(NAME crash-files COMMAND djsync-tests "-tc=killed*music file")
add_test(NAME crash-database COMMAND djsync-tests "-tc=killed*rekordbox database")
add_test(NAME crash-random-1 COMMAND djsync-tests "-tc=killed*part 1")
add_test(NAME crash-random-2 COMMAND djsync-tests "-tc=killed*part 2")
