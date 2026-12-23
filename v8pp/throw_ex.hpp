#pragma once

#include <string_view>

#include "v8pp/v8_compat.hpp"

#include "v8pp/config.hpp"

namespace v8pp {

using exception_ctor = decltype(v8::Exception::Error); // assuming all Exception ctors have the same type
constexpr bool exception_ctor_with_options = V8_MAJOR_VERSION > 11 || (V8_MAJOR_VERSION == 11 && V8_MINOR_VERSION >= 9);

v8::Local<v8::Value> throw_ex(v8::Isolate* isolate, std::string_view message, exception_ctor ctor = v8::Exception::Error,
	v8::Local<v8::Value> exception_options = {});

v8::Local<v8::Value> throw_error(v8::Isolate* isolate, std::string_view message, v8::Local<v8::Value> exception_options = {});

v8::Local<v8::Value> throw_range_error(v8::Isolate* isolate, std::string_view message, v8::Local<v8::Value> exception_options = {});

v8::Local<v8::Value> throw_reference_error(v8::Isolate* isolate, std::string_view message, v8::Local<v8::Value> exception_options = {});

v8::Local<v8::Value> throw_syntax_error(v8::Isolate* isolate, std::string_view message, v8::Local<v8::Value> exception_options = {});

v8::Local<v8::Value> throw_type_error(v8::Isolate* isolate, std::string_view message, v8::Local<v8::Value> exception_options = {});

namespace detail {

// A nested operation can fail through both V8 and C++. Preserve the script
// exception on every exit, including unwinding to the outer callback.
struct rethrow_scope
{
	explicit rethrow_scope(v8::Isolate* isolate) : caught(isolate) {}
	~rethrow_scope()
	{
		if (caught.HasCaught())
		{
			caught.ReThrow();
		}
	}
	rethrow_scope(rethrow_scope const&) = delete;
	rethrow_scope& operator=(rethrow_scope const&) = delete;

	v8::TryCatch caught;
};

inline void throw_unknown_exception(v8::Isolate* isolate, v8::TryCatch& try_catch)
{
	if (!try_catch.HasCaught())
	{
		throw_ex(isolate, "Unknown native exception");
	}
}

} // namespace detail

} // namespace v8pp

#if V8PP_HEADER_ONLY
#include "v8pp/throw_ex.ipp"
#endif
