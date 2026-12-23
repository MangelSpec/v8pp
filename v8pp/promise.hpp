#pragma once

#include <stdexcept>
#include <string_view>
#include <type_traits>

#include "v8pp/v8_compat.hpp"

#include "v8pp/convert.hpp"
#include "v8pp/throw_ex.hpp"

namespace v8pp {

namespace detail {

inline v8::Global<v8::Promise::Resolver> new_promise_resolver(v8::Isolate* isolate)
{
	v8::HandleScope scope(isolate);
	v8::Local<v8::Promise::Resolver> resolver;
	if (!v8::Promise::Resolver::New(isolate->GetCurrentContext()).ToLocal(&resolver))
	{
		throw std::runtime_error("could not create promise resolver");
	}
	return v8::Global<v8::Promise::Resolver>(isolate, resolver);
}

inline void resolve_promise(v8::Isolate* isolate, v8::Local<v8::Promise::Resolver> resolver, v8::Local<v8::Value> value)
{
	if (value.IsEmpty())
	{
		throw std::invalid_argument("cannot resolve a promise with an empty handle");
	}
	if (!resolver->Resolve(isolate->GetCurrentContext(), value).FromMaybe(false))
	{
		throw std::runtime_error("could not resolve promise");
	}
}

inline void reject_promise(v8::Isolate* isolate, v8::Global<v8::Promise::Resolver> const& resolver, v8::Local<v8::Value> value)
{
	if (value.IsEmpty())
	{
		throw std::invalid_argument("cannot reject a promise with an empty handle");
	}
	if (!resolver.Get(isolate)->Reject(isolate->GetCurrentContext(), value).FromMaybe(false))
	{
		throw std::runtime_error("could not reject promise");
	}
}

} // namespace detail

/// Synchronous promise wrapper around v8::Promise::Resolver.
/// Resolve, reject and destroy on the isolate's thread before isolate disposal.
/// Empty handles are invalid. Pass v8::Undefined(isolate) for JS undefined.
///
/// Usage:
///   v8pp::promise<int> make_value(v8::Isolate* isolate) {
///       v8pp::promise<int> p(isolate);
///       p.resolve(42);
///       return p;
///   }
///   module.function("makeValue", &make_value);
template<typename T>
class promise
{
public:
	explicit promise(v8::Isolate* isolate) : isolate_(isolate), resolver_(detail::new_promise_resolver(isolate)) {}

	promise(promise const&) = delete;
	promise& operator=(promise const&) = delete;

	promise(promise&&) = default;
	promise& operator=(promise&&) = default;
	~promise() = default;

	/// Resolve the promise with a C++ value (converted to V8 via convert<T>)
	void resolve(T const& value)
	{
		// A user conversion can reenter JavaScript and move this promise.
		auto* isolate = isolate_;
		v8::HandleScope scope(isolate);
		auto resolver = resolver_.Get(isolate);
		detail::rethrow_scope errors(isolate);
		auto converted = v8pp::to_v8(isolate, value);
		if (!errors.caught.HasCaught())
		{
			detail::resolve_promise(isolate, resolver, converted);
		}
	}

	/// Reject the promise with an error message (creates a JS Error)
	void reject(std::string_view message)
	{
		v8::HandleScope scope(isolate_);
		detail::reject_promise(isolate_, resolver_, v8::Exception::Error(v8pp::to_v8(isolate_, message)));
	}

	/// Reject the promise with a raw V8 value
	void reject(v8::Local<v8::Value> value)
	{
		v8::HandleScope scope(isolate_);
		detail::reject_promise(isolate_, resolver_, value);
	}

	/// Get the underlying v8::Promise (the "thenable" JS object)
	v8::Local<v8::Promise> get_promise() const
	{
		v8::EscapableHandleScope scope(isolate_);
		v8::Local<v8::Promise::Resolver> resolver = to_local(isolate_, resolver_);
		return scope.Escape(resolver->GetPromise());
	}

	v8::Isolate* isolate() const { return isolate_; }

private:
	v8::Isolate* isolate_;
	v8::Global<v8::Promise::Resolver> resolver_;
};

/// Specialization for void promises (signal-only, no value)
template<>
class promise<void>
{
public:
	explicit promise(v8::Isolate* isolate) : isolate_(isolate), resolver_(detail::new_promise_resolver(isolate)) {}

	promise(promise const&) = delete;
	promise& operator=(promise const&) = delete;

	promise(promise&&) = default;
	promise& operator=(promise&&) = default;
	~promise() = default;

	/// Resolve the void promise (with undefined)
	void resolve()
	{
		v8::HandleScope scope(isolate_);
		detail::resolve_promise(isolate_, resolver_.Get(isolate_), v8::Undefined(isolate_));
	}

	/// Reject the promise with an error message (creates a JS Error)
	void reject(std::string_view message)
	{
		v8::HandleScope scope(isolate_);
		detail::reject_promise(isolate_, resolver_, v8::Exception::Error(v8pp::to_v8(isolate_, message)));
	}

	/// Reject the promise with a raw V8 value
	void reject(v8::Local<v8::Value> value)
	{
		v8::HandleScope scope(isolate_);
		detail::reject_promise(isolate_, resolver_, value);
	}

	/// Get the underlying v8::Promise (the "thenable" JS object)
	v8::Local<v8::Promise> get_promise() const
	{
		v8::EscapableHandleScope scope(isolate_);
		v8::Local<v8::Promise::Resolver> resolver = to_local(isolate_, resolver_);
		return scope.Escape(resolver->GetPromise());
	}

	v8::Isolate* isolate() const { return isolate_; }

private:
	v8::Isolate* isolate_;
	v8::Global<v8::Promise::Resolver> resolver_;
};

// Exclude promise<T> from is_wrapped_class so the convert system doesn't
// try to unwrap it as a bound C++ class
template<typename T>
struct is_wrapped_class<promise<T>> : std::false_type
{
};

/// convert<promise<T>> — to_v8 returns the JS promise object
template<typename T>
struct convert<promise<T>>
{
	using from_type = promise<T>;
	using to_type = v8::Local<v8::Promise>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsPromise(); }

	static to_type to_v8(v8::Isolate*, promise<T> const& value) { return value.get_promise(); }
};

} // namespace v8pp
