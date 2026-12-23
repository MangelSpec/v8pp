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
