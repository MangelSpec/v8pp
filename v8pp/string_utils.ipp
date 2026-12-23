#include "v8pp/string_utils.hpp"

#ifdef _WIN32
#include <stdexcept>
#include <system_error>
#include <utility>

// This implementation is also included by header-only consumers.
#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")

namespace v8pp::detail {

template<typename String, typename Convert>
String convert_windows_string(std::size_t input_size, char const* operation, Convert convert)
{
	if (input_size == 0)
	{
		return {};
	}

	if (!std::in_range<int>(input_size))
	{
		throw std::length_error("Input exceeds the Windows string length limit");
	}

	auto const length = static_cast<int>(input_size);
	int const size = convert(length, nullptr, 0);
	if (!size)
	{
		auto const error = GetLastError();
		throw std::system_error(static_cast<int>(error), std::system_category(), operation);
	}

	String result;
	DWORD error = ERROR_SUCCESS;
	result.resize_and_overwrite(size,
		[&](auto* out, std::size_t) noexcept
		{
			int const written = convert(length, out, size);
			if (!written)
			{
				error = GetLastError();
			}
			return written;
		});
	if (error != ERROR_SUCCESS)
	{
		throw std::system_error(static_cast<int>(error), std::system_category(), operation);
	}
	return result;
}

} // namespace v8pp::detail

namespace v8pp {

V8PP_IMPL std::wstring utf8_to_wide(std::string_view utf8)
{
	return detail::convert_windows_string<std::wstring>(utf8.size(), "MultiByteToWideChar",
		[utf8](int length, wchar_t* out, int size) noexcept { return MultiByteToWideChar(CP_UTF8, 0, utf8.data(), length, out, size); });
}

V8PP_IMPL std::string wide_to_utf8(std::wstring_view wide)
{
	return detail::convert_windows_string<std::string>(wide.size(), "WideCharToMultiByte", [wide](int length, char* out, int size) noexcept
		{ return WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, out, size, nullptr, nullptr); });
}

} // namespace v8pp
#endif
