// Compile with the host's Win32 flags absent, already defined, or with
// windows.h included first. A header must leave the caller's macros intact.
#if defined(V8PP_TEST_WINDOWS_FIRST)
#undef NOMINMAX
#include <windows.h>
#elif defined(NOMINMAX) && defined(WIN32_LEAN_AND_MEAN)
#define V8PP_TEST_WIN32_FLAGS
#endif

#include <v8pp/class.hpp>
#include <v8pp/context.hpp>
#include <v8pp/module.hpp>
#include <v8pp/string_utils.hpp>

#if defined(V8PP_TEST_WINDOWS_FIRST)
static_assert(min(1, 2) == 1 && max(1, 2) == 2);
#elif defined(V8PP_TEST_WIN32_FLAGS)
static_assert(NOMINMAX == 1 && WIN32_LEAN_AND_MEAN == 1);
#elif defined(NOMINMAX) || defined(WIN32_LEAN_AND_MEAN) || defined(min) || defined(max)
#error "Including v8pp changed the host's Win32 macros"
#endif
