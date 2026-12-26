#pragma once

#include <cstdint>
#include <type_traits>

#include "v8pp/v8_compat.hpp"

// V8 10+ supports Fast API callbacks, but some distributions (e.g. Ubuntu libv8-dev)
// ship V8 10+ without the v8-fast-api-calls.h header. Guard on both version and header.
#if V8_MAJOR_VERSION >= 10 && __has_include(<v8-fast-api-calls.h>)
#include <v8-fast-api-calls.h>
#define V8PP_HAS_FAST_API_HEADER 1
#if (V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)) && defined(V8_TARGET_ARCH_X64) && \
	defined(V8_HOST_ARCH_X64) && defined(V8_TARGET_ARCH_64_BIT) && !defined(V8_ENABLE_DIRECT_HANDLE)
#define V8PP_HAS_FAST_NUMERIC_CALLS 1
#endif
#endif

namespace v8pp {

namespace detail {

template<typename T>
inline constexpr bool is_fast_integer = std::is_same_v<T, int32_t> || std::is_same_v<T, uint32_t>;

template<typename F>
inline constexpr bool is_fast_numeric_function = false;

template<typename R, typename... Args>
inline constexpr bool is_fast_numeric_function<R (*)(Args...) noexcept> =
	is_fast_integer<R> && (sizeof...(Args) == 1 || sizeof...(Args) == 2) && (is_fast_integer<Args> && ...);

template<typename T, typename Signature>
inline constexpr bool is_fast_reader = false;

template<typename T, typename R>
inline constexpr bool is_fast_reader<T, R (T::*)() const noexcept> = is_fast_integer<R>;

/// Check if T is a supported Fast API return type
/// V8 10.x supports: void, bool, int32_t, uint32_t, float, double
template<typename T>
constexpr bool is_fast_return_type_v = std::is_void_v<T> || std::is_same_v<T, bool> || std::is_same_v<T, int32_t> ||
	std::is_same_v<T, uint32_t> || std::is_same_v<T, float> || std::is_same_v<T, double>;

/// Check if T is a supported Fast API argument type
/// V8 10.x supports: bool, int32_t, uint32_t, int64_t, uint64_t, float, double
template<typename T>
constexpr bool is_fast_arg_type_v = std::is_same_v<T, bool> || std::is_same_v<T, int32_t> || std::is_same_v<T, uint32_t> ||
	std::is_same_v<T, int64_t> || std::is_same_v<T, uint64_t> || std::is_same_v<T, float> || std::is_same_v<T, double>;

/// Check if a function signature is Fast API compatible
template<typename F>
struct is_fast_api_compatible : std::false_type
{
};

template<typename R, typename... Args>
struct is_fast_api_compatible<R (*)(Args...)> : std::bool_constant<is_fast_return_type_v<R> && (is_fast_arg_type_v<Args> && ...)>
{
};

template<typename R, typename... Args>
struct is_fast_api_compatible<R (*)(Args...) noexcept> : is_fast_api_compatible<R (*)(Args...)>
{
};

template<typename R, typename C, typename... Args>
struct is_fast_api_compatible<R (C::*)(Args...)> : is_fast_api_compatible<R (*)(Args...)>
{
};

template<typename R, typename C, typename... Args>
struct is_fast_api_compatible<R (C::*)(Args...) const> : is_fast_api_compatible<R (*)(Args...)>
{
};

template<typename R, typename C, typename... Args>
struct is_fast_api_compatible<R (C::*)(Args...) noexcept> : is_fast_api_compatible<R (*)(Args...)>
{
};

template<typename R, typename C, typename... Args>
struct is_fast_api_compatible<R (C::*)(Args...) const noexcept> : is_fast_api_compatible<R (*)(Args...)>
{
};

} // namespace detail

/// Tag to detect fast_function types
template<typename T>
struct is_fast_function : std::false_type
{
};

/// Compile-time Fast API function wrapper.
/// Wraps a function pointer as a non-type template parameter. The binding
/// uses checked dispatch so it can authenticate receivers and retire callbacks.
/// Usage: module.function("add", v8pp::fast_fn<&add>);
template<auto FuncPtr>
struct fast_function
{
	using func_type = decltype(FuncPtr);
	static constexpr func_type ptr = FuncPtr;
	static constexpr bool compatible = detail::is_fast_api_compatible<func_type>::value;
};

template<auto FuncPtr>
struct is_fast_function<fast_function<FuncPtr>> : std::true_type
{
};

/// Variable template for convenient use
template<auto FuncPtr>
inline constexpr fast_function<FuncPtr> fast_fn{};

} // namespace v8pp
