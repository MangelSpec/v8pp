#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "v8pp/call_from_v8.hpp"
#include "v8pp/dispatch_diagnostics.hpp"
#include "v8pp/fast_api.hpp"
#include "v8pp/native_dispatch.hpp"
#include "v8pp/ptr_traits.hpp"
#include "v8pp/throw_ex.hpp"
#include "v8pp/utility.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp::detail {

struct class_info;

struct callback_group
{
	struct record final : deferred_destruction
	{
		explicit record(v8::Isolate* isolate) : isolate(isolate) {}
		~record()
		{
			if (destroy)
			{
				destroy(payload);
			}
		}

		v8::Isolate* isolate;
		native_dispatch_state* dispatch = nullptr;
		std::shared_ptr<callback_group> generation;
		std::shared_ptr<callback_group> class_group;
		v8::Global<v8::Object> carrier;
		void (*release)(record*) = nullptr;
		size_t active = 0;
		bool retired = false;
		bool weak_pending = false;
		void* payload = nullptr;
		void (*destroy)(void*) = nullptr;
		alignas(void*) unsigned char inline_payload[sizeof(void*)]{};

		[[nodiscard]] bool live() const noexcept { return generation->live && (!class_group || class_group->live); }
	};

	bool live = true;
	// The class owns this group. Revocation clears the observer before user cleanup can reenter.
	class_info* binding = nullptr;
	std::unordered_set<record*> records;
	v8::Global<v8::ObjectTemplate> carrier_template;
};

class external_data
{
	using group_state = callback_group;
	using record = callback_group::record;
	using unpublished_record = std::unique_ptr<record, void (*)(record*)>;

public:
	class group
	{
	public:
		explicit group(class_info& binding) { state_->binding = &binding; }
		~group();
		group(group const&) = delete;
		group& operator=(group const&) = delete;
		void revoke();
		[[nodiscard]] std::shared_ptr<group_state> const& lifetime() const noexcept { return state_; }

	private:
		friend class external_data;
		std::shared_ptr<group_state> state_ = std::make_shared<group_state>();
	};

	// Data is a private V8 object built at registration. A nulled slot is a
	// JS-owned tombstone which can survive resets without keeping native data.
	class pin
	{
	public:
		explicit pin(v8::Local<v8::Value> data) : record_(static_cast<record*>(aligned_pointer(data.As<v8::Object>(), 0)))
		{
			if (!record_ || !record_->live())
			{
				throw std::runtime_error("native binding has been retired");
			}
			++record_->active;
		}

		~pin()
		{
			if (!--record_->active && record_->retired)
			{
				destroy_record(record_);
			}
		}
		pin(pin const&) = delete;
		pin& operator=(pin const&) = delete;

		template<typename T>
		[[nodiscard]] T& get() const noexcept
		{
			return *static_cast<T*>(record_->payload);
		}
		[[nodiscard]] bool live() const noexcept { return record_->live(); }
		[[nodiscard]] class_info* binding() const noexcept { return record_->class_group ? record_->class_group->binding : nullptr; }
		[[nodiscard]] v8::Isolate* isolate() const noexcept { return record_->isolate; }
		[[nodiscard]] size_t retirements() const noexcept { return record_->dispatch->retirements; }

		void check_conversion(v8::TryCatch const& caught) const
		{
			if (caught.HasCaught() || !live())
			{
				throw std::runtime_error("native binding was retired or argument conversion failed");
			}
		}

	private:
		record* record_;
	};

	class result_scope
	{
	public:
		explicit result_scope(pin const& callback) : previous_(std::exchange(current(), &callback)) {}
		~result_scope() { current() = previous_; }
		result_scope(result_scope const&) = delete;
		result_scope& operator=(result_scope const&) = delete;

		static void check(v8::Isolate* isolate)
		{
			auto const* callback = current();
			if (callback && callback->isolate() == isolate && !callback->live())
			{
				throw std::runtime_error("native binding was retired while returning a wrapped value");
			}
		}

	private:
		static pin const*& current();
		pin const* previous_;
	};

	template<typename T>
	static v8::Local<v8::Value> set(v8::Isolate* isolate, T&& value, group* owner = nullptr)
	{
		using value_type = std::decay_t<T>;
		auto entry = allocate_record(isolate);
		if constexpr (sizeof(value_type) <= sizeof(void*) && alignof(value_type) <= alignof(void*) &&
			std::is_trivially_copyable_v<value_type>)
		{
			entry->payload = std::construct_at(reinterpret_cast<value_type*>(entry->inline_payload), std::forward<T>(value));
		}
		else
		{
			entry->payload = new value_type(std::forward<T>(value));
			entry->destroy = [](void* payload)
			{
				delete static_cast<value_type*>(payload);
			};
		}
		return publish(std::move(entry), owner);
	}

	static void revoke_all(v8::Isolate* isolate);
	static std::vector<std::shared_ptr<void>> take_resources(v8::Isolate* isolate);
	static void retain_resource(v8::Isolate* isolate, std::shared_ptr<void> resource);

private:
	static unpublished_record allocate_record(v8::Isolate* isolate);
	static v8::Local<v8::Value> publish(unpublished_record entry, group* owner);
	static void revoke(group_state& state);
	static void clear(record* entry);
	static void destroy_record(record* entry) noexcept;
	static void weak_clear(v8::WeakCallbackInfo<record> const& info);
	static void weak_dispose(v8::WeakCallbackInfo<record> const& info);
};

// Only valid inside a native_dispatch_scope. It defers release of the owner
// until the callback exits, so getters need neither an owner copy nor a new scope.
template<typename T, typename Traits>
T* borrow_receiver(external_data::pin const& callback, v8::Local<v8::Value> value, v8::Local<v8::Object>* wrapper = nullptr);

struct conversion_guard
{
	external_data::pin const& callback;
	v8::TryCatch const& caught;
	size_t const retirements = callback.retirements();
	v8::Local<v8::Object> wrapper{};

	template<typename T, typename Traits>
	void check() const
	{
		callback.check_conversion(caught);
		if constexpr (!std::same_as<T, none>)
		{
			// A conversion can unregister the receiver, reuse its native address
			// and change a delegate's prototype. Check the original wrapper.
			if (retirements != callback.retirements() && !borrow_receiver<T, Traits>(callback, wrapper))
			{
				throw std::runtime_error("native receiver was retired during conversion");
			}
		}
	}
};

// V8 can write primitive results straight into the return slot. Other
// conversions can publish wrappers and need the active callback generation.
template<typename Converter = void, typename T>
void set_callback_result(external_data::pin const& callback, v8::ReturnValue<v8::Value> result, T&& value)
{
	using value_type = std::remove_cvref_t<T>;
	using converter = std::conditional_t<std::is_void_v<Converter>, convert<value_type>, Converter>;
	if constexpr (std::is_arithmetic_v<value_type> && requires { typename converter::direct_return_type; })
	{
		result.Set(static_cast<typename converter::direct_return_type>(value));
	}
	else
	{
		external_data::result_scope conversion(callback);
		if constexpr (std::is_void_v<Converter>)
		{
			result.Set(to_v8(callback.isolate(), value));
		}
		else
		{
			result.Set(Converter::to_v8(callback.isolate(), std::forward<T>(value)));
		}
	}
}

/// Bundles a callable F with its default parameter values
template<typename F, typename Defaults>
struct function_with_defaults
{
	F func;
	Defaults defs;
};

// Keep implicit argument temporaries (such as a string_view bound to a const
// reference) alive through set_result. A separate std::invoke call ends them early.
template<typename F, typename Traits, typename SetResult>
struct function_with_result
{
	F& func;
	SetResult& set_result;
	conversion_guard const& guard;

	static constexpr bool converts_arguments =
		call_from_v8_traits<F, is_first_arg_isolate<F>>::arg_count != 0 && !is_direct_args<F, is_first_arg_isolate<F>>;

	void check_conversion() const
	{
		if constexpr (std::is_member_function_pointer_v<F>)
		{
			guard.check<std::decay_t<typename function_traits<F>::class_type>, Traits>();
		}
		else
		{
			guard.callback.check_conversion(guard.caught);
		}
	}

	template<typename... Args>
	requires(!std::is_member_function_pointer_v<F>)
	void operator()(Args&&... args) const
	{
		if constexpr (converts_arguments)
		{
			check_conversion();
		}
		if constexpr (std::is_void_v<typename function_traits<F>::return_type>)
		{
			func(std::forward<Args>(args)...);
		}
		else
		{
			set_result(func(std::forward<Args>(args)...));
		}
	}

	template<typename Object, typename... Args>
	requires std::is_member_function_pointer_v<F>
	void operator()(Object& object, Args&&... args) const
	{
		if constexpr (converts_arguments)
		{
			check_conversion();
		}
		if constexpr (std::is_void_v<typename function_traits<F>::return_type>)
		{
			(object.*func)(std::forward<Args>(args)...);
		}
		else
		{
			set_result((object.*func)(std::forward<Args>(args)...));
		}
	}
};

template<typename F, typename Traits, typename SetResult, size_t Offset>
struct call_from_v8_traits<function_with_result<F, Traits, SetResult>, Offset> : call_from_v8_traits<F, Offset>
{
};

// An overload set can continue past a member whose receiver does not match.
template<typename Traits, typename F, bool Overloaded = false, typename Invoke>
auto invoke_function(v8::FunctionCallbackInfo<v8::Value> const& args, conversion_guard guard, F& func, Invoke&& invoke)
{
	using traits = function_traits<F>;
	using return_type = typename traits::return_type;
	auto set_result = [&](auto&& result)
	{
		if constexpr (!std::is_void_v<return_type>)
		{
			using converter = typename call_from_v8_traits<F>::template arg_converter<return_type, Traits>;
			if (!guard.caught.HasCaught())
			{
				set_callback_result<converter>(guard.callback, args.GetReturnValue(), std::forward<decltype(result)>(result));
			}
		}
	};
	using adapter = function_with_result<F, Traits, decltype(set_result)>;
	adapter adapted{ func, set_result, guard };

	if constexpr (std::is_member_function_pointer_v<F>)
	{
		using class_type = std::decay_t<typename traits::class_type>;
		auto* obj = borrow_receiver<class_type, Traits>(guard.callback, Overloaded ? guard.wrapper : args.This(), &guard.wrapper);
		if (!obj)
		{
			if constexpr (Overloaded)
			{
				return false;
			}
			else
			{
				throw std::runtime_error("method called on null instance");
			}
		}
		count_dispatch(&dispatch_counts::checked_member_entries);
		invoke(adapted, *obj);
	}
	else
	{
		invoke(adapted);
	}
	if constexpr (Overloaded)
	{
		return true;
	}
}

template<typename Traits, typename F>
void forward_function(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	static_assert(is_callable<F>::value || std::is_member_function_pointer_v<F>, "required callable F");

	v8::Isolate* isolate = args.GetIsolate();
	v8::HandleScope scope(isolate);
	v8::TryCatch try_catch(isolate);
	try
	{
		native_dispatch_scope dispatch(isolate);
		external_data::pin callback(args.Data());
		auto& func = callback.get<F>();
		invoke_function<Traits, F>(args, { callback, try_catch }, func,
			[&](auto adapted, auto&... obj) { call_from_v8<Traits>(std::move(adapted), args, obj...); });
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

/// V8 callback adapter for functions with default parameter values
template<typename Traits, typename F, typename Defaults>
void forward_function_with_defaults(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	static_assert(is_callable<F>::value || std::is_member_function_pointer_v<F>, "required callable F");

	v8::Isolate* isolate = args.GetIsolate();
	v8::HandleScope scope(isolate);
	v8::TryCatch try_catch(isolate);
	try
	{
		native_dispatch_scope dispatch(isolate);
		external_data::pin callback(args.Data());
		auto& bundle = callback.get<function_with_defaults<F, Defaults>>();
		// A const defaults reference selects the defaults overload of call_from_v8.
		auto const& defs = bundle.defs;
		invoke_function<Traits, F>(args, { callback, try_catch }, bundle.func,
			[&](auto adapted, auto&... obj) { call_from_v8<Traits>(std::move(adapted), args, defs, obj...); });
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

/// Wrap C++ function into new V8 function template
template<typename F, typename Traits = raw_ptr_traits>
v8::Local<v8::FunctionTemplate> wrap_function_template(v8::Isolate* isolate, F&& func,
	v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect, detail::external_data::group* owner = nullptr)
{
	using F_type = std::decay_t<F>;
	return v8::FunctionTemplate::New(isolate, &detail::forward_function<Traits, F_type>,
		detail::external_data::set(isolate, std::forward<F>(func), owner), v8::Local<v8::Signature>(), 0, v8::ConstructorBehavior::kAllow,
		side_effect_type);
}

/// Wrap C++ function with default parameter values into new V8 function template
template<typename F, typename Traits = raw_ptr_traits, typename... Defs>
v8::Local<v8::FunctionTemplate> wrap_function_template(v8::Isolate* isolate, F&& func, v8pp::defaults<Defs...> defs,
	v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect, detail::external_data::group* owner = nullptr)
{
	using F_type = std::decay_t<F>;
	using Defaults = v8pp::defaults<Defs...>;
	using Bundle = detail::function_with_defaults<F_type, Defaults>;
	return v8::FunctionTemplate::New(isolate, &detail::forward_function_with_defaults<Traits, F_type, Defaults>,
		detail::external_data::set(isolate, Bundle{ std::forward<F>(func), std::move(defs) }, owner), v8::Local<v8::Signature>(), 0,
		v8::ConstructorBehavior::kAllow, side_effect_type);
}

/// Wrap C++ function with default parameter values into new V8 function
template<typename F, typename Traits = raw_ptr_traits, typename... Defs>
v8::Local<v8::Function> wrap_function(v8::Isolate* isolate, std::string_view name, F&& func, v8pp::defaults<Defs...> defs,
	v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
{
	using F_type = std::decay_t<F>;
	using Defaults = v8pp::defaults<Defs...>;
	using Bundle = detail::function_with_defaults<F_type, Defaults>;
	v8::Local<v8::Function> fn;
	if (!v8::Function::New(isolate->GetCurrentContext(), &detail::forward_function_with_defaults<Traits, F_type, Defaults>,
			detail::external_data::set(isolate, Bundle{ std::forward<F>(func), std::move(defs) }), 0, v8::ConstructorBehavior::kAllow,
			side_effect_type)
			.ToLocal(&fn))
	{
		return {};
	}
	if (!name.empty())
	{
		fn->SetName(to_v8_name(isolate, name));
	}
	return fn;
}

/// Wrap C++ function into new V8 function
/// An empty name makes the function anonymous.
template<typename F, typename Traits = raw_ptr_traits>
v8::Local<v8::Function> wrap_function(
	v8::Isolate* isolate, std::string_view name, F&& func, v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
{
	using F_type = std::decay_t<F>;
	v8::Local<v8::Function> fn;
	if (!v8::Function::New(isolate->GetCurrentContext(), &detail::forward_function<Traits, F_type>,
			detail::external_data::set(isolate, std::forward<F>(func)), 0, v8::ConstructorBehavior::kAllow, side_effect_type)
			.ToLocal(&fn))
	{
		return {};
	}
	if (!name.empty())
	{
		fn->SetName(to_v8_name(isolate, name));
	}
	return fn;
}

/// Route fast_function through checked dispatch until a V8 fast entry can
/// authenticate the binding, pin its lifetime and adjust a native receiver.
template<auto FuncPtr, typename Traits = raw_ptr_traits>
v8::Local<v8::FunctionTemplate> wrap_function_template(v8::Isolate* isolate, fast_function<FuncPtr>,
	v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect, detail::external_data::group* owner = nullptr)
{
	using F_type = typename fast_function<FuncPtr>::func_type;
#ifdef V8PP_HAS_FAST_API_HEADER
	constexpr auto behavior = fast_function<FuncPtr>::compatible ? v8::ConstructorBehavior::kThrow : v8::ConstructorBehavior::kAllow;
#else
	constexpr auto behavior = v8::ConstructorBehavior::kAllow;
#endif
	return v8::FunctionTemplate::New(isolate, &detail::forward_function<Traits, F_type>,
		detail::external_data::set(isolate, FuncPtr, owner), v8::Local<v8::Signature>(), 0, behavior, side_effect_type);
}

/// Wrap a fast_function into a V8 function (for context global bindings)
template<auto FuncPtr, typename Traits = raw_ptr_traits>
v8::Local<v8::Function> wrap_function(v8::Isolate* isolate, std::string_view name, fast_function<FuncPtr>,
	v8::SideEffectType side_effect_type = v8::SideEffectType::kHasSideEffect)
{
	auto tmpl = wrap_function_template<FuncPtr, Traits>(isolate, fast_function<FuncPtr>{}, side_effect_type);
	v8::Local<v8::Function> fn;
	if (!tmpl->GetFunction(isolate->GetCurrentContext()).ToLocal(&fn))
	{
		return {};
	}
	if (!name.empty())
	{
		fn->SetName(to_v8_name(isolate, name));
	}
	return fn;
}

} // namespace v8pp

#if V8PP_HEADER_ONLY
#include "v8pp/function.ipp"
#endif
