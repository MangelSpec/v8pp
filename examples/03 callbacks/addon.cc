#include "addon.hpp"
#include <v8pp/call_v8.hpp>
#include <v8pp/function.hpp>
#include <v8pp/object.hpp>
#include <v8pp/throw_ex.hpp>

namespace {

void run_callback(v8::Isolate* isolate, v8::Local<v8::Value> callback)
{
	if (!callback->IsFunction())
	{
		v8pp::throw_type_error(isolate, "expected a callback function");
		return;
	}
	v8pp::call_v8(isolate, callback.As<v8::Function>(), isolate->GetCurrentContext()->Global(), "hello world");
}

bool bind_addon(v8::Isolate* isolate, v8::Local<v8::Object>, v8::Local<v8::Object> module)
{
	auto const fn = v8pp::wrap_function(isolate, "exports", &run_callback);
	return !fn.IsEmpty() && v8pp::set_option(isolate, module, "exports", fn);
}

} // namespace

extern "C" NODE_MODULE_EXPORT void NODE_MODULE_INITIALIZER(
	v8::Local<v8::Object> exports, v8::Local<v8::Value> module, v8::Local<v8::Context> context)
{
	example::initialize<bind_addon>(exports, module, context);
}
