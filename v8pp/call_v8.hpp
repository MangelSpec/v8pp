#pragma once

#include <array>
#include <utility>

#include "v8pp/convert.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp {

/// Call a V8 function, converting C++ arguments to v8::Value arguments
/// @param isolate V8 isolate instance
/// @param func  V8 function to call
/// @param recv V8 object used as `this` in the function
/// @param args...  C++ arguments to convert to JS arguments using to_v8
template<typename... Args>
v8::Local<v8::Value> call_v8(v8::Isolate* isolate, v8::Local<v8::Function> func, v8::Local<v8::Value> recv, Args&&... args)
{
	v8::EscapableHandleScope scope(isolate);

	std::array<v8::Local<v8::Value>, sizeof...(Args)> v8_args{ detail::checked_local<v8::Value>(
		to_v8(isolate, std::forward<Args>(args)))... };

	v8::Local<v8::Value> result;
	if (!func->Call(isolate->GetCurrentContext(), recv, static_cast<int>(v8_args.size()), v8_args.data()).ToLocal(&result))
	{
		return {};
	}

	return scope.Escape(result);
}

} // namespace v8pp
