# FizzleRT: the runtime, its tests, the fizzlert core library and the native extensions.
#
#   cmake --preset release            (or debug; see CMakePresets.json)
#   cmake --build --preset release
#   ctest --preset release
#
# Everything a run needs ends up in one folder, bin/<config> in the build tree: FizzleRT.exe,
# fizzle.lua, libraries/fizzlert.fzl, extensions/sdl and, for the tests, test_extensions.
cmake_minimum_required(VERSION 3.24)
project(FizzleRT VERSION 0.1.0 LANGUAGES C CXX)

option(FIZZLERT_SDL "Build the SDL3 extension (thirdparty/SDL3)" ON)
option(FIZZLERT_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})

if(NOT WIN32)
	message(FATAL_ERROR "FizzleRT only supports Windows for now.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
# The C runtime is linked statically, so FizzleRT.exe and the extensions need no redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# One folder per configuration holds everything a run needs.
set(FIZZLERT_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${FIZZLERT_OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${FIZZLERT_OUTPUT_DIR}")

include(cmake/FizzleRTExtension.cmake)

add_subdirectory(FizzleRT)
add_subdirectory(lib/fizzlert)
if(FIZZLERT_SDL)
	add_subdirectory(extensions/sdl)
endif()
if(FIZZLERT_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()

include(GNUInstallDirs)
install(TARGETS FizzleRT RUNTIME DESTINATION .)
install(DIRECTORY "${FIZZLERT_OUTPUT_DIR}/libraries" "${FIZZLERT_OUTPUT_DIR}/extensions" DESTINATION . OPTIONAL)
install(FILES "${FIZZLERT_OUTPUT_DIR}/fizzle.lua" DESTINATION . OPTIONAL)
