# Shared by the CMake build and the checked-in Visual Studio solution.
set(V8PP_VERSION_MAJOR 3)
set(V8PP_VERSION_MINOR 0)
set(V8PP_VERSION_PATCH 0)
set(V8PP_VERSION "${V8PP_VERSION_MAJOR}.${V8PP_VERSION_MINOR}.${V8PP_VERSION_PATCH}")

option(V8PP_HEADER_ONLY "Header-only library" OFF)
option(V8PP_PRETTIFY_TYPENAMES "Use prettier names for registered classes" ON)
option(V8PP_ENABLE_DISPATCH_DIAGNOSTICS "Count native binding dispatch operations" OFF)
option(V8PP_ENABLE_MANAGED_WRAPPERS "Enable opt-in managed wrappers with the pinned Windows x64 V8 monolith" OFF)
set(V8PP_ISOLATE_DATA_SLOT 0 CACHE STRING "Isolate data slot for v8pp shared data")
set(V8PP_MANAGED_WRAPPERS_DATA_SLOT 1 CACHE STRING "Isolate data slot reserved by v8pp managed isolates")
set(V8PP_PLUGIN_INIT_PROC_NAME "v8pp_module_init" CACHE STRING "v8pp plugin initialization procedure name")

# Keep generated slot literals valid in both CMake and Visual Studio builds.
# The headers check their upper bounds against the selected V8 SDK.
if(NOT V8PP_ISOLATE_DATA_SLOT MATCHES "^(0|[1-9][0-9]*)$")
	message(FATAL_ERROR "V8PP_ISOLATE_DATA_SLOT must be a non-negative decimal integer without leading zeros.")
endif()
if(V8PP_ENABLE_MANAGED_WRAPPERS)
	if(NOT V8PP_MANAGED_WRAPPERS_DATA_SLOT MATCHES "^(0|[1-9][0-9]*)$"
		OR V8PP_MANAGED_WRAPPERS_DATA_SLOT STREQUAL V8PP_ISOLATE_DATA_SLOT)
		message(FATAL_ERROR "V8PP_MANAGED_WRAPPERS_DATA_SLOT must be a non-negative decimal integer without leading zeros, distinct from V8PP_ISOLATE_DATA_SLOT.")
	endif()
endif()

if(CMAKE_SCRIPT_MODE_FILE)
	if(WIN32)
		set(V8PP_PLUGIN_SUFFIX ".dll")
	else()
		set(V8PP_PLUGIN_SUFFIX ".so")
	endif()
	configure_file("${CMAKE_CURRENT_LIST_DIR}/../v8pp/config.hpp.in" "${V8PP_CONFIG_FILE}" @ONLY)
endif()
