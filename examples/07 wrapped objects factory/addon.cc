#include "addon.hpp"
#include "myobject.h"
#include <v8pp/function.hpp>
#include <v8pp/object.hpp>

namespace {

v8::Local<v8::Object> create_object(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	return v8pp::class_<MyObject>::create_object(args.GetIsolate(), args);
}

bool bind_addon(v8::Isolate* isolate, v8::Local<v8::Object>, v8::Local<v8::Object> module)
{
	v8pp::class_<MyObject> binding(isolate);
	binding.function("plusOne", &MyObject::plus_one);
	auto const fn = v8pp::wrap_function(isolate, "exports", &create_object);
	return !fn.IsEmpty() && v8pp::set_option(isolate, module, "exports", fn);
}

} // namespace

extern "C" NODE_MODULE_EXPORT void NODE_MODULE_INITIALIZER(
	v8::Local<v8::Object> exports, v8::Local<v8::Value> module, v8::Local<v8::Context> context)
{
	example::initialize<bind_addon>(exports, module, context);
}
