#include "v8pp/version.hpp"
#include "v8pp/config.hpp"

namespace v8pp {

V8PP_IMPL char const* version()
{
	return V8PP_VERSION;
}

V8PP_IMPL unsigned version_major()
{
	return V8PP_VERSION_MAJOR;
}

V8PP_IMPL unsigned version_minor()
{
	return V8PP_VERSION_MINOR;
}

V8PP_IMPL unsigned version_patch()
{
	return V8PP_VERSION_PATCH;
}

V8PP_IMPL char const* build_options()
{
#define V8PP_BUILD_OPTION(name) #name "=" V8PP_STRINGIZE(name) " "
	return V8PP_BUILD_OPTION(V8PP_ISOLATE_DATA_SLOT) V8PP_BUILD_OPTION(V8PP_HEADER_ONLY) V8PP_BUILD_OPTION(V8PP_PLUGIN_INIT_PROC_NAME)
		V8PP_BUILD_OPTION(V8PP_PLUGIN_SUFFIX)
#ifdef V8_COMPRESS_POINTERS
			V8PP_BUILD_OPTION(V8_COMPRESS_POINTERS)
#endif
#ifdef V8_ENABLE_SANDBOX
				V8PP_BUILD_OPTION(V8_ENABLE_SANDBOX)
#endif
					;
#undef V8PP_BUILD_OPTION
}

} // namespace v8pp
