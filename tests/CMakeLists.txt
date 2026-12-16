add_executable(fizzlert_tests test_main.cpp)
target_link_libraries(fizzlert_tests PRIVATE FizzleRT::fizzlert)
if(MSVC)
	target_compile_options(fizzlert_tests PRIVATE /W3 /utf-8)
endif()

# The sample native extension, in plain C: test_extensions/sample is loaded by the tests as an
# installed extension, and sample_pkg (its classes named Pkg...) goes into a test app package.
fizzlert_add_extension(sample DESTINATION test_extensions
	FZEXT "${CMAKE_CURRENT_SOURCE_DIR}/extensions/sample/sample.fzext"
	SOURCES extensions/sample/sample.c)
add_library(sample_pkg MODULE extensions/sample/sample.c)
target_link_libraries(sample_pkg PRIVATE FizzleRT::extension_api)
target_compile_definitions(sample_pkg PRIVATE SAMPLE_PREFIX="Pkg")
set_target_properties(sample_pkg PROPERTIES PREFIX ""
	LIBRARY_OUTPUT_DIRECTORY "${FIZZLERT_OUTPUT_DIR}/test_extensions"
	RUNTIME_OUTPUT_DIRECTORY "${FIZZLERT_OUTPUT_DIR}/test_extensions")
add_dependencies(fizzlert_tests sample sample_pkg fizzlert_library)
if(TARGET fizzlert_sdl)
	add_dependencies(fizzlert_tests fizzlert_sdl)
endif()

add_test(NAME fizzlert_tests COMMAND fizzlert_tests "${CMAKE_CURRENT_SOURCE_DIR}")
