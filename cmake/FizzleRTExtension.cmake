# fizzlert_add_extension(<target> NAME <name> FZEXT <file.fzext> [DESTINATION <dir>] SOURCES ...)
#
# Builds a native extension: a DLL written against FizzleRT/extension/fizzlert_extension.h. The DLL
# goes to <dir>/<name>/bin/<target>.dll and the .fzext file to <dir>/<name>/, where <dir> is the
# output folder's "extensions" (installed extensions, which FizzleRT.exe loads at startup) unless
# DESTINATION names another folder below the output folder.
function(fizzlert_add_extension target)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "NAME;FZEXT;DESTINATION" "SOURCES")
	if(NOT ARG_NAME)
		set(ARG_NAME ${target})
	endif()
	if(NOT ARG_DESTINATION)
		set(ARG_DESTINATION extensions)
	endif()
	set(dir "${FIZZLERT_OUTPUT_DIR}/${ARG_DESTINATION}/${ARG_NAME}")
	add_library(${target} MODULE ${ARG_SOURCES})
	target_link_libraries(${target} PRIVATE FizzleRT::extension_api)
	set_target_properties(${target} PROPERTIES
		PREFIX ""
		LIBRARY_OUTPUT_DIRECTORY "${dir}/bin"
		RUNTIME_OUTPUT_DIRECTORY "${dir}/bin")
	if(ARG_FZEXT)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ARG_FZEXT}" "${dir}/"
			VERBATIM)
	endif()
endfunction()
