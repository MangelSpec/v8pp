cmake_minimum_required(VERSION 3.20)

include(cmake/ConfigHeader.cmake)
project(v8pp
	VERSION ${V8PP_VERSION}
	DESCRIPTION "Bind C++ functions and classes into V8 JavaScript engine"
	HOMEPAGE_URL https://github.com/pmed/v8pp
	LANGUAGES CXX
)

# Keep compiler policy private to this project's own translation units.
# Only the standard, V8 ABI and accurate __cplusplus are consumer requirements.
function(v8pp_target_warnings target)
	if(MSVC)
		target_compile_options(${target} PRIVATE /W4)
	else()
		target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
	endif()
endfunction()

function(v8pp_target_defaults target)
	set_target_properties(${target} PROPERTIES
		CXX_STANDARD 23
		CXX_STANDARD_REQUIRED ON
		CXX_EXTENSIONS OFF)
	if(MSVC)
		target_compile_options(${target} PRIVATE
			/GR- /EHsc /permissive- $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor> /utf-8)
	else()
		target_compile_options(${target} PRIVATE -fno-rtti -fexceptions)
	endif()
	v8pp_target_warnings(${target})
endfunction()

if(MSVC AND NOT TARGET V8::V8)
	# Select the static CRT only for the custom V8 monolith selected here.
	if(DEFINED CUSTOM_V8_LIB_PATH OR DEFINED CUSTOM_V8_LIB_PATH_ABS)
		set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	endif()
endif()

option(BUILD_SHARED_LIBS "Build shared library" ON)
option(BUILD_TESTING "Build and run tests" OFF)
option(BUILD_DOCUMENTATION "Build documentation" OFF)
option(BUILD_BENCHMARKS "Build benchmarks" OFF)

# Custom project options
set(V8PP_PLUGIN_SUFFIX ${CMAKE_SHARED_MODULE_SUFFIX} CACHE STRING "v8pp plugin filename suffix")
option(V8_COMPRESS_POINTERS "Use new V8 ABI with V8_COMPRESS_POINTERS and V8_31BIT_SMIS_ON_64BIT_ARCH" ON)
option(V8_ENABLE_SANDBOX "Enable sandboxing in V8" OFF)

if(BUILD_SHARED_LIBS AND WIN32)
	set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS true)
endif()

# put all binaries into the output dir
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

add_subdirectory(v8pp)

if(BUILD_TESTING)
	enable_testing()
	add_subdirectory(plugins)
	add_subdirectory(test)
endif()

if(BUILD_BENCHMARKS)
	add_subdirectory(bench)
endif()

if(BUILD_DOCUMENTATION)
	add_subdirectory(docs)
endif()
