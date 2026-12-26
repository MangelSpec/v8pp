# test target

add_executable(v8pp_test
	main.cpp
	test.hpp
	v8_runtime.hpp
	test_adversarial.cpp
	test_call_from_v8.cpp
	test_call_v8.cpp
	test_class.cpp
	test_context.cpp
	test_context_store.cpp
	test_convert.cpp
	test_fast_api.cpp
	test_function.cpp
	test_gc_stress.cpp
	test_json.cpp
	test_module.cpp
	test_object.cpp
	test_overload.cpp
	test_promise.cpp
	test_property.cpp
	test_symbol.cpp
	test_thread_safety.cpp
	test_ptr_traits.cpp
	test_throw_ex.cpp
	test_type_info.cpp
	test_utility.cpp
)

if(V8PP_HEADER_ONLY)
	target_sources(v8pp_test PRIVATE ${PROJECT_SOURCE_DIR}/v8pp/context.cpp)
endif()

v8pp_target_defaults(v8pp_test)
target_link_libraries(v8pp_test PRIVATE v8pp)

if(WIN32)
	foreach(mode IN ITEMS plain predefined windows_first)
		add_library(v8pp_headers_${mode} OBJECT windows_headers.cpp)
		v8pp_target_warnings(v8pp_headers_${mode})
		set_target_properties(v8pp_headers_${mode} PROPERTIES DISABLE_PRECOMPILE_HEADERS ON UNITY_BUILD OFF)
		target_link_libraries(v8pp_headers_${mode} PRIVATE v8pp)
		add_dependencies(v8pp_header_checks v8pp_headers_${mode})
	endforeach()
	target_compile_definitions(v8pp_headers_predefined PRIVATE NOMINMAX=1 WIN32_LEAN_AND_MEAN=1)
	target_compile_definitions(v8pp_headers_windows_first PRIVATE V8PP_TEST_WINDOWS_FIRST)
endif()

set(_isolated_v8_runtime ON)
if(WIN32 AND BUILD_SHARED_LIBS)
	set(_plugin_test_v8_lib "${CUSTOM_V8_LIB_PATH_ABS}")
	if(NOT _plugin_test_v8_lib)
		set(_plugin_test_v8_lib "${CUSTOM_V8_LIB_PATH}")
	endif()
	if(V8PP_V8_LIBRARY_TYPE STREQUAL "STATIC_LIBRARY" OR _plugin_test_v8_lib MATCHES "v8_monolith[.]lib$")
		set(_isolated_v8_runtime OFF)
		message(STATUS "Skipping shared v8pp runtime tests: the Windows V8 monolith links separate V8 runtimes into the executable and DLLs.")
	endif()
endif()

if(_isolated_v8_runtime)
	add_test(NAME v8pp_test COMMAND v8pp_test --version --run-tests)
	file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/throw.js" CONTENT "throw new Error('test runner failure');\n")
	add_test(NAME v8pp_script_failure COMMAND v8pp_test "${CMAKE_CURRENT_BINARY_DIR}/throw.js")
	set_tests_properties(v8pp_script_failure PROPERTIES WILL_FAIL TRUE)
	if(TARGET console)
		add_dependencies(v8pp_test console file)
		target_compile_definitions(v8pp_test PRIVATE "V8PP_TEST_CONSOLE_PLUGIN=\"$<TARGET_FILE:console>\"")
		add_test(NAME v8pp_js_test COMMAND ${CMAKE_COMMAND}
			"-DRUNNER=$<TARGET_FILE:v8pp_test>" "-DPLUGIN_DIR=$<TARGET_FILE_DIR:console>"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/run_scripts.cmake")
	endif()
endif()
