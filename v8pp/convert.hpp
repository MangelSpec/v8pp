#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <ratio>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "v8pp/dispatch_diagnostics.hpp"
#include "v8pp/ptr_traits.hpp"
#include "v8pp/string_utils.hpp"
#include "v8pp/throw_ex.hpp"
#include "v8pp/utility.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp {

template<typename T, typename Traits>
class class_;

template<typename T>
struct is_wrapped_class;

// typed_array_trait specializations (requires V8 types)
namespace detail {
template<>
struct typed_array_trait<uint8_t>
{
	using type = v8::Uint8Array;
};
template<>
struct typed_array_trait<int8_t>
{
	using type = v8::Int8Array;
};
template<>
struct typed_array_trait<uint16_t>
{
	using type = v8::Uint16Array;
};
template<>
struct typed_array_trait<int16_t>
{
	using type = v8::Int16Array;
};
template<>
struct typed_array_trait<uint32_t>
{
	using type = v8::Uint32Array;
};
template<>
struct typed_array_trait<int32_t>
{
	using type = v8::Int32Array;
};
template<>
struct typed_array_trait<float>
{
	using type = v8::Float32Array;
};
template<>
struct typed_array_trait<double>
{
	using type = v8::Float64Array;
};
template<>
struct typed_array_trait<int64_t>
{
	using type = v8::BigInt64Array;
};
template<>
struct typed_array_trait<uint64_t>
{
	using type = v8::BigUint64Array;
};
} // namespace detail

struct invalid_argument : std::invalid_argument
{
	invalid_argument(v8::Isolate* isolate, v8::Local<v8::Value> value, char const* expected_type);
};

struct runtime_error : std::runtime_error
{
	runtime_error(v8::Isolate* isolate, v8::Local<v8::Value> value, char const* message);
};

namespace detail {

// Returning a container of Local handles must keep its elements rooted in the
// caller's scope. A nested HandleScope can release only temporary handles.
template<typename T>
inline constexpr bool contains_local_handle_v = false;

template<typename T>
inline constexpr bool contains_local_handle_v<v8::Local<T>> = true;

template<typename T>
requires(sequence<T> || set_like<T> || is_array<T>::value || is_optional<T>::value)
inline constexpr bool contains_local_handle_v<T> = contains_local_handle_v<typename T::value_type>;

template<mapping T>
inline constexpr bool contains_local_handle_v<T> =
	contains_local_handle_v<typename T::key_type> || contains_local_handle_v<typename T::mapped_type>;

template<typename K, typename V>
inline constexpr bool contains_local_handle_v<std::pair<K, V>> = contains_local_handle_v<K> || contains_local_handle_v<V>;

template<typename... Ts>
inline constexpr bool contains_local_handle_v<std::tuple<Ts...>> = (contains_local_handle_v<Ts> || ...);

template<typename... Ts>
inline constexpr bool contains_local_handle_v<std::variant<Ts...>> = (contains_local_handle_v<Ts> || ...);

struct caller_handle_scope
{
	explicit caller_handle_scope(v8::Isolate*) noexcept {}
};

template<typename T>
using conversion_handle_scope = std::conditional_t<contains_local_handle_v<T>, caller_handle_scope, v8::HandleScope>;

template<typename T>
v8::Local<T> checked_local(v8::MaybeLocal<T> value)
{
	v8::Local<T> result;
	if (!value.ToLocal(&result))
	{
		throw std::runtime_error("JavaScript conversion failed");
	}
	return result;
}

inline void checked_property(v8::Maybe<bool> result)
{
	if (!result.FromMaybe(false))
	{
		throw std::runtime_error("JavaScript property creation failed");
	}
}

// Bound temporary roots and individual V8 backing store requests. Only dense
// containers know the exact output length before the first conversion.
class array_builder
{
public:
	static constexpr uint32_t max_size = (std::numeric_limits<uint32_t>::max)();
	static constexpr std::size_t buffered_capacity = 1024 * 1024 / sizeof(v8::Local<v8::Value>);
	static constexpr std::size_t dense_capacity = 16 * 1024 * 1024 / sizeof(v8::Local<v8::Value>);

	explicit array_builder(v8::Isolate* isolate)
		: isolate_(isolate)
		, scope_(isolate)
		, errors_(isolate)
#ifdef V8_ENABLE_DIRECT_HANDLE
		, overflow_(isolate)
#endif
	{
	}

	[[nodiscard]] bool failed() const { return errors_.caught.HasCaught(); }

	template<typename Member, typename Owner, typename Item>
	v8::Local<v8::Value> map_member(Member Owner::* member, Item&& item) const
	{
		using type = std::remove_cvref_t<Item>;
		if constexpr (std::same_as<Owner, type> || std::is_base_of_v<Owner, type> || std::is_reference_v<std::unwrap_reference_t<type>>)
		{
			return std::invoke(member, std::forward<Item>(item));
		}
		else
		{
			// A proxy can produce a temporary owner. Keep it through the handle copy.
			decltype(auto) owner = *std::forward<Item>(item);
			if (failed())
			{
				return {};
			}
			return std::invoke(member, std::forward<decltype(owner)>(owner));
		}
	}

	// Defer allocation until the output exceeds the stack buffer, including when mapping skips items.
	void reserve_hint(std::size_t count) noexcept
	{
		if (count > elements_.size())
		{
			reserved_capacity_ = count < buffered_capacity ? count : buffered_capacity;
		}
	}

	// Each input produces one checked value. Run conversions outside V8's array
	// constructor so scripts in custom converters keep their microtask checkpoints.
	template<typename T, typename Project>
	void append_dense(T* data, std::size_t count, Project const& project)
	{
		if (failed())
		{
			return;
		}
		auto const buffered = (std::min)(count, dense_capacity);
		auto* output = elements_.data();
		if (buffered > elements_.size())
		{
			overflow_.resize(buffered);
			output = overflow_.data();
		}
		for (std::size_t i = 0; i < buffered; ++i)
		{
			output[i] = project(data[i]);
			if (failed())
			{
				return;
			}
		}
		size_ = static_cast<uint32_t>(buffered);
		if (size_ < count)
		{
			append_contiguous(data + size_, count - size_, project);
		}
	}

	template<typename T, typename Project>
	void append_contiguous(T* data, std::size_t count, Project const& project)
	{
		if (failed())
		{
			return;
		}
		for (std::size_t i = 0; i < count; ++i)
		{
			auto const value = project(data[i]);
			if (failed())
			{
				return;
			}
			if (!value.IsEmpty())
			{
				append(value);
			}
		}
	}

	// Lazy iterators may run JavaScript during any operation, including cleanup.
	template<typename Iterator, typename Sentinel, typename Project>
	void append_iterators(Iterator& current, Sentinel& end, Project const& project)
	{
		while (!failed() && current != end)
		{
			if (failed())
			{
				return;
			}
			v8::Local<v8::Value> value;
			{
				decltype(auto) item = *current;
				if (failed())
				{
					return;
				}
				value = project(std::forward<decltype(item)>(item));
			}
			if (failed())
			{
				return;
			}
			if (!value.IsEmpty())
			{
				append(value);
			}
			++current;
		}
	}

	[[nodiscard]] v8::Local<v8::Array> finish()
	{
		if (failed())
		{
			return {};
		}
		if (array_.IsEmpty())
		{
			array_ = v8::Array::New(isolate_, overflow_.empty() ? elements_.data() : overflow_.data(), static_cast<int>(size_));
		}
		return scope_.Escape(array_);
	}

private:
	void append(v8::Local<v8::Value> value)
	{
		if (size_ < elements_.size())
		{
			elements_[size_] = value;
		}
		else if (size_ < overflow_.size())
		{
			overflow_[size_] = value;
		}
		else
		{
			append_slow(value);
		}
		++size_;
	}

	void append_slow(v8::Local<v8::Value> value)
	{
		if (size_ < buffered_capacity)
		{
			if (!overflow_.empty())
			{
				reserved_capacity_ = reserved_capacity_ < buffered_capacity / 2 ? reserved_capacity_ * 2 : buffered_capacity;
			}
			overflow_.reserve(reserved_capacity_);
			overflow_.resize(reserved_capacity_);
			if (size_ == elements_.size())
			{
				for (std::size_t i = 0; i < elements_.size(); ++i)
				{
					overflow_[i] = elements_[i];
				}
			}
			overflow_[size_] = value;
			return;
		}
		if (size_ == max_size)
		{
			throw std::length_error("Array exceeds the JavaScript length limit");
		}
		if (array_.IsEmpty())
		{
			array_ = v8::Array::New(isolate_, overflow_.data(), static_cast<int>(overflow_.size()));
			context_ = isolate_->GetCurrentContext();
		}
		checked_property(array_->CreateDataProperty(context_, size_, value));
	}

	v8::Isolate* isolate_;
	v8::EscapableHandleScope scope_;
	rethrow_scope errors_;
	std::array<v8::Local<v8::Value>, 128> elements_;
	std::size_t reserved_capacity_ = elements_.size() * 2;
#ifdef V8_ENABLE_DIRECT_HANDLE
	// Off-stack direct handles need V8's registered root allocator.
	v8::LocalVector<v8::Value> overflow_;
#else
	std::vector<v8::Local<v8::Value>> overflow_;
#endif
	v8::Local<v8::Array> array_;
	v8::Local<v8::Context> context_;
	uint32_t size_ = 0;
};

template<typename Container>
v8::Local<v8::Array> container_to_array(v8::Isolate* isolate, Container const& value)
{
	array_builder elements(isolate);
	std::uintmax_t const size = value.size();
	if (elements.failed())
	{
		return {};
	}
	constexpr int max_size = (std::numeric_limits<int>::max)();
	if (size > max_size)
	{
		throw std::runtime_error("Invalid array length: actual " + std::to_string(size) + " exceeds maximal " + std::to_string(max_size));
	}

	auto const count = static_cast<std::size_t>(size);
	auto const project = [isolate, &elements](auto&& raw) -> v8::Local<v8::Value>
	{
		using item_type = typename Container::value_type;
		item_type const& item = std::forward<decltype(raw)>(raw);
		if constexpr (!std::same_as<std::remove_cvref_t<decltype(raw)>, item_type>)
		{
			// A proxy can throw while converting to the declared element type.
			if (elements.failed())
			{
				return {};
			}
		}
		return checked_local<v8::Value>(convert<item_type>::to_v8(isolate, item));
	};

	if constexpr (std::ranges::contiguous_range<Container const> && std::ranges::sized_range<Container const>)
	{
		elements.append_dense(std::ranges::data(value), count, project);
	}
	else
	{
		elements.reserve_hint(count);
		auto current = value.begin();
		if (elements.failed())
		{
			return {};
		}
		auto end = value.end();
		elements.append_iterators(current, end, project);
	}
	return elements.finish();
}

template<typename T>
inline constexpr bool is_local_value = false;

template<std::derived_from<v8::Value> T>
inline constexpr bool is_local_value<v8::Local<T>> = true;

// V8 treats a negative length as a request to read a null-terminated string.
[[nodiscard]] inline int checked_string_length(std::size_t length)
{
	if (length > static_cast<std::size_t>(v8::String::kMaxLength))
	{
		throw std::length_error("String exceeds the V8 length limit");
	}
	return static_cast<int>(length);
}

} // namespace detail

// converter specializations for string types
template<typename String>
requires detail::is_string<String>::value
struct convert<String, void>
{
	using Char = typename String::value_type;
	using Traits = typename String::traits_type;

	static_assert(sizeof(Char) <= sizeof(uint16_t), "only UTF-8 and UTF-16 strings are supported");

	// A string that converts to Char const*
	struct convertible_string : std::basic_string<Char, Traits>
	{
		using base_class = std::basic_string<Char, Traits>;
		using base_class::base_class;
		operator Char const*() const { return this->c_str(); }
	};

	using from_type = convertible_string;
	using to_type = v8::Local<v8::String>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "String");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty())
		{
			return std::nullopt;
		}
		if (value->IsString())
		{
			return extract_string(isolate, value.As<v8::String>());
		}

		v8::HandleScope scope(isolate);
		v8::Local<v8::String> str;
		if (!value->ToString(isolate->GetCurrentContext()).ToLocal(&str))
		{
			return std::nullopt;
		}

		return extract_string(isolate, str);
	}

	static to_type to_v8(v8::Isolate* isolate, std::basic_string_view<Char, Traits> value)
	{
		detail::count_dispatch(&detail::dispatch_counts::string_conversions);
		int const length = detail::checked_string_length(value.size());
		if constexpr (sizeof(Char) == 1)
		{
			return v8::String::NewFromUtf8(isolate, reinterpret_cast<char const*>(value.data()), v8::NewStringType::kNormal, length)
				.ToLocalChecked();
		}
		else
		{
			return v8::String::NewFromTwoByte(isolate, reinterpret_cast<uint16_t const*>(value.data()), v8::NewStringType::kNormal, length)
				.ToLocalChecked();
		}
	}

private:
	static from_type extract_string(v8::Isolate* isolate, v8::Local<v8::String> str)
	{
		detail::count_dispatch(&detail::dispatch_counts::string_conversions);
		from_type result;
		if constexpr (sizeof(Char) == 1)
		{
#if V8_MAJOR_VERSION > 13 || (V8_MAJOR_VERSION == 13 && V8_MINOR_VERSION >= 3)
			result.resize_and_overwrite(str->Utf8LengthV2(isolate),
				[&](Char* out, std::size_t size) noexcept { return str->WriteUtf8V2(isolate, reinterpret_cast<char*>(out), size); });
#else
			int const length = str->Utf8Length(isolate);
			result.resize_and_overwrite(length,
				[&](Char* out, std::size_t) noexcept
				{
					return str->WriteUtf8(isolate, reinterpret_cast<char*>(out), length, nullptr,
						v8::String::NO_NULL_TERMINATION | v8::String::REPLACE_INVALID_UTF8);
				});
#endif
		}
		else
		{
			int const length = str->Length();
			result.resize_and_overwrite(length,
				[&](Char* out, std::size_t) noexcept
				{
#if V8_MAJOR_VERSION > 13 || (V8_MAJOR_VERSION == 13 && V8_MINOR_VERSION >= 3)
					str->WriteV2(isolate, 0, length, reinterpret_cast<uint16_t*>(out));
					return length;
#else
				return str->Write(isolate, reinterpret_cast<uint16_t*>(out), 0, length, v8::String::NO_NULL_TERMINATION);
#endif
				});
		}
		return result;
	}
};

// converter specializations for null-terminated strings
template<>
struct convert<char const*> : convert<std::basic_string_view<char>>
{
};

template<>
struct convert<char16_t const*> : convert<std::basic_string_view<char16_t>>
{
};

#ifdef _WIN32
template<>
struct convert<wchar_t const*> : convert<std::basic_string_view<wchar_t>>
{
};
#endif

// converter specializations for primitive types
template<>
struct convert<std::monostate>
{
	using from_type = std::monostate;
	using to_type = v8::Local<v8::Primitive>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return value.IsEmpty() || value->IsUndefined(); }

	static std::monostate from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Undefined");
		}

		return std::monostate{};
	}

	static v8::Local<v8::Primitive> to_v8(v8::Isolate* isolate, std::monostate) { return v8::Undefined(isolate); }
};

template<>
struct convert<std::nullopt_t>
{
	using from_type = std::nullopt_t;
	using to_type = v8::Local<v8::Primitive>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return value.IsEmpty() || value->IsNull(); }

	static std::nullopt_t from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Null");
		}

		return std::nullopt;
	}

	static v8::Local<v8::Primitive> to_v8(v8::Isolate* isolate, std::nullopt_t) { return v8::Null(isolate); }
};

template<>
struct convert<bool>
{
	using from_type = bool;
	using to_type = v8::Local<v8::Boolean>;
	using direct_return_type = bool;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsBoolean(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Boolean");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		return value->IsTrue();
	}

	static to_type to_v8(v8::Isolate* isolate, bool value) { return v8::Boolean::New(isolate, value); }
};

// convert Number <-> integer types that fit in 32 bits
template<std::integral T>
requires(sizeof(T) <= sizeof(uint32_t))
struct convert<T, void>
{
	using from_type = T;
	using to_type = v8::Local<v8::Number>;
	using direct_return_type = std::conditional_t<std::is_signed_v<T>, int32_t, uint32_t>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsNumber(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Number");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		// In range, truncation through the 32-bit type matches V8, including
		// narrowing to smaller integers. Leave wrapping and non-finite inputs to V8.
		double const number = value.As<v8::Number>()->Value();
		if (number >= (std::numeric_limits<direct_return_type>::min)() && number <= (std::numeric_limits<direct_return_type>::max)())
		{
			return static_cast<T>(static_cast<direct_return_type>(number));
		}
		v8::HandleScope scope(isolate);
		if constexpr (std::is_signed_v<T>)
		{
			return static_cast<T>(value->Int32Value(isolate->GetCurrentContext()).FromJust());
		}
		else
		{
			return static_cast<T>(value->Uint32Value(isolate->GetCurrentContext()).FromJust());
		}
	}

	static to_type to_v8(v8::Isolate* isolate, T value)
	{
		if constexpr (std::is_signed_v<T>)
		{
			return v8::Integer::New(isolate, static_cast<int32_t>(value));
		}
		else
		{
			return v8::Integer::NewFromUnsigned(isolate, static_cast<uint32_t>(value));
		}
	}
};

namespace detail {

template<std::integral T, std::floating_point F>
std::optional<T> checked_integer(F value)
{
	// The exclusive upper bound is exact even when T's maximum rounds up in F.
	F const upper = std::ldexp(F{ 1 }, std::numeric_limits<T>::digits);
	F const lower = std::is_signed_v<T> ? -upper : F{ 0 };
	if (value >= lower && value < upper)
	{
		return static_cast<T>(value);
	}
	return std::nullopt;
}

} // namespace detail

// convert Number <-> integer types larger than 32 bits (int64_t, uint64_t, etc.)
// to_v8 produces Number (double) for seamless JS arithmetic. Precision loss for
// values > 2^53, but this covers all practical use cases (timestamps, counters, IDs).
// from_v8 accepts both Number and BigInt for interop.
template<std::integral T>
requires(sizeof(T) > sizeof(uint32_t))
struct convert<T, void>
{
	using from_type = T;
	using to_type = v8::Local<v8::Number>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && (value->IsNumber() || value->IsBigInt()); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Number");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		if (value->IsBigInt())
		{
			// Accept BigInt from JS side for interop
			auto bigint = value.As<v8::BigInt>();
			bool lossless = false;
			if constexpr (std::is_signed_v<T>)
			{
				auto result = bigint->Int64Value(&lossless);
				return lossless ? std::optional<from_type>{ static_cast<T>(result) } : std::nullopt;
			}
			else
			{
				auto result = bigint->Uint64Value(&lossless);
				return lossless ? std::optional<from_type>{ static_cast<T>(result) } : std::nullopt;
			}
		}
		else
		{
			return detail::checked_integer<T>(value.As<v8::Number>()->Value());
		}
	}

	static to_type to_v8(v8::Isolate* isolate, T value) { return v8::Number::New(isolate, static_cast<double>(value)); }
};

template<typename T>
requires std::is_enum_v<T>
struct convert<T, void>
{
	using underlying_type = std::underlying_type_t<T>;

	using from_type = T;
	using to_type = typename convert<underlying_type>::to_type;

	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value) { return convert<underlying_type>::is_valid(isolate, value); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		return static_cast<T>(convert<underlying_type>::from_v8(isolate, value));
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		auto result = convert<underlying_type>::try_from_v8(isolate, value);
		return result ? std::optional<from_type>{ static_cast<T>(*result) } : std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, T value) { return convert<underlying_type>::to_v8(isolate, std::to_underlying(value)); }
};

template<std::floating_point T>
struct convert<T, void>
{
	using from_type = T;
	using to_type = v8::Local<v8::Number>;
	using direct_return_type = double;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsNumber(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Number");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		return static_cast<T>(value.As<v8::Number>()->Value());
	}

	static to_type to_v8(v8::Isolate* isolate, T value) { return v8::Number::New(isolate, value); }
};

// convert std::optional <-> value or undefined
template<typename T>
struct convert<std::optional<T>>
{
	using from_type = std::optional<T>;
	using to_type = v8::Local<v8::Value>;

	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		return value.IsEmpty() || value->IsNullOrUndefined() || convert<T>::is_valid(isolate, value);
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty() || value->IsNullOrUndefined())
		{
			return std::nullopt;
		}
		else if (convert<T>::is_valid(isolate, value))
		{
			return convert<T>::from_v8(isolate, value);
		}
		else
		{
			throw invalid_argument(isolate, value, "Optional");
		}
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty() || value->IsNullOrUndefined())
		{
			return from_type{ std::nullopt };
		}
		if (convert<T>::is_valid(isolate, value))
		{
			return from_type{ convert<T>::from_v8(isolate, value) };
		}
		return std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, std::optional<T> const& value)
	{
		if (value)
		{
			return convert<T>::to_v8(isolate, *value);
		}
		else
		{
			return v8::Undefined(isolate);
		}
	}
};

// convert std::tuple <-> Array
template<typename... Ts>
struct convert<std::tuple<Ts...>>
{
	using from_type = std::tuple<Ts...>;
	using to_type = v8::Local<v8::Array>;

	static constexpr size_t N = sizeof...(Ts);

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value)
	{
		return !value.IsEmpty() && value->IsArray() && value.As<v8::Array>()->Length() == N;
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Tuple");
		}
		return from_v8_impl(isolate, value, std::make_index_sequence<N>{});
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		return from_v8_impl(isolate, value, std::make_index_sequence<N>{});
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value) { return to_v8_impl(isolate, value, std::make_index_sequence<N>{}); }

private:
	template<size_t... Is>
	static from_type from_v8_impl(v8::Isolate* isolate, v8::Local<v8::Value> value, std::index_sequence<Is...>)
	{
		detail::conversion_handle_scope<from_type> scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Array> array = value.As<v8::Array>();

		return std::tuple<Ts...>{ v8pp::convert<Ts>::from_v8(isolate, detail::checked_local(array->Get(context, Is)))... };
	}

	template<size_t... Is>
	static to_type to_v8_impl(v8::Isolate* isolate, std::tuple<Ts...> const& value, std::index_sequence<Is...>)
	{
		v8::EscapableHandleScope scope(isolate);
		std::array<v8::Local<v8::Value>, N> elements{ detail::checked_local<v8::Value>(
			convert<Ts>::to_v8(isolate, std::get<Is>(value)))... };
		return scope.Escape(v8::Array::New(isolate, elements.data(), static_cast<int>(N)));
	}
};

// convert std::variant <-> Local
template<typename... Ts>
struct convert<std::variant<Ts...>>
{
public:
	using from_type = std::variant<Ts...>;
	using to_type = v8::Local<v8::Value>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Variant");
		}

		detail::conversion_handle_scope<from_type> scope(isolate);

		if (value->IsNull())
		{
			return alternate<is_nullopt, detail::is_optional>(isolate, value);
		}
		else if (value->IsUndefined())
		{
			return alternate<is_monostate, detail::is_optional>(isolate, value);
		}
		if (value->IsBoolean())
		{
			return alternate<is_bool, detail::is_optional>(isolate, value);
		}
		else if (value->IsBigInt())
		{
			return alternate<is_large_integral, is_integral_not_bool, detail::is_optional>(isolate, value);
		}
		else if (value->IsInt32() || value->IsUint32())
		{
			return alternate<is_small_integral, is_large_integral, std::is_floating_point, detail::is_optional>(isolate, value);
		}
		else if (value->IsNumber())
		{
			return alternate<is_large_integral, std::is_floating_point, is_small_integral, detail::is_optional>(isolate, value);
		}
		else if (value->IsString())
		{
			return alternate<detail::is_string, detail::is_optional>(isolate, value);
		}
		else if (value->IsArray())
		{
			return alternate<detail::is_sequence, detail::is_array, detail::is_tuple, detail::is_optional>(isolate, value);
		}
		else if (value->IsObject())
		{
			if (is_map_object(isolate, value.As<v8::Object>()))
			{
				return alternate<detail::is_mapping, is_wrapped_class, detail::is_shared_ptr, detail::is_optional>(isolate, value);
			}
			else
			{
				return alternate<is_wrapped_class, detail::is_shared_ptr, detail::is_optional>(isolate, value);
			}
		}
		else
		{
			return alternate<is_any>(isolate, value);
		}
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		return std::visit(
			[isolate](auto&& v) -> v8::Local<v8::Value>
			{
				using T = std::decay_t<decltype(v)>;
				return v8pp::convert<T>::to_v8(isolate, v);
			},
			value);
	}

private:
	template<typename T>
	using is_bool = std::is_same<T, bool>;

	template<typename T>
	using is_monostate = std::is_same<T, std::monostate>;

	template<typename T>
	using is_nullopt = std::is_same<T, std::nullopt_t>;

	template<typename T>
	using is_integral_not_bool = std::bool_constant<std::integral<T> && !is_bool<T>::value>;

	template<typename T>
	using is_small_integral = std::bool_constant<is_integral_not_bool<T>::value && sizeof(T) <= sizeof(uint32_t)>;

	template<typename T>
	using is_large_integral = std::bool_constant<is_integral_not_bool<T>::value && (sizeof(T) > sizeof(uint32_t))>;

	template<typename T>
	using is_any = std::true_type;

	static bool is_map_object(v8::Isolate* isolate, v8::Local<v8::Object> obj)
	{
		auto prop_names = detail::checked_local(obj->GetPropertyNames(isolate->GetCurrentContext()));
		return prop_names->Length() > 0;
	}

	template<typename T>
	static bool try_as(v8::Isolate* isolate, v8::Local<v8::Value> value, std::optional<from_type>& result)
	{
		if constexpr (std::same_as<T, std::monostate>)
		{
			if (v8pp::convert<std::monostate>::is_valid(isolate, value))
			{
				result = std::monostate{};
			}
		}
		else if constexpr (std::same_as<T, std::nullopt_t>)
		{
			if (v8pp::convert<std::nullopt_t>::is_valid(isolate, value))
			{
				// Engage the outer optional with the null alternative.
				result.emplace(std::in_place_type<T>, std::nullopt);
			}
		}
		else if constexpr (detail::is_shared_ptr<T>::value)
		{
			using U = typename T::element_type;
			if (auto obj = v8pp::class_<U, v8pp::shared_ptr_traits>::unwrap_object(isolate, value))
			{
				result = std::move(obj);
			}
		}
		else if constexpr (v8pp::is_wrapped_class<T>::value)
		{
			if (auto obj = v8pp::class_<T, v8pp::raw_ptr_traits>::unwrap_object(isolate, value))
			{
				result = *obj;
			}
		}
		else if constexpr (is_integral_not_bool<T>::value)
		{
			if (value->IsBigInt())
			{
				auto bigint = value.As<v8::BigInt>();
				bool lossless = false;
				if constexpr (std::is_signed_v<T>)
				{
					int64_t val = bigint->Int64Value(&lossless);
					if (lossless)
					{
						if constexpr (sizeof(T) >= sizeof(int64_t))
						{
							result = static_cast<T>(val);
						}
						else if (val >= std::numeric_limits<T>::lowest() && val <= (std::numeric_limits<T>::max)())
						{
							result = static_cast<T>(val);
						}
					}
				}
				else
				{
					uint64_t val = bigint->Uint64Value(&lossless);
					if (lossless)
					{
						if constexpr (sizeof(T) >= sizeof(uint64_t))
						{
							result = static_cast<T>(val);
						}
						else if (val <= (std::numeric_limits<T>::max)())
						{
							result = static_cast<T>(val);
						}
					}
				}
			}
			else if (!value->IsNumber())
			{
				return false;
			}
			else if constexpr (sizeof(T) > sizeof(uint32_t))
			{
				// For 64-bit integrals from Number, only match if the double
				// is an exact integer within safe range (±2^53)
				double const d = value.As<v8::Number>()->Value();
				constexpr double safe_max = static_cast<double>(uint64_t{ 1 } << std::numeric_limits<double>::digits);
				if (std::isfinite(d) && d == std::trunc(d))
				{
					if constexpr (std::is_signed_v<T>)
					{
						if (d >= -safe_max && d <= safe_max)
						{
							result = static_cast<T>(static_cast<int64_t>(d));
						}
					}
					else
					{
						if (d >= 0.0 && d <= safe_max)
						{
							result = static_cast<T>(static_cast<uint64_t>(d));
						}
					}
				}
			}
			else
			{
				double const number = value.As<v8::Number>()->Value();
				if (std::isfinite(number) && number == std::trunc(number) && number >= std::numeric_limits<T>::lowest() &&
					number <= (std::numeric_limits<T>::max)())
				{
					result = static_cast<T>(number);
				}
			}
		}
		else if constexpr (std::floating_point<T>)
		{
			if (!value->IsNumber())
			{
				return false;
			}
			double const number = value.As<v8::Number>()->Value();
			if (number >= std::numeric_limits<T>::lowest() && number <= (std::numeric_limits<T>::max)())
			{
				result = static_cast<T>(number);
			}
		}
		else
		{
			result = v8pp::convert<T>::from_v8(isolate, value);
		}
		return result != std::nullopt;
	}

	template<template<typename T> typename... Conditions>
	static from_type alternate(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		std::optional<from_type> result;
		static_cast<void>((get_object<Conditions>(isolate, value, result) || ...));
		if (!result)
		{
			throw std::runtime_error("Unable to convert argument to variant.");
		}
		return *std::move(result);
	}

	template<template<typename T> typename Condition>
	static bool get_object(v8::Isolate* isolate, v8::Local<v8::Value> value, std::optional<from_type>& result)
	{
		return ((Condition<Ts>::value && try_as<Ts>(isolate, value, result)) || ...);
	}
};

// convert Array <-> std::array, vector, deque, list
template<typename Sequence>
requires(detail::sequence<Sequence> || detail::is_array<Sequence>::value)
struct convert<Sequence, void>
{
	using from_type = Sequence;
	using to_type = v8::Local<v8::Array>;
	using item_type = typename Sequence::value_type;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsArray(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "Array");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		detail::conversion_handle_scope<from_type> scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Array> array = value.As<v8::Array>();

		from_type result{};

		uint32_t const count = array->Length();
		constexpr bool is_array = detail::is_array<Sequence>::value;
		if constexpr (is_array)
		{
			constexpr size_t length = detail::is_array<Sequence>::length;
			if (count != length)
			{
				throw std::runtime_error("Invalid array length: expected " + std::to_string(length) + " actual " + std::to_string(count));
			}
		}
		else if constexpr (detail::reservable<Sequence>)
		{
			result.reserve(count);
		}

		for (uint32_t i = 0; i < count; ++i)
		{
			v8::Local<v8::Value> item = detail::checked_local(array->Get(context, i));
			if constexpr (is_array)
			{
				result[i] = convert<item_type>::from_v8(isolate, item);
			}
			else
			{
				result.emplace_back(convert<item_type>::from_v8(isolate, item));
			}
		}
		return result;
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value) { return detail::container_to_array(isolate, value); }
};

// convert Object <-> std::{unordered_}{multi}map
template<detail::mapping Mapping>
struct convert<Mapping, void>
{
	using from_type = Mapping;
	using to_type = v8::Local<v8::Object>;

	using Key = typename Mapping::key_type;
	using Value = typename Mapping::mapped_type;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsObject() && !value->IsArray(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "Object");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		detail::conversion_handle_scope<from_type> scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Object> object = value.As<v8::Object>();
		v8::Local<v8::Array> prop_names;
		if (!object->GetPropertyNames(context).ToLocal(&prop_names))
		{
			return std::nullopt;
		}

		from_type result{};
		uint32_t const count = prop_names->Length();
		if constexpr (detail::reservable<Mapping>)
		{
			result.reserve(count);
		}

		for (uint32_t i = 0; i < count; ++i)
		{
			v8::Local<v8::Value> key = detail::checked_local(prop_names->Get(context, i));
			v8::Local<v8::Value> val = detail::checked_local(object->Get(context, key));
			auto k = convert<Key>::from_v8(isolate, key);
			auto v = convert<Value>::from_v8(isolate, val);
			result.emplace(std::move_if_noexcept(k), std::move_if_noexcept(v));
		}
		return result;
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		v8::EscapableHandleScope scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Object> result = v8::Object::New(isolate);
		for (auto const& entry : value)
		{
			v8::Local<v8::Value> const property = detail::checked_local<v8::Value>(convert<Key>::to_v8(isolate, entry.first));
			auto const item = detail::checked_local<v8::Value>(convert<Value>::to_v8(isolate, entry.second));
			auto const name =
				property->IsName() ? property.As<v8::Name>() : detail::checked_local(property->ToString(context)).As<v8::Name>();
			detail::checked_property(result->CreateDataProperty(context, name, item));
		}
		return scope.Escape(result);
	}
};

// convert Array <-> std::set, std::unordered_set
template<detail::set_like Set>
struct convert<Set, void>
{
	using from_type = Set;
	using to_type = v8::Local<v8::Array>;
	using item_type = typename Set::value_type;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsArray(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "Array");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		detail::conversion_handle_scope<from_type> scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Array> array = value.As<v8::Array>();

		from_type result{};
		uint32_t const count = array->Length();
		if constexpr (detail::reservable<Set>)
		{
			result.reserve(count);
		}

		for (uint32_t i = 0; i < count; ++i)
		{
			v8::Local<v8::Value> item = detail::checked_local(array->Get(context, i));
			result.insert(convert<item_type>::from_v8(isolate, item));
		}
		return result;
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value) { return detail::container_to_array(isolate, value); }
};

// convert [first, second] Array <-> std::pair
template<typename K, typename V>
struct convert<std::pair<K, V>, void>
{
	using from_type = std::pair<K, V>;
	using to_type = v8::Local<v8::Array>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value)
	{
		return !value.IsEmpty() && value->IsArray() && value.As<v8::Array>()->Length() == 2;
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "Array[2]");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}

		detail::conversion_handle_scope<from_type> scope(isolate);
		v8::Local<v8::Context> context = isolate->GetCurrentContext();
		v8::Local<v8::Array> array = value.As<v8::Array>();

		v8::Local<v8::Value> first = detail::checked_local(array->Get(context, 0));
		v8::Local<v8::Value> second = detail::checked_local(array->Get(context, 1));
		return std::pair{ convert<K>::from_v8(isolate, first), convert<V>::from_v8(isolate, second) };
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		v8::EscapableHandleScope scope(isolate);
		std::array<v8::Local<v8::Value>, 2> elements{ detail::checked_local<v8::Value>(convert<K>::to_v8(isolate, value.first)),
			detail::checked_local<v8::Value>(convert<V>::to_v8(isolate, value.second)) };
		return scope.Escape(v8::Array::New(isolate, elements.data(), 2));
	}
};

// convert string <-> std::filesystem::path
template<>
struct convert<std::filesystem::path, void>
{
	using from_type = std::filesystem::path;
	using to_type = v8::Local<v8::String>;

	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value) { return convert<std::string>::is_valid(isolate, value); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		std::string str = convert<std::string>::from_v8(isolate, value);
#ifdef _WIN32
		return std::filesystem::path(utf8_to_wide(str));
#else
		return std::filesystem::path(std::move(str));
#endif
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto str = convert<std::string>::try_from_v8(isolate, value))
		{
#ifdef _WIN32
			return std::filesystem::path(utf8_to_wide(*str));
#else
			return std::filesystem::path(std::string(std::move(*str)));
#endif
		}
		return std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
#ifdef _WIN32
		return convert<std::string>::to_v8(isolate, wide_to_utf8(value.generic_wstring()));
#else
		return convert<std::string>::to_v8(isolate, value.native());
#endif
	}
};

namespace detail {

template<typename To, typename Rep, typename Period>
std::optional<To> checked_duration_cast(std::chrono::duration<Rep, Period> value)
{
	using target = typename To::rep;
	if constexpr (std::integral<target> && std::floating_point<Rep>)
	{
		using scaled = std::chrono::duration<Rep, typename To::period>;
		auto const ticks = std::chrono::duration_cast<scaled>(value).count();
		if (auto count = checked_integer<target>(std::trunc(ticks)))
		{
			return To{ *count };
		}
		return std::nullopt;
	}
	else if constexpr (std::integral<target> && std::integral<Rep>)
	{
		// Keep integer epoch ticks exact and check the multiplication before scaling.
		using scale = std::ratio_divide<Period, typename To::period>;
		using wide = std::common_type_t<Rep, target, std::intmax_t>;
		// In particular, never turn a negative epoch into an unsigned tick count.
		if (!std::in_range<wide>(+value.count()))
		{
			return std::nullopt;
		}
		wide const count = static_cast<wide>(value.count());
		constexpr wide factor = scale::num;
		if (count < (std::numeric_limits<wide>::lowest)() / factor || count > (std::numeric_limits<wide>::max)() / factor)
		{
			return std::nullopt;
		}
		wide const ticks = count * factor / scale::den;
		// Promote character representations for the signed/unsigned comparisons.
		if (std::cmp_less(ticks, +(std::numeric_limits<target>::lowest)()) ||
			std::cmp_greater(ticks, +(std::numeric_limits<target>::max)()))
		{
			return std::nullopt;
		}
		return To{ static_cast<target>(ticks) };
	}
	else
	{
		return std::chrono::duration_cast<To>(value);
	}
}

} // namespace detail

// convert Number (milliseconds) <-> std::chrono::duration
template<typename Rep, typename Period>
struct convert<std::chrono::duration<Rep, Period>, void>
{
	using duration_type = std::chrono::duration<Rep, Period>;
	using from_type = duration_type;
	using to_type = v8::Local<v8::Number>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsNumber(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Number");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		double const ms = value.As<v8::Number>()->Value();
		return detail::checked_duration_cast<duration_type>(std::chrono::duration<double, std::milli>(ms));
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		auto ms = std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(value);
		return v8::Number::New(isolate, ms.count());
	}
};

// convert Number (epoch milliseconds) <-> std::chrono::time_point
template<typename Clock, typename Duration>
struct convert<std::chrono::time_point<Clock, Duration>, void>
{
	using time_point_type = std::chrono::time_point<Clock, Duration>;
	using from_type = time_point_type;
	using to_type = v8::Local<v8::Number>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsNumber(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *result;
		}
		throw invalid_argument(isolate, value, "Number");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		double const ms = value.As<v8::Number>()->Value();
		if (auto rounded = detail::checked_integer<std::chrono::milliseconds::rep>(std::round(ms)))
		{
			if (auto epoch = detail::checked_duration_cast<Duration>(std::chrono::milliseconds{ *rounded }))
			{
				return time_point_type(*epoch);
			}
		}
		return std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		auto epoch_ms = detail::checked_duration_cast<std::chrono::milliseconds>(value.time_since_epoch());
		if (!epoch_ms)
		{
			throw std::overflow_error("time point is outside the range of epoch milliseconds");
		}
		return v8::Number::New(isolate, static_cast<double>(epoch_ms->count()));
	}
};

// convert ArrayBuffer <-> std::vector<uint8_t>
template<>
struct convert<std::vector<uint8_t>, void>
{
	using from_type = std::vector<uint8_t>;
	using to_type = v8::Local<v8::ArrayBuffer>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value)
	{
		return !value.IsEmpty() && (value->IsArrayBuffer() || value->IsArrayBufferView());
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (auto result = try_from_v8(isolate, value))
		{
			return *std::move(result);
		}
		throw invalid_argument(isolate, value, "ArrayBuffer");
	}

	static std::optional<from_type> try_from_v8(v8::Isolate*, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty() || (!value->IsArrayBuffer() && !value->IsArrayBufferView()))
		{
			return std::nullopt;
		}

		v8::Local<v8::ArrayBuffer> buffer;
		size_t offset = 0;
		size_t length = 0;
		if (value->IsArrayBufferView())
		{
			auto view = value.As<v8::ArrayBufferView>();
			buffer = view->Buffer();
			offset = view->ByteOffset();
			length = view->ByteLength();
		}
		else
		{
			buffer = value.As<v8::ArrayBuffer>();
			length = buffer->ByteLength();
		}

		if (length == 0)
		{
			return from_type{};
		}

		auto const backing = buffer->GetBackingStore();
		auto const* data = static_cast<uint8_t const*>(backing->Data()) + offset;
		return std::vector<uint8_t>(data, data + length);
	}

	static to_type to_v8(v8::Isolate* isolate, from_type const& value)
	{
		v8::EscapableHandleScope scope(isolate);
		auto backing = v8::ArrayBuffer::NewBackingStore(isolate, value.size());
		if (!value.empty())
		{
			std::memcpy(backing->Data(), value.data(), value.size());
		}
		return scope.Escape(v8::ArrayBuffer::New(isolate, std::move(backing)));
	}
};

// convert TypedArray <- std::span<T> (to_v8 only — span is non-owning)
template<detail::typed_array_element T>
struct convert<std::span<T>, void>
{
	using from_type = std::span<T>;
	using to_type = v8::Local<v8::Value>;

	static to_type to_v8(v8::Isolate* isolate, std::span<T> value)
	{
		v8::EscapableHandleScope scope(isolate);
		size_t const byte_length = value.size_bytes();
		auto backing = v8::ArrayBuffer::NewBackingStore(isolate, byte_length);
		if (!value.empty())
		{
			std::memcpy(backing->Data(), value.data(), byte_length);
		}
		auto buffer = v8::ArrayBuffer::New(isolate, std::move(backing));
		using TypedArrayType = typename detail::typed_array_trait<T>::type;
		auto typed_array = TypedArrayType::New(buffer, 0, value.size());
		return scope.Escape(typed_array);
	}
};

template<typename T>
struct convert<v8::Local<T>>
{
	using from_type = v8::Local<T>;
	using to_type = v8::Local<T>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.As<T>().IsEmpty(); }

	static v8::Local<T> from_v8(v8::Isolate*, v8::Local<v8::Value> value) { return value.As<T>(); }

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return std::nullopt;
		}
		return value.As<T>();
	}

	static v8::Local<T> to_v8(v8::Isolate*, v8::Local<T> value) { return value; }
};

template<typename T>
struct is_wrapped_class
	: std::conjunction<std::is_class<T>, std::negation<detail::is_string<T>>, std::negation<detail::is_mapping<T>>,
		  std::negation<detail::is_sequence<T>>, std::negation<detail::is_array<T>>, std::negation<detail::is_tuple<T>>,
		  std::negation<detail::is_shared_ptr<T>>, std::negation<detail::is_optional<T>>, std::negation<detail::is_set<T>>,
		  std::negation<detail::is_pair<T>>, std::negation<detail::is_duration<T>>, std::negation<detail::is_time_point<T>>>
{
};

// convert specialization for wrapped user classes
template<typename T>
struct is_wrapped_class<v8::Local<T>> : std::false_type
{
};

template<typename T>
struct is_wrapped_class<v8::Global<T>> : std::false_type
{
};

template<typename... Ts>
struct is_wrapped_class<std::variant<Ts...>> : std::false_type
{
};

template<>
struct is_wrapped_class<std::filesystem::path> : std::false_type
{
};

template<typename T>
requires is_wrapped_class<T>::value
struct convert<T*, void>
{
	using from_type = T*;
	using to_type = v8::Local<v8::Object>;
	using class_type = std::remove_cv_t<T>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsObject(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return nullptr;
		}
		return class_<class_type, raw_ptr_traits>::unwrap_object(isolate, value);
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		// from_v8 returns nullptr without throwing on failure
		auto ptr = from_v8(isolate, value);
		return ptr ? std::optional<from_type>{ ptr } : std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, T const* value) { return class_<class_type, raw_ptr_traits>::find_object(isolate, value); }
};

template<typename T>
requires is_wrapped_class<T>::value
struct convert<T, void>
{
	using from_type = T&;
	using to_type = v8::Local<v8::Object>;
	using class_type = std::remove_cv_t<T>;

	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value) { return convert<T*>::is_valid(isolate, value); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Object");
		}
		T* object = class_<class_type, raw_ptr_traits>::unwrap_object(isolate, value);
		if (object)
		{
			return *object;
		}
		throw std::runtime_error("failed to unwrap C++ object");
	}

	static std::optional<class_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty() || !value->IsObject())
		{
			return std::nullopt;
		}
		T* object = class_<class_type, raw_ptr_traits>::unwrap_object(isolate, value);
		return object ? std::optional<class_type>{ *object } : std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, T const& value)
	{
		v8::Local<v8::Object> result = class_<class_type, raw_ptr_traits>::find_object(isolate, value);
		if (!result.IsEmpty())
		{
			return result;
		}
		throw std::runtime_error("failed to wrap C++ object");
	}
};

template<typename T>
requires is_wrapped_class<T>::value
struct convert<std::shared_ptr<T>, void>
{
	using from_type = std::shared_ptr<T>;
	using to_type = v8::Local<v8::Object>;
	using class_type = std::remove_cv_t<T>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsObject(); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			return nullptr;
		}
		return class_<class_type, shared_ptr_traits>::unwrap_object(isolate, value);
	}

	static std::optional<from_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		// from_v8 returns empty shared_ptr without throwing on failure
		auto ptr = from_v8(isolate, value);
		return ptr ? std::optional<from_type>{ std::move(ptr) } : std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, std::shared_ptr<T> const& value)
	{
		return class_<class_type, shared_ptr_traits>::find_object_by_id(isolate, const_cast<class_type*>(value.get()));
	}
};

template<typename T>
struct convert<T, ref_from_shared_ptr>
{
	using from_type = T&;
	using to_type = v8::Local<v8::Object>;
	using class_type = std::remove_cv_t<T>;

	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value) { return convert<std::shared_ptr<T>>::is_valid(isolate, value); }

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw invalid_argument(isolate, value, "Object");
		}
		std::shared_ptr<T> object = class_<class_type, shared_ptr_traits>::unwrap_object(isolate, value);
		if (object)
		{
			return *object;
		}
		throw std::runtime_error("failed to unwrap C++ object");
	}

	static std::optional<class_type> try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (value.IsEmpty() || !value->IsObject())
		{
			return std::nullopt;
		}
		std::shared_ptr<T> object = class_<class_type, shared_ptr_traits>::unwrap_object(isolate, value);
		return object ? std::optional<class_type>{ *object } : std::nullopt;
	}

	static to_type to_v8(v8::Isolate* isolate, T const& value)
	{
		v8::Local<v8::Object> result = class_<class_type, shared_ptr_traits>::find_object(isolate, value);
		if (!result.IsEmpty())
		{
			return result;
		}
		throw std::runtime_error("failed to wrap C++ object");
	}
};

template<typename T>
struct convert<T&> : convert<T>
{
};

template<typename T>
struct convert<T const&> : convert<T>
{
};

template<typename T>
auto from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value) -> decltype(convert<T>::from_v8(isolate, value))
{
	return convert<T>::from_v8(isolate, value);
}

template<typename T, typename U>
auto from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value, U const& default_value) -> decltype(convert<T>::from_v8(isolate, value))
{
	using return_type = decltype(convert<T>::from_v8(isolate, value));
	return convert<T>::is_valid(isolate, value) ? convert<T>::from_v8(isolate, value) : static_cast<return_type>(default_value);
}

namespace detail {

// Fallback for user-defined converters that don't implement try_from_v8.
// Uses is_valid + from_v8 (double validation, potential exception on type mismatch).
template<typename T>
auto try_from_v8_fallback(v8::Isolate* isolate, v8::Local<v8::Value> value)
{
	using result_type = std::decay_t<typename convert<T>::from_type>;
	if (!convert<T>::is_valid(isolate, value))
	{
		return std::optional<result_type>{};
	}
	return std::optional<result_type>{ convert<T>::from_v8(isolate, value) };
}

} // namespace detail

/// Return an empty optional on a type mismatch. Nested or custom conversions
/// may still raise errors. A pending JavaScript exception belongs to the caller.
template<typename T>
auto try_from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
{
	if constexpr (requires { convert<T>::try_from_v8(isolate, value); })
	{
		return convert<T>::try_from_v8(isolate, value);
	}
	else
	{
		return detail::try_from_v8_fallback<T>(isolate, value);
	}
}

inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, char const* str)
{
	return convert<std::string_view>::to_v8(isolate, std::string_view(str));
}

inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, char const* str, size_t len)
{
	return convert<std::string_view>::to_v8(isolate, std::string_view(str, len));
}

template<int N>
v8::Local<v8::String> to_v8(v8::Isolate* isolate, char const (&str)[N])
{
	return v8::String::NewFromUtf8Literal(isolate, str);
}

inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, char16_t const* str)
{
	return convert<std::u16string_view>::to_v8(isolate, std::u16string_view(str));
}

inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, char16_t const* str, size_t len)
{
	return convert<std::u16string_view>::to_v8(isolate, std::u16string_view(str, len));
}

template<size_t N>
v8::Local<v8::String> to_v8(v8::Isolate* isolate, char16_t const (&str)[N], size_t len = N - 1)
{
	return convert<std::u16string_view>::to_v8(isolate, std::u16string_view(str, len));
}

#ifdef _WIN32
inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, wchar_t const* str)
{
	return convert<std::wstring_view>::to_v8(isolate, std::wstring_view(str));
}

inline v8::Local<v8::String> to_v8(v8::Isolate* isolate, wchar_t const* str, size_t len)
{
	return convert<std::wstring_view>::to_v8(isolate, std::wstring_view(str, len));
}

template<size_t N>
v8::Local<v8::String> to_v8(v8::Isolate* isolate, wchar_t const (&str)[N], size_t len = N - 1)
{
	return convert<std::wstring_view>::to_v8(isolate, std::wstring_view(str, len));
}
#endif

/// Create an internalized V8 string, optimized for property/method names
inline v8::Local<v8::String> to_v8_name(v8::Isolate* isolate, std::string_view name)
{
	return v8::String::NewFromUtf8(isolate, name.data(), v8::NewStringType::kInternalized, detail::checked_string_length(name.size()))
		.ToLocalChecked();
}

template<typename T>
v8::Local<v8::Value> to_v8(v8::Isolate* isolate, std::optional<T> const& value)
{
	if (value)
	{
		return convert<T>::to_v8(isolate, *value);
	}
	else
	{
		return v8::Undefined(isolate);
	}
}

template<typename T>
auto to_v8(v8::Isolate* isolate, T const& value)
{
	return convert<T>::to_v8(isolate, value);
}

/// Map to existing V8 values in order. An empty handle skips an item unless the mapper raised a JavaScript exception.
template<std::ranges::input_range Range, typename Mapper>
requires detail::is_local_value<std::remove_cvref_t<std::invoke_result_t<Mapper&, std::ranges::range_reference_t<Range>>>>
[[nodiscard]] v8::Local<v8::Array> to_array(v8::Isolate* isolate, Range&& range, Mapper&& map)
{
	detail::array_builder result(isolate);
	auto const project = [&map, &result](auto&& item) -> v8::Local<v8::Value>
	{
		if constexpr (std::is_member_pointer_v<std::remove_cvref_t<Mapper>>)
		{
			return result.map_member(map, std::forward<decltype(item)>(item));
		}
		else
		{
			// Copy a returned handle before implicit mapper arguments are destroyed.
			return map(std::forward<decltype(item)>(item));
		}
	};
	if constexpr (std::ranges::sized_range<Range>)
	{
		auto const size = std::ranges::size(range);
		if (result.failed())
		{
			return {};
		}
		if (size > detail::array_builder::max_size)
		{
			throw std::length_error("Input range exceeds the mapping limit");
		}
		result.reserve_hint(static_cast<std::size_t>(size));
		if constexpr (std::ranges::contiguous_range<Range>)
		{
			result.append_contiguous(std::ranges::data(range), static_cast<std::size_t>(size), project);
			return result.finish();
		}
	}

	{
		auto current = std::ranges::begin(range);
		if (result.failed())
		{
			return {};
		}
		auto const end = std::ranges::end(range);
		result.append_iterators(current, end, project);
	}
	return result.finish();
}

template<typename Iterator>
v8::Local<v8::Array> to_v8(v8::Isolate* isolate, Iterator begin, Iterator end)
{
	detail::array_builder result(isolate);
	result.append_iterators(begin, end,
		[isolate](auto&& item) { return detail::checked_local<v8::Value>(to_v8(isolate, std::forward<decltype(item)>(item))); });
	return result.finish();
}

template<typename T>
v8::Local<v8::Array> to_v8(v8::Isolate* isolate, std::initializer_list<T> const& init)
{
	return to_v8(isolate, init.begin(), init.end());
}

/// Create a Local rooted in the active HandleScope.
template<typename T>
v8::Local<T> to_local(v8::Isolate* isolate, v8::PersistentBase<T> const& handle)
{
	return v8::Local<T>::New(isolate, handle);
}

inline invalid_argument::invalid_argument(v8::Isolate* isolate, v8::Local<v8::Value> value, char const* expected_type)
	: std::invalid_argument(std::string("expected ") + expected_type +
		  ", typeof=" + (value.IsEmpty() ? std::string("<empty>") : v8pp::from_v8<std::string>(isolate, value->TypeOf(isolate))))
{
}

inline runtime_error::runtime_error(v8::Isolate* isolate, v8::Local<v8::Value> value, char const* message)
	: std::runtime_error(std::string("runtime error: ") + message +
		  ", typeof=" + (value.IsEmpty() ? std::string("<empty>") : v8pp::from_v8<std::string>(isolate, value->TypeOf(isolate))))
{
}

} // namespace v8pp
