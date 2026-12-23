# Based on https://raw.githubusercontent.com/nicehash/cpp-ethereum/master/cmake/Findv8.cmake
#
# Find the v8 includes and library
#
# This module defines
#  V8_INCLUDE_DIRS, where to find header, etc.
#  V8_LIBRARIES, the libraries needed to use v8.
#  V8_FOUND, If false, do not try to use v8.

if(WIN32)
	if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
		set(ARCH arm64)
	elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
		set(ARCH x64)
	else()
		set(ARCH x86)
	endif()

	set(V8_PACKAGE_NAME v8-v${MSVC_TOOLSET_VERSION}-${ARCH})
	set(V8_PACKAGE_DIRS ${PROJECT_BINARY_DIR} ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/packages)

	message(STATUS "Looking for ${V8_PACKAGE_NAME} in ${V8_PACKAGE_DIRS}")
	foreach(V8_PACKAGE_DIR ${V8_PACKAGE_DIRS})
		file(GLOB V8_NUGET_PACKAGES LIST_DIRECTORIES TRUE "${V8_PACKAGE_DIR}/${V8_PACKAGE_NAME}.*")
		set(V8_NUGET_DEV_DIR)
		foreach(package IN LISTS V8_NUGET_PACKAGES)
			if(IS_DIRECTORY "${package}")
				list(APPEND V8_NUGET_DEV_DIR "${package}")
			endif()
		endforeach()
		if(V8_NUGET_DEV_DIR)
			break()
		endif()
	endforeach()

	if (NOT V8_NUGET_DEV_DIR)
		message(FATAL_ERROR "Not found ${V8_PACKAGE_NAME} in ${V8_PACKAGE_DIRS}")
	else()
		list(SORT V8_NUGET_DEV_DIR COMPARE NATURAL)
		list(GET V8_NUGET_DEV_DIR -1 V8_NUGET_DEV_DIR_LAST)
		set(V8_NUGET_DEV_DIR ${V8_NUGET_DEV_DIR_LAST})
		message(STATUS "Found V8 ${V8_NUGET_DEV_DIR}")
	endif()

	string(REPLACE "/v8-v" "/v8.redist-v" V8_NUGET_BIN_DIR "${V8_NUGET_DEV_DIR}")

	# Keep headers, import libraries and runtime DLLs from the same package.
	# An unrelated V8_ROOT may point to a monolith with a different ABI.
	set(V8_INCLUDE_DIRS "${V8_NUGET_DEV_DIR}/include")
	if(NOT EXISTS "${V8_INCLUDE_DIRS}/v8.h")
		message(FATAL_ERROR "Missing V8 headers in ${V8_INCLUDE_DIRS}")
	endif()
	set(V8_LIB "${V8_NUGET_DEV_DIR}/lib/Release/v8.dll.lib")
	set(V8_LIBPLATFORM "${V8_NUGET_DEV_DIR}/lib/Release/v8_libplatform.dll.lib")
	if(CMAKE_CONFIGURATION_TYPES)
		foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
			if(config STREQUAL "Debug")
				set(package_config Debug)
			else()
				set(package_config Release)
			endif()
			file(COPY "${V8_NUGET_BIN_DIR}/lib/${package_config}/" DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${config}")
		endforeach()
	elseif(CMAKE_BUILD_TYPE STREQUAL "Debug")
		file(COPY "${V8_NUGET_BIN_DIR}/lib/Debug/" DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
	else()
		file(COPY "${V8_NUGET_BIN_DIR}/lib/Release/" DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
	endif()
else()
	find_path(V8_INCLUDE_DIRS PATH_SUFFIXES v8 NAMES v8.h)
	find_library(V8_LIB NAMES v8)
	find_library(V8_LIBPLATFORM NAMES v8_libplatform)
endif()

# handle the QUIETLY and REQUIRED arguments and set V8_FOUND to TRUE
# if all listed variables are TRUE, hide their existence from configuration view
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(V8 DEFAULT_MSG V8_INCLUDE_DIRS V8_LIB V8_LIBPLATFORM)
mark_as_advanced(V8_INCLUDE_DIRS V8_LIB)

if(V8_FOUND)
	add_library(V8::v8 SHARED IMPORTED)
	add_library(V8::libplatform SHARED IMPORTED)
	if(WIN32)
		target_compile_definitions(V8::v8 INTERFACE "$<$<CONFIG:Debug>:V8_ENABLE_CHECKS>")
		set_target_properties(V8::v8 PROPERTIES
			IMPORTED_IMPLIB "${V8_LIB}" IMPORTED_LOCATION "${V8_NUGET_BIN_DIR}/lib/Release/v8.dll"
			IMPORTED_IMPLIB_DEBUG "${V8_NUGET_DEV_DIR}/lib/Debug/v8.dll.lib" IMPORTED_LOCATION_DEBUG "${V8_NUGET_BIN_DIR}/lib/Debug/v8.dll")
		set_target_properties(V8::libplatform PROPERTIES
			IMPORTED_IMPLIB "${V8_LIBPLATFORM}" IMPORTED_LOCATION "${V8_NUGET_BIN_DIR}/lib/Release/v8_libplatform.dll"
			IMPORTED_IMPLIB_DEBUG "${V8_NUGET_DEV_DIR}/lib/Debug/v8_libplatform.dll.lib" IMPORTED_LOCATION_DEBUG "${V8_NUGET_BIN_DIR}/lib/Debug/v8_libplatform.dll")
	else()
		set_target_properties(V8::v8 PROPERTIES IMPORTED_LOCATION ${V8_LIB})
		set_target_properties(V8::libplatform PROPERTIES IMPORTED_LOCATION ${V8_LIBPLATFORM})
	endif()
	target_include_directories(V8::v8 INTERFACE ${V8_INCLUDE_DIRS})
	target_include_directories(V8::libplatform INTERFACE ${V8_INCLUDE_DIRS})
	target_link_libraries(V8::v8 INTERFACE V8::libplatform)

	if(NOT TARGET V8::V8)
		add_library(V8::V8 INTERFACE IMPORTED)
		target_link_libraries(V8::V8 INTERFACE V8::v8)
	endif()
endif()
