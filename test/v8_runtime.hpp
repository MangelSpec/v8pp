#pragma once

#include <memory>
#include <stdexcept>

#include "v8pp/context.hpp"
#include <libplatform/libplatform.h>

#if V8PP_ENABLE_MANAGED_WRAPPERS
#include <cppgc/platform.h>
#endif

namespace v8pp::test {

// One process-wide platform outlives every test or benchmark isolate.
class runtime
{
public:
	explicit runtime(char const* executable)
	{
		v8::V8::SetFlagsFromString("--expose_gc");
		v8::V8::InitializeExternalStartupData(executable);
		platform_ = v8::platform::NewDefaultPlatform();
		v8::V8::InitializePlatform(platform_.get());
		v8::V8::Initialize();
#if V8PP_ENABLE_MANAGED_WRAPPERS
		cppgc::InitializeProcess();
		managed_platform_ = platform_.get();
#endif
	}

	runtime(runtime const&) = delete;
	runtime& operator=(runtime const&) = delete;

	~runtime()
	{
#if V8PP_ENABLE_MANAGED_WRAPPERS
		managed_platform_ = nullptr;
		cppgc::ShutdownProcess();
#endif
		v8::V8::Dispose();
#if V8_MAJOR_VERSION > 9 || (V8_MAJOR_VERSION == 9 && V8_MINOR_VERSION >= 8)
		v8::V8::DisposePlatform();
#else
		v8::V8::ShutdownPlatform();
#endif
	}

	static v8::Platform* managed_platform() noexcept { return managed_platform_; }

	static context make_context()
	{
		context ctx(context::options{ .managed_wrapper_platform = managed_platform_ });
		if (ctx.has_managed_wrappers(ctx.isolate()) != (managed_platform_ != nullptr))
		{
			throw std::logic_error("isolate did not select the requested wrapper backend");
		}
		return ctx;
	}

private:
	std::unique_ptr<v8::Platform> platform_;
	inline static v8::Platform* managed_platform_ = nullptr;
};

} // namespace v8pp::test
