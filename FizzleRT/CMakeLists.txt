# Lua 5.1, compiled as C++ so a Lua error unwinds C++ destructors.
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS lua5.1.5-main/src/*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac|print)\\.c$")
set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(lua51 STATIC ${LUA_SOURCES})
target_include_directories(lua51 PUBLIC lua5.1.5-main/src)
target_compile_definitions(lua51 PUBLIC LUAC_STR_SIZE_TYPE=size_t PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
	target_compile_options(lua51 PRIVATE /W2 /TP)
endif()

# The interface native extensions are written against: a C header, nothing to link.
add_library(fizzlert_extension_api INTERFACE)
add_library(FizzleRT::extension_api ALIAS fizzlert_extension_api)
target_include_directories(fizzlert_extension_api INTERFACE extension)

# The engine: core (Variant, Object, ClassDB), Lua bindings, IoInterfaces, extensions, packages.
file(GLOB FIZZLERT_SOURCES CONFIGURE_DEPENDS
	core/*.cpp core/*.h script/*.cpp script/*.h io/*.cpp io/*.h
	extension/*.cpp extension/*.h project/*.cpp project/*.h)
add_library(fizzlert STATIC ${FIZZLERT_SOURCES})
add_library(FizzleRT::fizzlert ALIAS fizzlert)
target_include_directories(fizzlert PUBLIC .)
target_link_libraries(fizzlert PUBLIC lua51 fizzlert_extension_api)
target_compile_definitions(fizzlert PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
if(MSVC)
	target_compile_options(fizzlert PRIVATE /W3 /utf-8)
endif()

add_executable(FizzleRT main.cpp FizzleRT.rc)
target_link_libraries(FizzleRT PRIVATE fizzlert)

# The fizzle compiler, from the fizzle repository next to this one, if it is there.
set(FIZZLE_COMPILER "${PROJECT_SOURCE_DIR}/../fizzle/bin/fizzle.lua" CACHE FILEPATH "fizzle.lua, copied next to FizzleRT.exe")
if(EXISTS "${FIZZLE_COMPILER}")
	add_custom_command(TARGET FizzleRT POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FIZZLE_COMPILER}" "$<TARGET_FILE_DIR:FizzleRT>/fizzle.lua"
		VERBATIM)
else()
	message(WARNING "fizzle.lua not found at ${FIZZLE_COMPILER}: fizzle apps cannot be built or run (set FIZZLE_COMPILER).")
endif()
