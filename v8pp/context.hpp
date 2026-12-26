#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "v8pp/v8_compat.hpp"

#include "v8pp/convert.hpp"
#include "v8pp/function.hpp"
#include "v8pp/managed_wrappers.hpp"
#include "v8pp/overload.hpp"

namespace v8 {
class CppHeap;
} // namespace v8

namespace v8pp {

class module;

template<typename T, typename Traits>
class class_;

/// V8 isolate and context wrapper. Serialize access, moves and destruction
/// with the isolate's other work. A borrowed isolate must outlive the context.
class context
{
public:
	/// Create a portable isolate. The caller owns the allocator and the isolate.
	/// With a null allocator, retrieve the new allocator with GetArrayBufferAllocator().
	/// Call dispose_bindings in a live context before disposing the isolate.
	[[nodiscard]] static v8::Isolate* create_isolate(v8::ArrayBuffer::Allocator* allocator = nullptr);

	struct managed_isolate_deleter
	{
		// unique_ptr checks default construction before context is complete.
		managed_isolate_deleter() noexcept : heap_(nullptr) {}
		void operator()(v8::Isolate* isolate) const noexcept;

	private:
		friend class context;
		// Keep the deleter layout independent of the selected wrapper backend.
		[[maybe_unused]] v8::CppHeap* heap_;
	};
	using owned_managed_isolate = std::unique_ptr<v8::Isolate, managed_isolate_deleter>;

	/// Explicitly reserve v8pp's wrapper tag and slot on a new isolate.
	/// The V8 platform owner must initialize cppgc before creation and shut it
	/// down after all managed isolates are destroyed. A supplied allocator is
	/// borrowed. The default allocator and managed heap belong to the result.
	/// Call dispose_bindings while a context is still usable, retain its result
	/// through isolate disposal, and leave all V8 scopes before destroying this owner.
	[[nodiscard]] static owned_managed_isolate create_isolate(v8::Platform& platform, v8::ArrayBuffer::Allocator* allocator = nullptr);

	static bool has_managed_wrappers(v8::Isolate* isolate) noexcept { return detail::has_managed_wrappers(isolate); }

	struct options
	{
		v8::Isolate* isolate = nullptr;
		v8::ArrayBuffer::Allocator* allocator = nullptr;
		v8::Local<v8::ObjectTemplate> global = {};
		bool add_default_global_methods = true;
		bool enter_context = true;
		/// Opt in for a new isolate. A supplied isolate keeps its existing mode.
		v8::Platform* managed_wrapper_platform = nullptr;
	};

	/// Create context with optional existing v8::Isolate
	/// and v8::ArrayBuffer::Allocator,
	/// and add default global methods (`require()`, `run()`)
	/// and enter the created v8 context
	/// Bindings are shared by contexts and context stores on an isolate and are
	/// cleaned up when the last such owner is destroyed.
	/// A borrowed isolate's host calls dispose_bindings in a live context at final
	/// teardown and keeps the returned plugin handles through isolate disposal.
	explicit context(v8::Isolate* isolate = nullptr, v8::ArrayBuffer::Allocator* allocator = nullptr,
		bool add_default_global_methods = true, bool enter_context = true, v8::Local<v8::ObjectTemplate> global = {});

	explicit context(options const& opts);

	context(context const&) = delete;
	context& operator=(context const&) = delete;

	context(context&&) noexcept;
	context& operator=(context&&) noexcept;

	~context();

	/// V8 isolate associated with this context
	v8::Isolate* isolate() const { return isolate_; }

	/// V8 context implementation. Requires an active HandleScope on its isolate.
	v8::Local<v8::Context> impl() const { return to_local(isolate_, impl_); }

	/// Global object in this context
	v8::Local<v8::Object> global() { return impl()->Global(); }

	/// UTF-8 library search path
	std::string const& lib_path() const { return lib_path_; }

	/// Set new library search path
	void set_lib_path(std::string const& lib_path) { lib_path_ = lib_path; }

	/// Run a script from a UTF-8 filename. Throws if the file cannot be opened.
	/// Returns an empty handle on script failure. Use v8::TryCatch to inspect it.
	/// Must be invoked in a v8::HandleScope
	v8::Local<v8::Value> run_file(std::string const& filename);

	/// Compile in the current V8 context without running the script. The returned
	/// handle belongs to the caller's HandleScope. An empty handle indicates failure.
	[[nodiscard]] v8::Local<v8::Script> compile_script(std::string_view source, std::string_view filename = "");

	/// Compile and run source in the current V8 context. Use compile_script for repeated runs.
	v8::Local<v8::Value> run_script(std::string_view source, std::string_view filename = "");

	/// Set a global value. A throwing JavaScript setter is reported to v8::TryCatch.
	context& value(std::string_view name, v8::Local<v8::Value> value);

	/// Set module to the context global object
	context& module(std::string_view name, v8pp::module& m);

	/// Set functions to the context global object
	template<typename Function, typename Traits = raw_ptr_traits>
	requires detail::is_callable<std::decay_t<Function>>::value
	context& function(std::string_view name, Function&& func)
	{
		return value(name, wrap_function<Function, Traits>(isolate_, name, std::forward<Function>(func)));
	}

	/// Set a Fast API function to the context global object
	template<auto FuncPtr, typename Traits = raw_ptr_traits>
	context& function(std::string_view name, fast_function<FuncPtr>)
	{
		return value(name, wrap_function<FuncPtr, Traits>(isolate_, name, fast_function<FuncPtr>{}));
	}

	/// Set functions with default parameter values to the context global object
	template<typename Function, typename... Defs, typename Traits = raw_ptr_traits>
	context& function(std::string_view name, Function&& func, v8pp::defaults<Defs...> defs)
	{
		using Fun = std::decay_t<Function>;
		static_assert(detail::is_callable<Fun>::value, "Function must be callable");
		return value(name, wrap_function<Function, Traits>(isolate_, name, std::forward<Function>(func), std::move(defs)));
	}

	/// Set multiple overloaded functions to the context global object
	template<typename F1, typename F2, typename... Fs, typename Traits = raw_ptr_traits>
	requires(detail::is_callable<std::decay_t<F2>>::value || std::is_member_function_pointer_v<std::decay_t<F2>> ||
		is_overload_entry<std::decay_t<F2>>::value)
	context& function(std::string_view name, F1&& f1, F2&& f2, Fs&&... fs)
	{
		return value(name, wrap_overload<Traits>(isolate_, name, std::forward<F1>(f1), std::forward<F2>(f2), std::forward<Fs>(fs)...));
	}

	/// Set class to the context global object
	template<typename T, typename Traits>
	context& class_(std::string_view name, v8pp::class_<T, Traits>& cl)
	{
		v8::HandleScope scope(isolate_);
		cl.class_function_template()->SetClassName(v8pp::to_v8_name(isolate_, name));
		return value(name, detail::checked_local(cl.js_function_template()->GetFunction(isolate_->GetCurrentContext())));
	}

private:
	void destroy();

	bool own_isolate_;
	bool enter_context_;
	owned_managed_isolate managed_isolate_;
	v8::Isolate* isolate_;
	v8::Global<v8::Context> impl_;
	std::unique_ptr<v8::ArrayBuffer::Allocator> array_buffer_allocator_;
	uint64_t callback_id_ = 0;

	static void load_module(v8::FunctionCallbackInfo<v8::Value> const& args);
	static void run_file(v8::FunctionCallbackInfo<v8::Value> const& args);

	struct dynamic_module;
	using module_cache = std::map<std::string, dynamic_module>;
	// MSVC's map allocates even on move. Only contexts loading plugins need it.
	std::unique_ptr<module_cache> modules_;
	std::string lib_path_;
};

} // namespace v8pp
