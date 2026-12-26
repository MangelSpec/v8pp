# benchmark target

add_executable(v8pp_bench
	main.cpp
	bench.hpp
	bench_convert.cpp
	bench_call.cpp
	bench_class.cpp
	bench_property.cpp
	bench_property_scale.cpp
)

if(V8PP_HEADER_ONLY)
	target_sources(v8pp_bench PRIVATE ${PROJECT_SOURCE_DIR}/v8pp/context.cpp)
endif()

v8pp_target_defaults(v8pp_bench)
target_link_libraries(v8pp_bench PRIVATE v8pp)

if(BUILD_TESTING)
	get_property(_v8pp_tests DIRECTORY "${PROJECT_SOURCE_DIR}/test" PROPERTY TESTS)
	if("v8pp_test" IN_LIST _v8pp_tests)
		foreach(ownership IN ITEMS raw shared)
			foreach(binding IN ITEMS var snapshot)
				add_test(NAME v8pp_binding_${ownership}_${binding}
					COMMAND v8pp_bench --binding-scale 10000 mixed shuffled value ${ownership} ${binding})
				set_tests_properties(v8pp_binding_${ownership}_${binding} PROPERTIES
					PASS_REGULAR_EXPRESSION "10000,mixed,shuffled,value,1000000,2,7,511402400,"
					LABELS "binding-correctness")
			endforeach()
		endforeach()
	endif()
endif()
