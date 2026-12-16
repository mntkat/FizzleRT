# SDL3 (thirdparty/SDL3), built as SDL3.dll, and the SDL extension, which uses it. Both go to
# extensions/sdl/bin, so FizzleRT.exe loads the extension at startup and the extension finds SDL3.dll.
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory("${PROJECT_SOURCE_DIR}/thirdparty/SDL3" "${CMAKE_BINARY_DIR}/thirdparty/SDL3" EXCLUDE_FROM_ALL)

fizzlert_add_extension(fizzlert_sdl NAME sdl
	FZEXT "${CMAKE_CURRENT_SOURCE_DIR}/sdl.fzext"
	SOURCES fizzlert_sdl.c)
target_link_libraries(fizzlert_sdl PRIVATE SDL3::SDL3-shared)
set_target_properties(SDL3-shared PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${FIZZLERT_OUTPUT_DIR}/extensions/sdl/bin")
