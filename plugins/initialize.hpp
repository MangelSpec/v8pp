#pragma once

#include <exception>

#include <v8pp/throw_ex.hpp>

namespace v8pp::example {

// Keep native exceptions inside the module that created them.
inline v8::Local<v8::Value> initialize(v8::Isolate* isolate, v8::Local<v8::Value> (*init)(v8::Isolate*)) noexcept
{
	v8::TryCatch caught(isolate);
	try
	{
		auto exports = init(isolate);
		if (!caught.HasCaught())
		{
			return exports;
		}
	}
	catch (std::exception const& error)
	{
		if (!caught.HasCaught())
		{
			throw_error(isolate, error.what());
		}
	}
	catch (...)
	{
		detail::throw_unknown_exception(isolate, caught);
	}
	caught.ReThrow();
	return {};
}

} // namespace v8pp::example
