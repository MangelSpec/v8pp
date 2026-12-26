#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "v8pp/config.hpp"
#include "v8pp/v8_compat.hpp"

namespace v8pp {
class context;
} // namespace v8pp

namespace v8pp::detail {

// GetNumberOfDataSlots() is not constexpr in the supported V8 SDKs.
static_assert(V8PP_ISOLATE_DATA_SLOT >= 0 && V8PP_ISOLATE_DATA_SLOT < v8::internal::Internals::kNumIsolateDataSlots,
	"V8PP_ISOLATE_DATA_SLOT must name an available V8 isolate data slot.");

struct callback_group;

// A callback record supplies its own queue link. Retiring one from a
// destructor or a weak callback must not allocate or run user code.
struct deferred_destruction
{
	using action = void (*)(deferred_destruction*);
	deferred_destruction* next = nullptr;
	action run = nullptr;
};

class registration_lifetime
{
public:
	registration_lifetime() = default;
	virtual ~registration_lifetime() = default;
	registration_lifetime(registration_lifetime const&) = delete;
	registration_lifetime& operator=(registration_lifetime const&) = delete;
	registration_lifetime(registration_lifetime&&) = delete;
	registration_lifetime& operator=(registration_lifetime&&) = delete;

	virtual bool idle() const noexcept = 0;
};

// The isolate slot owns this state until the last registration, dispatch and
// deferred destruction have finished. The isolate lock serializes all access.
struct native_dispatch_state
{
	using context_registry = std::unordered_map<uint64_t, context*>;

	explicit native_dispatch_state(v8::Isolate* isolate) : isolate(isolate) {}

	static native_dispatch_state* get(v8::Isolate* isolate);
	static native_dispatch_state& ensure(v8::Isolate* isolate);
	static void add_context(v8::Isolate* isolate, uint64_t id = 0, context* owner = nullptr);
	[[nodiscard]] static bool remove_context(v8::Isolate* isolate, uint64_t id = 0);
	void defer(deferred_destruction& item, deferred_destruction::action run) noexcept;
	void drain();
	void release_if_idle();

	v8::Isolate* isolate;
	std::unique_ptr<registration_lifetime> registrations;
	// A header-only host and its plugins have separate function statics.
	// The isolate must own their common generation and plugin lifetimes.
	std::shared_ptr<callback_group> callbacks;
	std::unique_ptr<context_registry> contexts;
	std::vector<std::shared_ptr<void>> plugin_images;
	deferred_destruction* first_pending = nullptr;
	deferred_destruction* last_pending = nullptr;
	std::exception_ptr deferred_error;
	size_t context_owners = 0;
	size_t pending_callbacks = 0;
	size_t depth = 0;
	// Recheck a borrowed receiver only when a nested call retired a registration.
	size_t retirements = 0;
	bool draining = false;
	bool disposing = false;
};

class native_dispatch_scope
{
public:
	explicit native_dispatch_scope(v8::Isolate* isolate);
	~native_dispatch_scope();

	native_dispatch_scope(native_dispatch_scope const&) = delete;
	native_dispatch_scope& operator=(native_dispatch_scope const&) = delete;

private:
	native_dispatch_state& state_;
};

class native_disposal_scope
{
public:
	explicit native_disposal_scope(v8::Isolate* isolate);
	~native_disposal_scope();

	native_disposal_scope(native_disposal_scope const&) = delete;
	native_disposal_scope& operator=(native_disposal_scope const&) = delete;

private:
	native_dispatch_state& state_;
};

void check_native_publication(v8::Isolate* isolate);

// Weak callbacks queue destruction here. The isolate owner runs the queue
// outside GC and while a context is available to reentrant native destructors.
template<typename Destroy>
void defer_native_destruction(v8::Isolate* isolate, Destroy destroy)
{
	struct task final : deferred_destruction
	{
		explicit task(Destroy&& destroy) : destroy(std::move(destroy)) {}
		Destroy destroy;
	};
	auto& state = native_dispatch_state::ensure(isolate);
	auto pending = std::make_unique<task>(std::move(destroy));
	state.defer(*pending.release(),
		[](deferred_destruction* item)
		{
			std::unique_ptr<task> owner(static_cast<task*>(item));
			owner->destroy();
		});
}

void drain_native_destructions(v8::Isolate* isolate);
void dispose_native_registrations(v8::Isolate* isolate, std::exception_ptr* deferred_error = nullptr);

} // namespace v8pp::detail

namespace v8pp {

/// Run native destruction queued by V8 collection. Call from the isolate
/// owner with its lock held and a context entered, after GC or message pumping.
using detail::drain_native_destructions;

} // namespace v8pp

#if V8PP_HEADER_ONLY
#include "v8pp/native_dispatch.ipp"
#endif
