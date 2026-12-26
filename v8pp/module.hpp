#pragma once

#include <concepts>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

#include "v8pp/function.hpp"
#include "v8pp/overload.hpp"
#include "v8pp/property.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp {

template<typename T, typename Traits>
class class_;

/// Binds a module in the current isolate. Its local object template borrows
/// the creating handle scope and must be used before that scope exits.
class module
{
public:
	/// Create new module in the specified V8 isolate
	explicit module(v8::Isolate* isolate) : isolate_(isolate), obj_(v8::ObjectTemplate::New(isolate)) {}

	/// Create new module in the specified V8 isolate for existing ObjectTemplate
	explicit module(v8::Isolate* isolate, v8::Local<v8::ObjectTemplate> obj) : isolate_(isolate), obj_(obj) {}

	~module() = default;
	module(module const&) = delete;
	module& operator=(module const&) = delete;

	module(module&&) = default;
	module& operator=(module&&) = default;

	/// v8::Isolate where the module belongs
	v8::Isolate* isolate() { return isolate_; }

	/// V8 ObjectTemplate implementation
	v8::Local<v8::ObjectTemplate> impl() const { return obj_; }

	/// Set a V8 value in the module with specified name
	template<typename Data>
	module& value(std::string_view name, v8::Local<Data> value)
	{
		if (value.IsEmpty())
		{
			throw std::invalid_argument("cannot bind an empty module value");
		}
		obj_->Set(v8pp::to_v8_name(isolate_, name), value);
		return *this;
	}

	/// Set submodule in the module with specified name
	module& submodule(std::string_view name, v8pp::module& m) { return value(name, m.obj_); }

	/// Set wrapped C++ class in the module with specified name
	template<typename T, typename Traits>
	module& class_(std::string_view name, v8pp::class_<T, Traits>& cl)
	{
		v8::HandleScope scope(isolate_);

		cl.class_function_template()->SetClassName(v8pp::to_v8_name(isolate_, name));
		return value(name, cl.js_function_template());
	}

	/// Set a C++ function in the module with specified name
	template<typename Function, typename Traits = raw_ptr_traits>
	requires detail::is_callable<std::decay_t<Function>>::value
	module& function(std::string_view name, Function&& func, v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
	{
		return value(name, wrap_function_template<Function, Traits>(isolate_, std::forward<Function>(func), side_effect_type));
	}

	/// Set a Fast API C++ function in the module with specified name
	template<auto FuncPtr, typename Traits = raw_ptr_traits>
	module& function(
		std::string_view name, fast_function<FuncPtr>, v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
	{
		return value(name, wrap_function_template<FuncPtr, Traits>(isolate_, fast_function<FuncPtr>{}, side_effect_type));
	}

	/// Set a C++ function with default parameter values in the module
	template<typename Function, typename... Defs, typename Traits = raw_ptr_traits>
	module& function(std::string_view name, Function&& func, v8pp::defaults<Defs...> defs,
		v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
	{
		using Fun = std::decay_t<Function>;
		static_assert(detail::is_callable<Fun>::value, "Function must be callable");
		return value(
			name, wrap_function_template<Function, Traits>(isolate_, std::forward<Function>(func), std::move(defs), side_effect_type));
	}

	/// Set multiple overloaded C++ functions in the module with specified name.
	/// F2 must be callable or an overload_entry (excludes defaults, SideEffectType, etc.)
	template<typename F1, typename F2, typename... Fs, typename Traits = raw_ptr_traits>
	requires(detail::is_callable<std::decay_t<F2>>::value || std::is_member_function_pointer_v<std::decay_t<F2>> ||
		is_overload_entry<std::decay_t<F2>>::value)
	module& function(std::string_view name, F1&& f1, F2&& f2, Fs&&... fs)
	{
		return value(name, wrap_overload_template<Traits>(isolate_, std::forward<F1>(f1), std::forward<F2>(f2), std::forward<Fs>(fs)...));
	}

	/// Borrow a live variable. Const lvalues expose only reads.
	template<typename Variable>
	module& var(char const* name, Variable& var, v8::SideEffectType getter_effect = v8::SideEffectType::kHasSideEffect)
	{
		static_assert(!detail::is_callable<Variable>::value, "Variable must not be callable");
		v8::HandleScope scope(isolate_);

		v8::Local<v8::Name> v8_name = v8pp::to_v8_name(isolate_, name);
		v8::AccessorNameGetterCallback getter = &var_get<Variable>;
		constexpr bool read_only = std::is_const_v<Variable>;
		constexpr auto attributes = read_only ? v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete) : v8::DontDelete;
		detail::accessor_setter_callback setter = nullptr;
		if constexpr (!read_only)
		{
			setter = &var_set<Variable>;
		}
		v8::Local<v8::Value> data = detail::external_data::set(isolate_, std::addressof(var));
		detail::set_native_data_property(obj_, v8_name, getter, setter, data, getter_effect, attributes);
		return *this;
	}

	// Explicit var<const T> would otherwise let a temporary escape through the callback.
	template<typename Variable>
	requires std::is_const_v<Variable>
	module& var(char const*, Variable&&, v8::SideEffectType = v8::SideEffectType::kHasSideEffect) = delete;

	// A temporary can also convert to a reference to its own member.
	template<typename Variable, typename Source>
	requires(std::is_const_v<Variable> && !std::is_lvalue_reference_v<Source>)
	module& var(char const*, Source&&, v8::SideEffectType = v8::SideEffectType::kHasSideEffect) = delete;

	/// Set property in the module with specified name and get/set functions
	template<typename GetFunction, typename SetFunction = detail::none>
	requires(!is_fast_function<std::decay_t<GetFunction>>::value && !std::same_as<std::decay_t<SetFunction>, v8::SideEffectType>)
	module& property(
		char const* name, GetFunction&& get, SetFunction&& set = {}, v8::SideEffectType getter_effect = v8::SideEffectType::kHasSideEffect)
	{
		using Getter = std::decay_t<GetFunction>;
		using Setter = std::decay_t<SetFunction>;

		static_assert(detail::is_callable<Getter>::value, "GetFunction must be callable");
		static_assert(detail::is_callable<Setter>::value || std::same_as<Setter, detail::none>, "SetFunction must be callable");

		v8::HandleScope scope(isolate_);
		v8::Local<v8::Name> v8_name = v8pp::to_v8_name(isolate_, name);
		if constexpr (detail::is_direct_getter<Getter, 0> || detail::is_direct_setter<Setter, 0>)
		{
			using property_type = v8pp::property<Getter, Setter, detail::none, detail::none>;
			v8::AccessorNameGetterCallback getter = property_type::template get<detail::none>;
			detail::accessor_setter_callback setter = property_type::is_readonly ? nullptr : property_type::template set<detail::none>;
			auto data = detail::external_data::set(
				isolate_, property_type(Getter(std::forward<GetFunction>(get)), Setter(std::forward<SetFunction>(set))));

			// Direct callbacks require PropertyCallbackInfo, which V8 only
			// supplies for a native data property.
			detail::set_native_data_property(obj_, v8_name, getter, setter, data, getter_effect);
		}
		else
		{
			auto getter_template = v8::FunctionTemplate::New(isolate_, &detail::forward_function<raw_ptr_traits, Getter>,
				detail::external_data::set(isolate_, Getter(std::forward<GetFunction>(get))), v8::Local<v8::Signature>(), 0,
				v8::ConstructorBehavior::kThrow, getter_effect);
			v8::Local<v8::FunctionTemplate> setter_template;
			if constexpr (!std::same_as<Setter, detail::none>)
			{
				setter_template = v8::FunctionTemplate::New(isolate_, &detail::forward_function<raw_ptr_traits, Setter>,
					detail::external_data::set(isolate_, Setter(std::forward<SetFunction>(set))), v8::Local<v8::Signature>(), 0,
					v8::ConstructorBehavior::kThrow, v8::SideEffectType::kHasSideEffect);
			}
			v8::PropertyAttribute attrs =
				std::same_as<Setter, detail::none> ? v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete) : v8::DontDelete;
			obj_->SetAccessorProperty(v8_name, getter_template, setter_template, attrs);
		}
		return *this;
	}

	template<typename GetFunction>
	requires(!is_fast_function<std::decay_t<GetFunction>>::value)
	module& property(char const* name, GetFunction&& get, v8::SideEffectType getter_effect)
	{
		return property(name, std::forward<GetFunction>(get), detail::none{}, getter_effect);
	}

	/// Set read-only module property with V8 Fast API getter
	template<auto GetPtr>
	module& property(char const* name, fast_function<GetPtr>, v8::SideEffectType getter_effect = v8::SideEffectType::kHasSideEffect)
	{
		v8::HandleScope scope(isolate_);

		v8::Local<v8::Name> v8_name = v8pp::to_v8_name(isolate_, name);
		auto getter_template = wrap_function_template<GetPtr>(isolate_, fast_function<GetPtr>{}, getter_effect);

		obj_->SetAccessorProperty(
			v8_name, getter_template, v8::Local<v8::FunctionTemplate>(), v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete));

		return *this;
	}

	/// Set read/write module property with V8 Fast API getter and slow setter
	template<auto GetPtr, typename SetFunction>
	requires(!is_fast_function<std::decay_t<SetFunction>>::value && !std::same_as<std::decay_t<SetFunction>, v8::SideEffectType>)
	module& property(
		char const* name, fast_function<GetPtr>, SetFunction&& set, v8::SideEffectType getter_effect = v8::SideEffectType::kHasSideEffect)
	{
		using Setter = std::decay_t<SetFunction>;
		static_assert(detail::is_callable<Setter>::value, "SetFunction must be callable");

		v8::HandleScope scope(isolate_);

		v8::Local<v8::Name> v8_name = v8pp::to_v8_name(isolate_, name);
		auto getter_template = wrap_function_template<GetPtr>(isolate_, fast_function<GetPtr>{}, getter_effect);
		auto setter_template = v8::FunctionTemplate::New(isolate_, &detail::forward_function<raw_ptr_traits, Setter>,
			detail::external_data::set(isolate_, Setter(std::forward<SetFunction>(set))), v8::Local<v8::Signature>(), 0,
			v8::ConstructorBehavior::kThrow, v8::SideEffectType::kHasSideEffect);

		obj_->SetAccessorProperty(v8_name, getter_template, setter_template, v8::PropertyAttribute(v8::DontDelete));

		return *this;
	}

	/// Set read/write module property with V8 Fast API getter and setter
	template<auto GetPtr, auto SetPtr>
	module& property(char const* name, fast_function<GetPtr>, fast_function<SetPtr>,
		v8::SideEffectType getter_effect = v8::SideEffectType::kHasSideEffect)
	{
		v8::HandleScope scope(isolate_);

		v8::Local<v8::Name> v8_name = v8pp::to_v8_name(isolate_, name);
		auto getter_template = wrap_function_template<GetPtr>(isolate_, fast_function<GetPtr>{}, getter_effect);
		auto setter_template = wrap_function_template<SetPtr>(isolate_, fast_function<SetPtr>{}, v8::SideEffectType::kHasSideEffect);

		obj_->SetAccessorProperty(v8_name, getter_template, setter_template, v8::PropertyAttribute(v8::DontDelete));

		return *this;
	}

	/// Set another module as a read-only property
	module& const_(std::string_view name, module& m)
	{
		v8::HandleScope scope(isolate_);

		obj_->Set(v8pp::to_v8_name(isolate_, name), m.obj_, v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete));
		return *this;
	}

	/// Set a value convertible to JavaScript as a read-only property
	template<typename Value>
	module& const_(std::string_view name, Value const& value)
	{
		v8::HandleScope scope(isolate_);

		auto const converted = detail::checked_local<v8::Value>(to_v8(isolate_, value));
		obj_->Set(v8pp::to_v8_name(isolate_, name), converted, v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete));
		return *this;
	}

	/// Create a new module instance in V8
	v8::Local<v8::Object> new_instance() { return detail::checked_local(obj_->NewInstance(isolate_->GetCurrentContext())); }

private:
	template<typename Variable>
	static void var_get(v8::Local<v8::Name>, v8::PropertyCallbackInfo<v8::Value> const& info)
	{
		v8::Isolate* isolate = info.GetIsolate();

		v8::TryCatch try_catch(isolate);
		try
		{
			detail::native_dispatch_scope dispatch(isolate);
			detail::external_data::pin callback(info.Data());
			Variable* var = callback.get<Variable*>();
			detail::set_callback_result(callback, info.GetReturnValue(), *var);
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

	template<typename Variable>
	static void var_set(v8::Local<v8::Name>, v8::Local<v8::Value> value, detail::setter_callback_info const& info)
	{
		v8::Isolate* isolate = info.GetIsolate();

		v8::TryCatch try_catch(isolate);
		try
		{
			detail::native_dispatch_scope dispatch(isolate);
			detail::external_data::pin callback(info.Data());
			decltype(auto) converted = v8pp::from_v8<Variable>(isolate, value);
			callback.check_conversion(try_catch);
			*callback.get<Variable*>() = std::forward<decltype(converted)>(converted);
#if V8_MAJOR_VERSION >= 15
			info.GetReturnValue().Set(true);
#endif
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

	v8::Isolate* isolate_;
	v8::Local<v8::ObjectTemplate> obj_;
};

} // namespace v8pp
