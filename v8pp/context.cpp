#include "v8pp/context.hpp"
#include "v8pp/config.hpp"
#include "v8pp/convert.hpp"
#include "v8pp/function.hpp"
#include "v8pp/module.hpp"
#include "v8pp/class.hpp"
#include "v8pp/string_utils.hpp"
#include "v8pp/throw_ex.hpp"

#include <atomic>
#include <bit>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

#if V8PP_ENABLE_MANAGED_WRAPPERS
#include <v8-cppgc.h>
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace v8pp {

#if V8PP_ENABLE_MANAGED_WRAPPERS
static void* managed_wrapper_marker() noexcept
{
	// V8 stores a non-const void pointer. Only this address is significant.
	static char marker;
	return &marker;
}

bool detail::has_managed_wrappers(v8::Isolate* isolate) noexcept
{
	// An external isolate can have an attached heap with an independent tag space.
	return isolate && isolate->GetData(V8PP_MANAGED_WRAPPERS_DATA_SLOT) == managed_wrapper_marker();
}
#endif

namespace {

context& callback_context(v8::Isolate* isolate, uint64_t id, char const* error)
{
	// The isolate lock serializes lookup with context moves and destruction.
	if (auto* state = detail::native_dispatch_state::get(isolate); state && state->contexts)
	{
		auto const& contexts = *state->contexts;
		if (auto const it = contexts.find(id); it != contexts.end())
		{
			return *it->second;
		}
	}
	throw std::runtime_error(error);
}

} // namespace

struct context::dynamic_module
{
	std::shared_ptr<void> handle;
	v8::Global<v8::Value> exports;
};

void context::load_module(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	v8::Isolate* isolate = args.GetIsolate();

	v8::EscapableHandleScope scope(isolate);
	v8::Local<v8::Value> result;
	v8::TryCatch try_catch(isolate);
	try
	{
		std::string const name = from_v8<std::string>(isolate, args[0], "");
		if (name.empty())
		{
			throw std::runtime_error("load_module: require module name string argument");
		}

		auto const id = detail::callback_data_as<v8::BigInt>(args.Data())->Uint64Value();
		auto const find_context = [isolate, id]() -> context&
		{
			return callback_context(isolate, id, "require() called on destroyed context");
		};
		auto& ctx = find_context();
		if (!ctx.modules_)
		{
			ctx.modules_ = std::make_unique<module_cache>();
		}
		if (auto const it = ctx.modules_->find(name); it != ctx.modules_->end())
		{
			result = it->second.exports.Get(isolate);
		}
		else
		{
			std::string filename = ctx.lib_path_;
			if (!filename.empty())
			{
				filename += static_cast<char>(std::filesystem::path::preferred_separator);
			}
			filename += name;
			if (filename.contains('\0'))
			{
				throw std::runtime_error("load_module: invalid module filename");
			}
			if (!filename.ends_with(V8PP_PLUGIN_SUFFIX))
			{
				filename += V8PP_PLUGIN_SUFFIX;
			}

			dynamic_module module;
#if defined(_WIN32)
			auto const path = utf8_to_wide(filename);
			// Limit loader diagnostics to this thread and restore the host's mode
			// before allocating a control block or calling the plugin.
			auto const mode = ::GetThreadErrorMode();
			auto const changed = ::SetThreadErrorMode(mode | SEM_NOOPENFILEERRORBOX, nullptr);
			auto const handle = ::LoadLibraryW(path.c_str());
			if (changed)
			{
				::SetThreadErrorMode(mode, nullptr);
			}
			if (handle)
			{
				module.handle = std::shared_ptr<void>(handle, &::FreeLibrary);
			}
#else
			if (auto* handle = ::dlopen(filename.c_str(), RTLD_LAZY))
			{
				module.handle = std::shared_ptr<void>(handle, &::dlclose);
			}
#endif

			if (!module.handle)
			{
				throw std::runtime_error("load_module(" + name + "): could not load shared library " + filename);
			}
#if defined(_WIN32)
			auto const sym = ::GetProcAddress(static_cast<HMODULE>(module.handle.get()), V8PP_STRINGIZE(V8PP_PLUGIN_INIT_PROC_NAME));
#else
			auto const sym = ::dlsym(module.handle.get(), V8PP_STRINGIZE(V8PP_PLUGIN_INIT_PROC_NAME));
#endif
			if (!sym)
			{
				throw std::runtime_error("load_module(" + name +
					"): initialization function " V8PP_STRINGIZE(V8PP_PLUGIN_INIT_PROC_NAME) " not found in " + filename);
			}

			using module_init_proc = v8::Local<v8::Value> (*)(v8::Isolate*);
			auto const init_proc = std::bit_cast<module_init_proc>(sym);
			detail::external_data::retain_resource(isolate, module.handle);
			result = init_proc(isolate);
			if (try_catch.HasCaught())
			{
				try_catch.ReThrow();
				return;
			}
			if (result.IsEmpty())
			{
				throw std::runtime_error("load_module(" + name + "): initialization failed");
			}
			module.exports.Reset(isolate, result);
			// Initializers can call back into the host and move the context.
			find_context().modules_->emplace(name, std::move(module));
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
		detail::throw_unknown_exception(isolate, try_catch);
	}
	if (try_catch.HasCaught())
	{
		try_catch.ReThrow();
	}
	else
	{
		args.GetReturnValue().Set(scope.Escape(result));
	}
}

void context::run_file(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	v8::Isolate* isolate = args.GetIsolate();

	v8::EscapableHandleScope scope(isolate);
	v8::Local<v8::Value> result;
	v8::TryCatch try_catch(isolate);
	try
	{
		std::string const filename = from_v8<std::string>(isolate, args[0], "");
		if (filename.empty())
		{
			throw std::runtime_error("run_file: require filename string argument");
		}

		auto const id = detail::callback_data_as<v8::BigInt>(args.Data())->Uint64Value();
		result = callback_context(isolate, id, "run() called on destroyed context").run_file(filename);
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
	else
	{
		args.GetReturnValue().Set(scope.Escape(result));
	}
}

v8::Isolate* context::create_isolate(v8::ArrayBuffer::Allocator* allocator)
{
	std::unique_ptr<v8::ArrayBuffer::Allocator> default_allocator;
	if (!allocator)
	{
		default_allocator.reset(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
		allocator = default_allocator.get();
	}

	v8::Isolate::CreateParams create_params;
	create_params.array_buffer_allocator = allocator;

	v8::Isolate* isolate = v8::Isolate::New(create_params);
	if (isolate)
	{
		default_allocator.release();
	}
	return isolate;
}

context::owned_managed_isolate context::create_isolate(v8::Platform& platform, v8::ArrayBuffer::Allocator* allocator)
{
#if V8PP_ENABLE_MANAGED_WRAPPERS
	v8::Isolate::CreateParams create_params;
	if (allocator)
	{
		create_params.array_buffer_allocator = allocator;
	}
	else
	{
		create_params.array_buffer_allocator_shared.reset(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
	}

	auto heap = v8::CppHeap::Create(&platform, v8::CppHeapCreateParams({}));
	owned_managed_isolate isolate(v8::Isolate::New(create_params));
	if (!isolate)
	{
		throw std::runtime_error("could not create V8 isolate");
	}
	{
		v8::Isolate::Scope scope(isolate.get());
		// The pinned V8's CreateParams ownership path terminates the heap but
		// leaves its allocation behind. Retain ownership via AttachCppHeap.
		isolate->AttachCppHeap(heap.get());
		isolate->SetData(V8PP_MANAGED_WRAPPERS_DATA_SLOT, managed_wrapper_marker());
		isolate.get_deleter().heap_ = heap.release();
	}
	return isolate;
#else
	(void)platform;
	(void)allocator;
	throw std::logic_error("managed V8 wrappers are disabled in this build");
#endif
}

void context::managed_isolate_deleter::operator()(v8::Isolate* isolate) const noexcept
{
#if V8PP_ENABLE_MANAGED_WRAPPERS
	std::unique_ptr<v8::CppHeap> heap(heap_);
	if (heap)
	{
		v8::Locker lock(isolate);
		v8::Isolate::Scope scope(isolate);
		isolate->DetachCppHeap();
		isolate->SetData(V8PP_MANAGED_WRAPPERS_DATA_SLOT, nullptr);
		heap->Terminate();
	}
#endif
	isolate->Dispose();
}

context::context(v8::Isolate* isolate, v8::ArrayBuffer::Allocator* allocator, bool add_default_global_methods, bool enter_context,
	v8::Local<v8::ObjectTemplate> global)
	: context(options{ .isolate = isolate,
		  .allocator = allocator,
		  .global = global,
		  .add_default_global_methods = add_default_global_methods,
		  .enter_context = enter_context })
{
}

context::context(options const& opts)
	: own_isolate_(opts.isolate == nullptr)
	, enter_context_(opts.enter_context)
	, managed_isolate_(own_isolate_ && opts.managed_wrapper_platform ? create_isolate(*opts.managed_wrapper_platform, opts.allocator) :
																	   owned_managed_isolate{})
	, isolate_(opts.isolate    ? opts.isolate :
			  managed_isolate_ ? managed_isolate_.get() :
								 create_isolate(opts.allocator))
{
	if (own_isolate_)
	{
		if (!isolate_)
		{
			throw std::runtime_error("could not create V8 isolate");
		}
		isolate_->Enter();
		if (!opts.allocator && !managed_isolate_)
		{
			// take ownership over the new allocator created in create_isolate()
			array_buffer_allocator_.reset(isolate_->GetArrayBufferAllocator());
		}
	}

	try
	{
		v8::HandleScope scope(isolate_);
		auto global = opts.global;
		if (global.IsEmpty())
		{
			global = v8::ObjectTemplate::New(isolate_);
		}

		if (opts.add_default_global_methods)
		{
			// A saved callback can outlive every context and the old isolate slot.
			// The counter only supplies unique IDs. The isolate lock publishes state.
			static std::atomic<uint64_t> next_callback_id{ 1 };
			callback_id_ = next_callback_id.fetch_add(1, std::memory_order_relaxed);
			v8::Local<v8::Value> data = v8::BigInt::NewFromUnsigned(isolate_, callback_id_);
			global->Set(isolate_, "require", v8::FunctionTemplate::New(isolate_, context::load_module, data));
			global->Set(isolate_, "run", v8::FunctionTemplate::New(isolate_, context::run_file, data));
		}

		v8::Local<v8::Context> impl = v8::Context::New(isolate_, nullptr, global);
		if (impl.IsEmpty())
		{
			throw std::runtime_error("could not create V8 context");
		}
		detail::native_dispatch_state::add_context(isolate_, callback_id_, this);
		impl_.Reset(isolate_, impl);
		if (enter_context_)
		{
			impl->Enter();
		}
	}
	catch (...)
	{
		if (own_isolate_)
		{
			isolate_->Exit();
			if (managed_isolate_)
			{
				managed_isolate_.reset();
			}
			else
			{
				isolate_->Dispose();
			}
		}
		throw;
	}
}

context::context(context&& src) noexcept
	: own_isolate_(std::exchange(src.own_isolate_, false))
	, enter_context_(std::exchange(src.enter_context_, false))
	, managed_isolate_(std::move(src.managed_isolate_))
	, isolate_(std::exchange(src.isolate_, nullptr))
	, impl_(std::move(src.impl_))
	, array_buffer_allocator_(std::move(src.array_buffer_allocator_))
	, callback_id_(std::exchange(src.callback_id_, 0))
	, modules_(std::move(src.modules_))
	, lib_path_(std::move(src.lib_path_))
{
	if (callback_id_)
	{
		detail::native_dispatch_state::get(isolate_)->contexts->at(callback_id_) = this;
	}
}

context& context::operator=(context&& src) noexcept
{
	if (&src != this)
	{
		destroy();

		own_isolate_ = std::exchange(src.own_isolate_, false);
		enter_context_ = std::exchange(src.enter_context_, false);
		managed_isolate_ = std::move(src.managed_isolate_);
		isolate_ = std::exchange(src.isolate_, nullptr);
		array_buffer_allocator_ = std::move(src.array_buffer_allocator_);
		callback_id_ = std::exchange(src.callback_id_, 0);
		impl_ = std::move(src.impl_);
		modules_ = std::move(src.modules_);
		lib_path_ = std::move(src.lib_path_);
		if (callback_id_)
		{
			detail::native_dispatch_state::get(isolate_)->contexts->at(callback_id_) = this;
		}
	}
	return *this;
}

context::~context()
{
	destroy();
}

void context::destroy()
{
	if (isolate_ == nullptr && impl_.IsEmpty())
	{
		// moved out state
		return;
	}

	bool const last_owner = detail::native_dispatch_state::remove_context(isolate_, std::exchange(callback_id_, 0));
	std::vector<std::shared_ptr<void>> plugin_images;
	std::exception_ptr cleanup_error;
	if (own_isolate_)
	{
		v8::HandleScope handles(isolate_);
		v8::Context::Scope scope(impl());
		plugin_images = dispose_bindings(isolate_, &cleanup_error);
	}
	else if (last_owner)
	{
		v8::HandleScope handles(isolate_);
		v8::Context::Scope scope(impl());
		cleanup(isolate_);
	}

	// Each module destroys its Global before releasing the plugin image.
	modules_.reset();

	if (enter_context_)
	{
		v8::HandleScope handles(isolate_);
		to_local(isolate_, impl_)->Exit();
	}
	impl_.Reset();

	if (own_isolate_)
	{
		isolate_->Exit();
		if (managed_isolate_)
		{
			managed_isolate_.reset();
		}
		else
		{
			isolate_->Dispose();
		}
	}
	isolate_ = nullptr;
	array_buffer_allocator_.reset();
	if (cleanup_error)
	{
		try
		{
			std::rethrow_exception(cleanup_error);
		}
		catch (std::exception const& error)
		{
			std::fprintf(stderr, "Native wrapper destruction failed: %s\n", error.what());
		}
		catch (...)
		{
			std::fputs("Native wrapper destruction failed\n", stderr);
		}
	}
}

context& context::value(std::string_view name, v8::Local<v8::Value> value)
{
	if (value.IsEmpty())
	{
		throw std::invalid_argument("cannot bind an empty global value");
	}
	v8::HandleScope scope(isolate_);
	// A user-defined setter can throw. Leave its exception for the caller's TryCatch.
	global()->Set(isolate_->GetCurrentContext(), to_v8(isolate_, name), value).FromMaybe(false);
	return *this;
}

context& context::module(std::string_view name, v8pp::module& m)
{
	return value(name, m.new_instance());
}

v8::Local<v8::Value> context::run_file(std::string const& filename)
{
	if (filename.contains('\0'))
	{
		throw std::runtime_error("invalid script filename");
	}
#if defined(_WIN32)
	std::ifstream stream(std::filesystem::path{ utf8_to_wide(filename) });
#else
	std::ifstream stream(filename);
#endif
	if (!stream)
	{
		throw std::runtime_error("could not locate file " + filename);
	}

	return run_script(std::string(std::istreambuf_iterator<char>(stream), {}), filename);
}

namespace {

v8::MaybeLocal<v8::Script> compile_source(
	v8::Isolate* isolate, v8::Local<v8::Context> context, std::string_view source, std::string_view filename)
{
#if V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 2)
	v8::ScriptOrigin origin(to_v8(isolate, filename));
#elif V8_MAJOR_VERSION > 9 || (V8_MAJOR_VERSION == 9 && V8_MINOR_VERSION >= 7)
	v8::ScriptOrigin origin(isolate, to_v8(isolate, filename));
#else
	v8::ScriptOrigin origin(to_v8(isolate, filename));
#endif
	return v8::Script::Compile(context, to_v8(isolate, source), &origin);
}

} // namespace

v8::Local<v8::Script> context::compile_script(std::string_view source, std::string_view filename)
{
	v8::EscapableHandleScope scope(isolate_);
	v8::Local<v8::Script> script;
	if (!compile_source(isolate_, isolate_->GetCurrentContext(), source, filename).ToLocal(&script))
	{
		return {};
	}
	return scope.Escape(script);
}

v8::Local<v8::Value> context::run_script(std::string_view source, std::string_view filename)
{
	v8::EscapableHandleScope scope(isolate_);
	v8::Local<v8::Context> context = isolate_->GetCurrentContext();
	v8::Local<v8::Script> script;
	v8::Local<v8::Value> result;
	if (!compile_source(isolate_, context, source, filename).ToLocal(&script) || !script->Run(context).ToLocal(&result))
	{
		return {};
	}
	return scope.Escape(result);
}

} // namespace v8pp
