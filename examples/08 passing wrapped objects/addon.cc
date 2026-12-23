#include "addon.hpp"
#include "myobject.h"
#include <v8pp/module.hpp>

namespace {

v8::Local<v8::Object> create_object(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	return v8pp::class_<MyObject>::create_object(args.GetIsolate(), args);
}

bool bind_addon(v8::Isolate* isolate, v8::Local<v8::Object> exports, v8::Local<v8::Object>)
{
	v8pp::class_<MyObject> binding(isolate);
	v8pp::module addon(isolate);
	addon.class_("MyObject", binding)
		.function("createObject", &create_object)
		.function("add", [](MyObject const& a, MyObject const& b) { return a.value() + b.value(); });
	return exports->SetPrototype(isolate->GetCurrentContext(), addon.new_instance()).FromMaybe(false);
}

} // namespace

extern "C" NODE_MODULE_EXPORT void NODE_MODULE_INITIALIZER(
	v8::Local<v8::Object> exports, v8::Local<v8::Value> module, v8::Local<v8::Context> context)
{
	example::initialize<bind_addon>(exports, module, context);
}
