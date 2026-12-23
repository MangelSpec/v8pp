# sample plugin targets

if(BUILD_SHARED_LIBS)
	foreach(plugin IN ITEMS console file)
		add_library(${plugin} MODULE ${plugin}.cpp initialize.hpp)
		v8pp_target_defaults(${plugin})
		set_target_properties(${plugin} PROPERTIES PREFIX "" SUFFIX "${V8PP_PLUGIN_SUFFIX}")
		target_link_libraries(${plugin} PRIVATE v8pp)
	endforeach()
endif()
