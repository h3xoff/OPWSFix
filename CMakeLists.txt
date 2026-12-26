cmake_minimum_required(VERSION 3.24)
project(OPWSFix LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the .asi must not depend on a VC++ redistributable being installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "OPWSFix must be built for x64")
endif()

add_compile_options(/W4 /permissive- /utf-8 /EHsc)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

# ---- game-independent helpers: scanner, PE helpers, signature table, log ----
# opws_hud_api.h (header only) is shared byte-identical with OPWSUpscale: the HUD state exchange between the mods.
add_library(opws_common STATIC
  src/common/pattern.cpp
  src/common/pe_image.cpp
  src/common/signatures.cpp
  src/common/memory.cpp
  src/common/win.cpp
  src/common/log.cpp)
target_include_directories(opws_common PUBLIC src/common)

# ---- pure logic shared by the mod and the tests ----
add_library(opws_logic STATIC src/fix/timing.cpp src/fix/aspect.cpp src/fix/config.cpp src/fix/dxprefs.cpp src/fix/advice.cpp
  src/fix/joyfilter.cpp src/fix/mouselogic.cpp src/fix/hudstate.cpp)
target_include_directories(opws_logic PUBLIC src/fix)
target_link_libraries(opws_logic PUBLIC opws_common)  # mouselogic: PE section helpers

# ---- the mod ----
add_library(OPWSFix SHARED src/fix/main.cpp src/fix/framerate.cpp src/fix/display.cpp src/fix/crashlog.cpp
  src/fix/joyguard.cpp src/fix/mousecam.cpp src/fix/hotkey.cpp src/fix/hudexport.cpp src/fix/nearcode.cpp src/fix/wideui.cpp src/fix/version.rc)
target_link_libraries(OPWSFix PRIVATE opws_logic opws_common)
set_target_properties(OPWSFix PROPERTIES SUFFIX ".asi")

# ---- offline tests ----
enable_testing()
add_executable(opws_tests tests/tests.cpp)
target_link_libraries(opws_tests PRIVATE opws_logic opws_common)
# the shipped ini, parsed by the unit tests with the mod's own parser
target_compile_definitions(opws_tests PRIVATE OPWS_DIST_INI=L"${CMAKE_CURRENT_SOURCE_DIR}/dist/OPWSFix.ini")
# Game executable for the signature test: -DOPWS_GAME_EXE=<game folder>/OPWS.exe, or the OPWS_GAME_EXE environment
# variable (used while the cache entry is empty). Empty or missing file = the test is reported as skipped.
file(TO_CMAKE_PATH "$ENV{OPWS_GAME_EXE}" OPWS_GAME_EXE_FROM_ENV)
set(OPWS_GAME_EXE "${OPWS_GAME_EXE_FROM_ENV}" CACHE FILEPATH "Game executable used by the offline signature test")
if(NOT OPWS_GAME_EXE AND OPWS_GAME_EXE_FROM_ENV)
  set(OPWS_GAME_EXE "${OPWS_GAME_EXE_FROM_ENV}" CACHE FILEPATH "Game executable used by the offline signature test"
      FORCE)
endif()
add_test(NAME unit COMMAND opws_tests --unit)
if(OPWS_GAME_EXE)
  add_test(NAME signatures_vs_exe COMMAND opws_tests --exe "${OPWS_GAME_EXE}")
else()
  message(STATUS "OPWS_GAME_EXE not set: the signature test against the game exe will be skipped")
  add_test(NAME signatures_vs_exe COMMAND opws_tests --exe)
endif()
# reported as skipped (not failed) on a machine without the game
set_tests_properties(signatures_vs_exe PROPERTIES SKIP_RETURN_CODE 77)
