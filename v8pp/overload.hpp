#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "v8pp/call_from_v8.hpp"
#include "v8pp/function.hpp"
#include "v8pp/native_dispatch.hpp"
#include "v8pp/ptr_traits.hpp"
#include "v8pp/throw_ex.hpp"
#include "v8pp/utility.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp {

/// Compile-time overload selector for free functions
template<typename Sig>
constexpr auto overload(Sig* f) -> Sig*
{
	return f;
}

/// Compile-time overload selector for member function pointers
template<typename MemFn>
requires std::is_member_function_pointer_v<MemFn>
constexpr MemFn overload(MemFn f)
{
	return f;
}

/// Tag to detect overload_entry types
template<typename T>
struct is_overload_entry : std::false_type
{
};

/// An overload entry bundling one function, optionally with defaults
template<typename F, typename Defaults = void>
struct overload_entry
{
	F func;
};

template<typename F, typename... Defs>
struct overload_entry<F, defaults<Defs...>>
{
	F func;
	defaults<Defs...> defs;
};

template<typename F, typename D>
struct is_overload_entry<overload_entry<F, D>> : std::true_type
{
};

/// Helper: wrap a function with defaults into an overload_entry
template<typename F, typename... Defs>
auto with_defaults(F&& func, defaults<Defs...> defs)
{
	using F_type = std::decay_t<F>;
	return overload_entry<F_type, defaults<Defs...>>{ std::forward<F>(func), std::move(defs) };
}

} // namespace v8pp

namespace v8pp::detail {

/// Compute min/max JS arg counts for one overload entry
template<typename Entry>
struct overload_arg_range;

template<typename F>
struct overload_arg_range<overload_entry<F, void>>
{
	static constexpr size_t offset = is_first_arg_isolate<F> ? 1 : 0;
	using traits = call_from_v8_traits<F, offset>;
	static constexpr size_t max_args = traits::arg_count;
	static constexpr size_t num_defaults = 0;
	static constexpr size_t min_args = traits::template required_arg_count<>;
};

template<typename F, typename... Defs>
struct overload_arg_range<overload_entry<F, defaults<Defs...>>>
{
	static constexpr size_t offset = is_first_arg_isolate<F> ? 1 : 0;
	using traits = call_from_v8_traits<F, offset>;
	static constexpr size_t max_args = traits::arg_count;
	static constexpr size_t num_defaults = sizeof...(Defs);
	static_assert(num_defaults <= max_args, "More defaults than function parameters");
	static constexpr size_t min_args = traits::template required_arg_count<max_args - num_defaults>;
};

/// Check if a V8 value is valid for a given C++ arg type using convert::is_valid
template<typename ArgType, typename Traits>
bool arg_type_matches(v8::Isolate* isolate, v8::Local<v8::Value> value)
{
	using T = std::remove_cvref_t<ArgType>;
	using U = std::remove_cv_t<std::remove_pointer_t<T>>;
	if constexpr (is_wrapped_class<U>::value)
	{
		return !value.IsEmpty() && value->IsObject() && class_<U, Traits>::unwrap_object(isolate, value) != nullptr;
	}
	else if constexpr (is_shared_ptr<T>::value)
	{
		using element_type = std::remove_cv_t<typename T::element_type>;
		return !value.IsEmpty() && value->IsObject() && class_<element_type, shared_ptr_traits>::unwrap_object(isolate, value) != nullptr;
	}
	else
	{
		return convert<T>::is_valid(isolate, value);
	}
}

/// Check provided JS args against a function's expected types.
/// Uses compile-time index sequence for all possible args, skips unprovided ones at runtime.
template<typename F, typename Traits, size_t Offset, size_t DefaultsStart, size_t... Indices>
bool check_arg_types(
	auto const& check, v8::FunctionCallbackInfo<v8::Value> const& args, size_t provided_count, std::index_sequence<Indices...>)
{
	using traits = call_from_v8_traits<F, Offset>;
	auto matches = [&]<size_t Index>()
	{
		if (Index >= provided_count || (Index >= DefaultsStart && args[Index]->IsUndefined()))
		{
			return true;
		}
		// A user-defined is_valid may return false after a throwing property trap.
		bool const valid = arg_type_matches<typename traits::template arg_type<Index + Offset>, Traits>(args.GetIsolate(), args[Index]);
		check();
		return valid;
	};
	return (matches.template operator()<Indices>() && ...);
}

/// Check if JS args match a function's expected types (arity already validated)
template<typename F, typename Traits, size_t NumDefaults = 0>
bool overload_types_match(auto const& check, v8::FunctionCallbackInfo<v8::Value> const& args, size_t arg_count)
{
	constexpr size_t offset = is_first_arg_isolate<F> ? 1 : 0;
	using traits = call_from_v8_traits<F, offset>;

	if constexpr (traits::arg_count == 0)
	{
		return true;
	}
	else
	{
		return arg_count == 0 ||
			check_arg_types<F, Traits, offset, traits::arg_count - NumDefaults>(
				check, args, arg_count, std::make_index_sequence<traits::arg_count>{});
	}
}

// Constructor results belong to the registration transaction. Check the
// conversion before calling the factory, then let wrap_object publish or undo it.
template<typename F>
struct checked_factory
{
	F& func;
	conversion_guard const& guard;

	void check_conversion() const { guard.callback.check_conversion(guard.caught); }

	template<typename... Args>
	decltype(auto) operator()(Args&&... args) const
	{
		check_conversion();
		return std::invoke(func, std::forward<Args>(args)...);
	}
};

template<typename F, size_t Offset>
struct call_from_v8_traits<checked_factory<F>, Offset> : call_from_v8_traits<F, Offset>
{
};

template<typename Traits, typename F, typename Defaults>
auto call_ctor_entry(overload_entry<F, Defaults>& entry, v8::FunctionCallbackInfo<v8::Value> const& args, conversion_guard const& guard)
{
	static_assert(
		!std::is_member_function_pointer_v<F>, "Constructor factory must be a free function or callable, not a member function pointer");
	if constexpr (std::is_void_v<Defaults>)
	{
		return call_from_v8<Traits, true>(checked_factory{ entry.func, guard }, args);
	}
	else
	{
		return call_from_v8<Traits, true>(checked_factory{ entry.func, guard }, args, entry.defs);
	}
}

/// Holds a set of overload entries
template<typename... Entries>
struct overload_set
{
	static constexpr bool has_members = (std::is_member_function_pointer_v<decltype(Entries::func)> || ...);
	std::tuple<Entries...> entries;
};

v8::Local<v8::Object> overload_receiver(v8::Isolate* isolate, v8::Local<v8::Object> receiver);

/// V8 callback that dispatches to the matching overload (first-match-wins)
template<typename Traits, typename OverloadSet>
void forward_overloaded_function(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	v8::Isolate* isolate = args.GetIsolate();
	v8::HandleScope scope(isolate);
	v8::TryCatch try_catch(isolate);
	try
	{
		native_dispatch_scope dispatch(isolate);
		external_data::pin callback(args.Data());
		auto& set = callback.get<OverloadSet>();
		size_t const arg_count = args.Length();
		conversion_guard guard{ callback, try_catch };
		if constexpr (OverloadSet::has_members)
		{
			// Even a rejected probe can change a delegate's prototype before a later member matches.
			guard.wrapper = overload_receiver(isolate, args.This());
		}
		auto check = [&]
		{
			callback.check_conversion(try_catch);
			if constexpr (OverloadSet::has_members)
			{
				if (!guard.wrapper.IsEmpty() && guard.retirements != callback.retirements() &&
					overload_receiver(isolate, guard.wrapper).IsEmpty())
				{
					throw std::runtime_error("native receiver was retired during overload selection");
				}
			}
		};

		std::string errors;
		auto try_entry = [&]<typename F, typename Defaults>(overload_entry<F, Defaults>& entry)
		{
			using range = overload_arg_range<overload_entry<F, Defaults>>;
			if (arg_count < range::min_args || arg_count > range::max_args ||
				!overload_types_match<F, Traits, range::num_defaults>(check, args, arg_count))
			{
				return false;
			}

			try
			{
				return invoke_function<Traits, F, true>(args, guard, entry.func,
					[&](auto adapted, auto&... objects)
					{
						if constexpr (std::is_void_v<Defaults>)
						{
							call_from_v8<Traits, true>(std::move(adapted), args, objects...);
						}
						else
						{
							call_from_v8<Traits, true>(std::move(adapted), args, entry.defs, objects...);
						}
					});
			}
			catch (argument_conversion_error const& ex)
			{
				// Only a conversion mismatch permits fallback. Preserve script exceptions.
				check();
				if (!errors.empty())
				{
					errors += "; ";
				}
				errors += ex.what();
				return false;
			}
		};

		bool const matched = std::apply([&](auto&... entries) { return (try_entry(entries) || ...); }, set.entries);
		if (!matched)
		{
			std::string msg = "No matching overload for " + std::to_string(arg_count) + " argument(s)";
			if (!errors.empty())
			{
				msg += ". Tried: " + errors;
			}
			throw std::runtime_error(msg);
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
		throw_unknown_exception(isolate, try_catch);
	}
	if (try_catch.HasCaught())
	{
		try_catch.ReThrow();
	}
}

/// Helper: wrap a plain callable into overload_entry<F, void>
template<typename F>
auto make_overload_entry(F&& func)
{
	if constexpr (is_overload_entry<std::decay_t<F>>::value)
	{
		return std::forward<F>(func);
	}
	else
	{
		return overload_entry<std::decay_t<F>, void>{ std::forward<F>(func) };
	}
}

template<typename Traits, typename... Funcs>
v8::Local<v8::FunctionTemplate> wrap_class_overload_template(v8::Isolate* isolate, external_data::group* owner, Funcs&&... funcs)
{
	using Set = overload_set<decltype(make_overload_entry(std::forward<Funcs>(funcs)))...>;
	Set set{ std::make_tuple(make_overload_entry(std::forward<Funcs>(funcs))...) };
	return v8::FunctionTemplate::New(isolate, &forward_overloaded_function<Traits, Set>, external_data::set(isolate, std::move(set), owner),
		v8::Local<v8::Signature>(), 0, v8::ConstructorBehavior::kAllow, v8::SideEffectType::kHasSideEffect);
}

} // namespace v8pp::detail

namespace v8pp {

/// Wrap multiple overloaded functions into a single V8 function template
template<typename Traits = raw_ptr_traits, typename... Funcs>
v8::Local<v8::FunctionTemplate> wrap_overload_template(v8::Isolate* isolate, Funcs&&... funcs)
{
	return detail::wrap_class_overload_template<Traits>(isolate, nullptr, std::forward<Funcs>(funcs)...);
}

/// Wrap multiple overloaded functions into a single V8 function
template<typename Traits = raw_ptr_traits, typename... Funcs>
v8::Local<v8::Function> wrap_overload(v8::Isolate* isolate, std::string_view name, Funcs&&... funcs)
{
	using Set = detail::overload_set<decltype(detail::make_overload_entry(std::forward<Funcs>(funcs)))...>;
	Set set{ std::make_tuple(detail::make_overload_entry(std::forward<Funcs>(funcs))...) };
	v8::Local<v8::Function> fn;
	if (!v8::Function::New(isolate->GetCurrentContext(), &detail::forward_overloaded_function<Traits, Set>,
			detail::external_data::set(isolate, std::move(set)), 0, v8::ConstructorBehavior::kAllow, v8::SideEffectType::kHasSideEffect)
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

} // namespace v8pp
