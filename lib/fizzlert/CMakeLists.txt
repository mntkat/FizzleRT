# The fizzlert core library, built with FizzleRT itself into libraries/fizzlert.fzl, where every
# app and build finds it.
file(GLOB_RECURSE FIZZLERT_LIB_FILES CONFIGURE_DEPENDS assets/*)
set(out "${FIZZLERT_OUTPUT_DIR}/libraries/fizzlert.fzl")
add_custom_command(
	OUTPUT "${out}"
	COMMAND FizzleRT build "${CMAKE_CURRENT_SOURCE_DIR}/fizzlert.fzproj" -o "${out}"
	DEPENDS FizzleRT fizzlert.fzproj ${FIZZLERT_LIB_FILES}
	COMMENT "Building the fizzlert library"
	VERBATIM)
add_custom_target(fizzlert_library ALL DEPENDS "${out}")
