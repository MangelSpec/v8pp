find_package(Doxygen REQUIRED)

# Source archives lack Git metadata. The default branch still targets C++20.
set(revision "c++23")
if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
	find_package(Git QUIET)
	if(Git_FOUND)
		execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --verify --quiet HEAD
			WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
			OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE)
		if(commit MATCHES "^[0-9a-f]+$")
			set(revision "${commit}")
		endif()
	endif()
endif()
set(source_url "${PROJECT_HOMEPAGE_URL}/blob/${revision}")

# Stage only public guides. Local notes can live alongside them in a checkout.
set(guides ../README.md index.md quickstart.md config.md context.md wrapping.md
	convert.md exceptions.md utilities.md plugins.md addons.md cpp-style.md)
set(pages "${CMAKE_CURRENT_BINARY_DIR}/pages")
set(guide_inputs "")
foreach(guide IN LISTS guides)
	set(source "${CMAKE_CURRENT_SOURCE_DIR}/${guide}")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
	file(READ "${source}" content)
	get_filename_component(name "${guide}" NAME)

	# Doxygen resolves heading IDs across pages, but leaves file.md#heading as a raw URL.
	string(REPLACE "](docs/" "](" content "${content}")
	string(REPLACE "](../README.md" "](README.md" content "${content}")
	if(DOXYGEN_VERSION VERSION_GREATER_EQUAL 1.9.8)
		set(markdown_ids "MARKDOWN_ID_STYLE = GITHUB")
		string(REGEX REPLACE "\\]\\([a-zA-Z0-9_-]+[.]md#" "](#" content "${content}")
	else()
		string(REGEX REPLACE "[.]md#[a-zA-Z0-9_-]+\\)" ".md)" content "${content}")
	endif()

	# Link to the local API for headers and to the repository for other source files.
	string(REPLACE "](../v8pp/config.hpp.in)" "](@ref config.hpp)" content "${content}")
	string(REGEX REPLACE "\\]\\([.][.]/v8pp/([a-z_0-9]+[.]hpp)\\)" "](@ref \\1)" content "${content}")
	string(REPLACE "](../examples/)" "](${PROJECT_HOMEPAGE_URL}/tree/${revision}/examples/)" content "${content}")
	string(REPLACE "](../" "](${source_url}/" content "${content}")
	string(REGEX REPLACE "\\]\\((LICENSE[^)]+|COPYING)\\)" "](${source_url}/\\1)" content "${content}")
	file(CONFIGURE OUTPUT "${pages}/${name}" CONTENT "@content@" @ONLY)
	string(APPEND guide_inputs " \"${pages}/${name}\"")
endforeach()

configure_file(Doxyfile.in Doxyfile @ONLY)
set(doc_target doxygen)
if(TARGET doxygen)
	set(doc_target v8pp_doxygen)
endif()
add_custom_target(${doc_target} ALL
	COMMAND Doxygen::doxygen "${CMAKE_CURRENT_BINARY_DIR}/Doxyfile"
	WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
	COMMENT "Generating the v8pp guides and API reference"
	VERBATIM
)
if(NOT V8PP_SKIP_INSTALL)
	include(GNUInstallDirs)
	install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/doc/html" TYPE DOC)
endif()
