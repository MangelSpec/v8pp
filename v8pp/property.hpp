#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include "v8pp/convert.hpp"
#include "v8pp/function.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp::detail {

template<typename F, typename T, typename U = typename call_from_v8_traits<F>::template arg_type<0>>
inline constexpr bool function_with_object =
	std::is_member_function_pointer_v<F> || (std::is_lvalue_reference_v<U> && std::is_base_of_v<T, std::remove_cvref_t<U>>);

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_getter = CallTraits::arg_count == 0 + Offset && !std::same_as<typename function_traits<F>::return_type, void>;

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_direct_getter =
	CallTraits::arg_count == 2 + Offset && std::is_convertible_v<typename CallTraits::template arg_type<0 + Offset>, v8::Local<v8::Name>> &&
	std::same_as<typename CallTraits::template arg_type<1 + Offset>, v8::PropertyCallbackInfo<v8::Value> const&> &&
	std::same_as<typename function_traits<F>::return_type, void>;

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_isolate_getter =
	CallTraits::arg_count == 1 + Offset && is_first_arg_isolate<F, Offset> && !std::same_as<typename function_traits<F>::return_type, void>;

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_setter = CallTraits::arg_count == 1 + Offset;

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_direct_setter =
	CallTraits::arg_count == 3 + Offset && std::is_convertible_v<typename CallTraits::template arg_type<0 + Offset>, v8::Local<v8::Name>> &&
	std::same_as<typename CallTraits::template arg_type<1 + Offset>, v8::Local<v8::Value>> &&
	(std::same_as<typename CallTraits::template arg_type<2 + Offset>, setter_callback_info const&> ||
		std::same_as<typename CallTraits::template arg_type<2 + Offset>, v8::PropertyCallbackInfo<void> const&>) &&
	std::same_as<typename function_traits<F>::return_type, void>;

template<typename F, size_t Offset, typename CallTraits = call_from_v8_traits<F>>
inline constexpr bool is_isolate_setter = CallTraits::arg_count == 2 + Offset && is_first_arg_isolate<F, Offset>;

template<typename Get, typename... ObjArg>
void property_get(Get& getter, v8::Local<v8::Name> name, v8::PropertyCallbackInfo<v8::Value> const& info,
	external_data::pin const& callback, v8::TryCatch& caught, ObjArg&... obj)
{
	constexpr size_t offset = sizeof...(ObjArg) == 0 || std::is_member_function_pointer_v<Get> ? 0 : 1;

	v8::Isolate* isolate = info.GetIsolate();

	if constexpr (is_direct_getter<Get, offset>)
	{
		(void)isolate;
		(void)caught;
		external_data::result_scope conversion(callback);
		std::invoke(getter, obj..., name, info);
	}
	else if constexpr (is_isolate_getter<Get, offset>)
	{
		(void)name;
		decltype(auto) result = std::invoke(getter, obj..., isolate);
		if (!caught.HasCaught())
		{
			set_callback_result(callback, info.GetReturnValue(), result);
		}
	}
	else if constexpr (is_getter<Get, offset>)
	{
		(void)name;
		decltype(auto) result = std::invoke(getter, obj...);
		if (!caught.HasCaught())
		{
			set_callback_result(callback, info.GetReturnValue(), result);
		}
	}
	else
	{
		(void)getter;
		(void)name;
		(void)info;
		(void)isolate;
	}
}

// Both V8 accessor APIs convert values before invoking a typed setter.
template<typename SetClass, typename Traits, typename Set>
void set_typed_property(Set& setter, v8::Local<v8::Object> receiver, v8::Local<v8::Value> value, conversion_guard guard)
{
	constexpr size_t offset = std::same_as<SetClass, none> || std::is_member_function_pointer_v<Set> ? 0 : 1;
	constexpr bool with_isolate = is_isolate_setter<Set, offset>;
	static_assert(with_isolate || is_setter<Set, offset>, "Expected a typed property setter");
	using value_type = typename call_from_v8_traits<Set>::template arg_type<offset + with_isolate>;
	auto* isolate = guard.callback.isolate();
	auto convert_and_set = [&](auto&... obj)
	{
		decltype(auto) converted = v8pp::from_v8<value_type>(isolate, value);
		guard.check<SetClass, Traits>();
		if constexpr (with_isolate)
		{
			std::invoke(setter, obj..., isolate, std::forward<decltype(converted)>(converted));
		}
		else
		{
			std::invoke(setter, obj..., std::forward<decltype(converted)>(converted));
		}
	};
	if constexpr (std::same_as<SetClass, none>)
	{
		convert_and_set();
	}
	else
	{
		auto* obj = borrow_receiver<SetClass, Traits>(guard.callback, receiver, &guard.wrapper);
		if (!obj)
		{
			throw std::runtime_error("setting property on non-existent C++ object");
		}
		convert_and_set(*obj);
	}
}

template<typename Property, typename Traits, typename GetClass>
void property_get(v8::Local<v8::Name> name, v8::PropertyCallbackInfo<v8::Value> const& info)
{
	v8::Isolate* isolate = info.GetIsolate();
	v8::TryCatch try_catch(isolate);
	try
	{
		native_dispatch_scope dispatch(isolate);
		external_data::pin callback(info.Data());
		auto& property = callback.get<Property>();
		if constexpr (std::same_as<GetClass, none>)
		{
			property_get(property.getter, name, info, callback, try_catch);
		}
		else
		{
			auto* obj = borrow_receiver<GetClass, Traits>(callback, property_receiver(info));
			if (!obj)
			{
				throw std::runtime_error("accessing property on non-existent C++ object");
			}
			property_get(property.getter, name, info, callback, try_catch, *obj);
		}
	}
	catch (std::exception const& ex)
	{
		if (!try_catch.HasCaught())
		{
			throw_ex(isolate, ex.what());
		}
	}
	catch (...)
	{
		detail::throw_unknown_exception(isolate, try_catch);
	}
	if (try_catch.HasCaught())
	{
		try_catch.ReThrow();
	}
}

template<typename Property, typename Traits, typename Set, typename SetClass>
void property_set(v8::Local<v8::Name> name, v8::Local<v8::Value> value, setter_callback_info const& info)
{
	v8::Isolate* isolate = info.GetIsolate();
	v8::TryCatch try_catch(isolate);
	try
	{
		native_dispatch_scope dispatch(isolate);
		external_data::pin callback(info.Data());
		auto& property = callback.get<Property>();
		constexpr size_t offset = std::same_as<SetClass, none> || std::is_member_function_pointer_v<Set> ? 0 : 1;
		if constexpr (!is_direct_setter<Set, offset>)
		{
			set_typed_property<SetClass, Traits>(property.setter, property_receiver(info), value, { callback, try_catch });
#if V8_MAJOR_VERSION >= 15
			if (!try_catch.HasCaught())
			{
				info.GetReturnValue().Set(true);
			}
#endif
		}
		else if constexpr (std::same_as<SetClass, none>)
		{
			std::invoke(property.setter, name, value, info);
		}
		else
		{
			auto* obj = borrow_receiver<SetClass, Traits>(callback, property_receiver(info));
			if (!obj)
			{
				throw std::runtime_error("setting property on non-existent C++ object");
			}
			std::invoke(property.setter, *obj, name, value, info);
		}
	}
	catch (std::exception const& ex)
	{
		if (!try_catch.HasCaught())
		{
			throw_ex(isolate, ex.what());
		}
	}
	catch (...)
	{
		detail::throw_unknown_exception(isolate, try_catch);
	}
	if (try_catch.HasCaught())
	{
		try_catch.ReThrow();
	}
}

} // namespace v8pp::detail

namespace v8pp {

/// Property with get and set functions
template<typename Get, typename Set, typename GetClass, typename SetClass>
struct property final
{
	Get getter;
	Set setter;

	static constexpr bool is_readonly = false;

	property() = default;
	property(Get&& getter, Set&& setter) : getter(std::move(getter)), setter(std::move(setter)) {}

	template<typename Traits>
	static void get(v8::Local<v8::Name> name, v8::PropertyCallbackInfo<v8::Value> const& info)
	{
		detail::property_get<property, Traits, GetClass>(name, info);
	}

	template<typename Traits>
	static void set(v8::Local<v8::Name> name, v8::Local<v8::Value> value, detail::setter_callback_info const& info)
	{
		detail::property_set<property, Traits, Set, SetClass>(name, value, info);
	}
};

/// Read-only property class specialization for get only method
template<typename Get, typename GetClass>
struct property<Get, detail::none, GetClass, detail::none> final
{
	Get getter;

	static constexpr bool is_readonly = true;

	property() = default;
	property(Get&& getter, detail::none) : getter(std::move(getter)) {}

	template<typename Traits>
	static void get(v8::Local<v8::Name> name, v8::PropertyCallbackInfo<v8::Value> const& info)
	{
		detail::property_get<property, Traits, GetClass>(name, info);
	}

	template<typename Traits>
	static void set(v8::Local<v8::Name> name, v8::Local<v8::Value>, detail::setter_callback_info const& info)
	{
		if (!info.ShouldThrowOnError())
		{
#if V8_MAJOR_VERSION >= 15
			info.GetReturnValue().Set(false);
#endif
			return;
		}

		auto* isolate = info.GetIsolate();
		v8::Local<v8::String> key;
		// Symbol conversion leaves a pending TypeError. Propagate it directly to V8.
		if (name->ToString(isolate->GetCurrentContext()).ToLocal(&key))
		{
			isolate->ThrowException(v8::String::Concat(isolate, v8pp::to_v8(isolate, "read-only property "), key));
		}
	}
};

} // namespace v8pp
