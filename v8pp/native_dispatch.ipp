#include "v8pp/native_dispatch.hpp"

#include <stdexcept>
#include <utility>

namespace v8pp::detail {

V8PP_IMPL native_dispatch_state* native_dispatch_state::get(v8::Isolate* isolate)
{
	return static_cast<native_dispatch_state*>(isolate->GetData(V8PP_ISOLATE_DATA_SLOT));
}

V8PP_IMPL native_dispatch_state& native_dispatch_state::ensure(v8::Isolate* isolate)
{
	auto* state = get(isolate);
	if (!state)
	{
		state = new native_dispatch_state(isolate);
		isolate->SetData(V8PP_ISOLATE_DATA_SLOT, state);
	}
	return *state;
}

V8PP_IMPL void native_dispatch_state::add_context(v8::Isolate* isolate, uint64_t id, context* owner)
{
	check_native_publication(isolate);
	auto& state = ensure(isolate);
	// Storage contexts also keep bindings alive but have no run/require callbacks.
	if (id)
	{
		try
		{
			if (!state.contexts)
			{
				state.contexts = std::make_unique<context_registry>();
			}
			state.contexts->emplace(id, owner);
		}
		catch (...)
		{
			state.release_if_idle();
			throw;
		}
	}
	++state.context_owners;
}

V8PP_IMPL bool native_dispatch_state::remove_context(v8::Isolate* isolate, uint64_t id)
{
	auto& state = *get(isolate);
	if (id)
	{
		state.contexts->erase(id);
	}
	return --state.context_owners == 0;
}

V8PP_IMPL void native_dispatch_state::defer(deferred_destruction& item, deferred_destruction::action run) noexcept
{
	item.run = run;
	item.next = nullptr;
	if (last_pending)
	{
		last_pending->next = &item;
	}
	else
	{
		first_pending = &item;
	}
	last_pending = &item;
}

V8PP_IMPL void native_dispatch_state::drain()
{
	if (depth || draining || !first_pending || !isolate->InContext())
	{
		return;
	}
	v8::HandleScope scope(isolate);
	draining = true;
	while (auto* item = first_pending)
	{
		// Unlink before invocation. A destructor can enqueue more work or
		// release the record containing this link.
		first_pending = item->next;
		if (!first_pending)
		{
			last_pending = nullptr;
		}
		try
		{
			item->run(item);
		}
		catch (...)
		{
			if (!deferred_error)
			{
				deferred_error = std::current_exception();
			}
		}
	}
	draining = false;
}

V8PP_IMPL void native_dispatch_state::release_if_idle()
{
	if (!callbacks && !depth && !draining && !disposing && !deferred_error && !context_owners && !pending_callbacks &&
		plugin_images.empty() && !first_pending && (!registrations || registrations->idle()))
	{
		isolate->SetData(V8PP_ISOLATE_DATA_SLOT, nullptr);
		delete this;
	}
}

V8PP_IMPL native_dispatch_scope::native_dispatch_scope(v8::Isolate* isolate) : state_(native_dispatch_state::ensure(isolate))
{
	++state_.depth;
}

V8PP_IMPL native_dispatch_scope::~native_dispatch_scope()
{
	// With live bindings and no queued work, neither draining nor releasing can do anything.
	if (--state_.depth == 0 && (state_.first_pending || !state_.callbacks))
	{
		state_.drain();
		state_.release_if_idle();
	}
}

V8PP_IMPL native_disposal_scope::native_disposal_scope(v8::Isolate* isolate) : state_(native_dispatch_state::ensure(isolate))
{
	if (state_.depth || state_.draining || state_.disposing)
	{
		throw std::runtime_error("cannot dispose bindings during native dispatch or destruction");
	}
	state_.disposing = true;
}

V8PP_IMPL native_disposal_scope::~native_disposal_scope()
{
	state_.disposing = false;
	state_.release_if_idle();
}

V8PP_IMPL void check_native_publication(v8::Isolate* isolate)
{
	if (auto* state = native_dispatch_state::get(isolate); state && state->disposing)
	{
		throw std::runtime_error("cannot register a native binding during final disposal");
	}
}

V8PP_IMPL void drain_native_destructions(v8::Isolate* isolate)
{
	if (auto* state = native_dispatch_state::get(isolate))
	{
		if (state->depth || state->draining)
		{
			return;
		}
		state->drain();
		auto error = std::exchange(state->deferred_error, {});
		state->release_if_idle();
		if (error)
		{
			std::rethrow_exception(error);
		}
	}
}

} // namespace v8pp::detail
