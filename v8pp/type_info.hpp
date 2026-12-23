#pragma once

#include "v8pp/config.hpp"

#include <cstdint>
#include <string_view>

namespace v8pp::detail {

/// Type information for custom RTTI
class type_info
{
public:
	[[nodiscard]] constexpr uintptr_t id() const noexcept { return id_; }
	[[nodiscard]] constexpr std::string_view name() const noexcept { return name_; }

	constexpr bool operator==(type_info const& other) const noexcept { return id_ == other.id_; }
	constexpr bool operator!=(type_info const& other) const noexcept { return id_ != other.id_; }

private:
	template<typename T>
	friend type_info type_id();

	constexpr explicit type_info(uintptr_t id, std::string_view name) noexcept : id_(id), name_(name) {}

	uintptr_t id_;
	std::string_view name_;
};

// The inline member has one address per type across translation units.
template<typename T>
struct type_id_storage
{
	static constexpr char value = 0;
};

// Parse only the compiler's signature, never an object lookup at runtime.
consteval std::string_view type_name_from_signature(std::string_view name)
{
#if V8PP_PRETTIFY_TYPENAMES
#if defined(_MSC_VER) && !defined(__clang__)
	constexpr std::string_view prefix = "type_id<";
	constexpr std::string_view struct_prefix = "struct ";
	constexpr std::string_view class_prefix = "class ";
	name.remove_prefix(name.find(prefix) + prefix.size());
	if (name.starts_with(struct_prefix))
	{
		name.remove_prefix(struct_prefix.size());
	}
	else if (name.starts_with(class_prefix))
	{
		name.remove_prefix(class_prefix.size());
	}
	return name.substr(0, name.rfind('>'));
#else
	constexpr std::string_view prefix = "T = ";
	name.remove_prefix(name.find(prefix) + prefix.size());
	return name.substr(0, name.rfind(']'));
#endif
#else
	return name;
#endif
}

/// Gets type information for T, based on https://github.com/Manu343726/ctti
template<typename T>
inline type_info type_id()
{
#if defined(_MSC_VER) && !defined(__clang__)
	constexpr auto name = type_name_from_signature(__FUNCSIG__);
#elif defined(__clang__) || defined(__GNUC__)
	constexpr auto name = type_name_from_signature(__PRETTY_FUNCTION__);
#else
#error "Unknown compiler"
#endif
	return type_info(reinterpret_cast<uintptr_t>(&type_id_storage<T>::value), name);
}

} // namespace v8pp::detail
