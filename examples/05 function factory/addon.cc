#include "addon.hpp"
#include <v8pp/function.hpp>
#include <v8pp/object.hpp>

namespace {

v8::Local<v8::Function> create_function(v8::Isolate* isolate)
{
	return v8pp::wrap_function(isolate, "theFunction", [] { return "hello world"; });
}

bool bind_addon(v8::Isolate* isolate, v8::Local<v8::Object>, v8::Local<v8::Object> module)
{
	auto const fn = v8pp::wrap_function(isolate, "exports", &create_function);
	return !fn.IsEmpty() && v8pp::set_option(isolate, module, "exports", fn);
}

} // namespace

extern "C" NODE_MODULE_EXPORT void NODE_MODULE_INITIALIZER(
	v8::Local<v8::Object> exports, v8::Local<v8::Value> module, v8::Local<v8::Context> context)
{
	example::initialize<bind_addon>(exports, module, context);
}
