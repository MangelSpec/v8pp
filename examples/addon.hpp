#pragma once

#include <cstdio>
#include <exception>
#include <node.h>

#include <v8pp/class.hpp>
#include <v8pp/throw_ex.hpp>

namespace example {

// The examples export Node's versioned initializer so later workers can reload
// a resident library without relying on its static constructors running again.
// Each example owns its bindings for the lifetime of one Node environment.
template<auto Bind>
void initialize(v8::Local<v8::Object> exports, v8::Local<v8::Value> module, v8::Local<v8::Context> context)
{
	auto* isolate = context->GetIsolate();
	node::AddEnvironmentCleanupHook(
		isolate,
		[](void* data)
		{
			auto* current = static_cast<v8::Isolate*>(data);
			v8::HandleScope scope(current);
			// Node enters the environment context for cleanup. These examples load no plugins.
			try
			{
				v8pp::dispose_bindings(current);
			}
			catch (...)
			{
				// JavaScript execution is disabled during environment teardown.
				std::fputs("Could not dispose addon bindings\n", stderr);
			}
		},
		isolate);

	v8::TryCatch caught(isolate);
	try
	{
		if (!Bind(isolate, exports, module.As<v8::Object>()) && !caught.HasCaught())
		{
			v8pp::throw_error(isolate, "Could not register addon exports");
		}
	}
	catch (std::exception const& error)
	{
		if (!caught.HasCaught())
		{
			v8pp::throw_error(isolate, error.what());
		}
	}
	catch (...)
	{
		if (!caught.HasCaught())
		{
			v8pp::throw_error(isolate, "Could not initialize addon");
		}
	}
	if (caught.HasCaught())
	{
		caught.ReThrow();
	}
}

} // namespace example
