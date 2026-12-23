#pragma once

#include <cstddef>
#include <memory>
#include <utility>

#include "v8pp/dispatch_diagnostics.hpp"

namespace v8pp {

template<typename T, typename Enable = void>
struct convert;

struct raw_ptr_traits
{
	using pointer_type = void*;
	using const_pointer_type = void const*;

	template<typename T>
	using object_pointer_type = T*;
	template<typename T>
	using object_const_pointer_type = T const*;

	using object_id = void*;

	static constexpr object_id pointer_id(void* ptr) noexcept { return ptr; }
	static constexpr pointer_type key(object_id id) noexcept { return id; }
	static constexpr pointer_type const_pointer_cast(const_pointer_type ptr) noexcept { return const_cast<void*>(ptr); }
	template<typename T, typename U>
	static constexpr T* static_pointer_cast(U* ptr) noexcept
	{
		return static_cast<T*>(ptr);
	}

	template<typename T>
	using convert_ptr = convert<T*>;

	template<typename T>
	using convert_ref = convert<T&>;

	template<typename T, typename... Args>
	static object_pointer_type<T> create(Args&&... args)
	{
		return new T(std::forward<Args>(args)...);
	}

	template<typename T>
	static object_pointer_type<T> clone(T const& src)
	{
		return new T(src);
	}

	template<typename T>
	static void destroy(object_pointer_type<T> const& ptr)
	{
		delete ptr;
	}

	template<typename T>
	static constexpr size_t object_size(object_pointer_type<T> const&) noexcept
	{
		return sizeof(T);
	}
};

struct ref_from_shared_ptr
{
};

struct shared_ptr_traits
{
	using pointer_type = std::shared_ptr<void>;
	using const_pointer_type = std::shared_ptr<void const>;

	template<typename T>
	using object_pointer_type = std::shared_ptr<T>;
	template<typename T>
	using object_const_pointer_type = std::shared_ptr<T const>;

	using object_id = void*;

	static object_id pointer_id(pointer_type const& ptr) noexcept { return ptr.get(); }
	static pointer_type key(object_id id) noexcept
	{
		// Borrow the identity for lookup or pointer adjustment without creating a control block.
		return pointer_type(pointer_type{}, id);
	}
	static pointer_type const_pointer_cast(const_pointer_type const& ptr) noexcept
	{
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
		if (ptr.use_count())
		{
			detail::count_dispatch(&detail::dispatch_counts::shared_owner_copies);
		}
#endif
		return std::const_pointer_cast<void>(ptr);
	}
	template<typename T, typename U>
	static std::shared_ptr<T> static_pointer_cast(std::shared_ptr<U> const& ptr) noexcept
	{
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
		if (ptr.use_count())
		{
			detail::count_dispatch(&detail::dispatch_counts::shared_owner_copies);
		}
#endif
		return std::static_pointer_cast<T>(ptr);
	}
	template<typename T, typename U>
	static std::shared_ptr<T> static_pointer_cast(std::shared_ptr<U>&& ptr) noexcept
	{
		return std::static_pointer_cast<T>(std::move(ptr));
	}

	template<typename T>
	using convert_ptr = convert<std::shared_ptr<T>>;

	template<typename T>
	using convert_ref = convert<T, ref_from_shared_ptr>;

	template<typename T, typename... Args>
	static object_pointer_type<T> create(Args&&... args)
	{
		return std::make_shared<T>(std::forward<Args>(args)...);
	}

	template<typename T>
	static object_pointer_type<T> clone(T const& src)
	{
		return std::make_shared<T>(src);
	}

	template<typename T>
	static void destroy(object_pointer_type<T> const&) noexcept
	{
		// do nothing with reference-counted object
	}

	template<typename T>
	static constexpr size_t object_size(object_pointer_type<T> const&) noexcept
	{
		return sizeof(T);
	}
};

} // namespace v8pp
