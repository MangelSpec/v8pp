#include "v8pp/function.hpp"

#include <algorithm>

namespace v8pp::detail {

V8PP_IMPL external_data::pin const*& external_data::result_scope::current()
{
	static thread_local pin const* active_result = nullptr;
	return active_result;
}

V8PP_IMPL external_data::group::~group()
{
	revoke();
}

V8PP_IMPL void external_data::group::revoke()
{
	// A destructor released by revocation can itself reenter binding cleanup.
	auto state = state_;
	external_data::revoke(*state);
}

V8PP_IMPL external_data::unpublished_record external_data::allocate_record(v8::Isolate* isolate)
{
	check_native_publication(isolate);
	// Allocate and free the record in the same module when a plugin has a separate CRT.
	return unpublished_record(new record(isolate), [](record* entry) { delete entry; });
}

V8PP_IMPL v8::Local<v8::Value> external_data::publish(unpublished_record entry, group* owner)
{
	auto* isolate = entry->isolate;
	auto& dispatch = native_dispatch_state::ensure(isolate);
	if (!dispatch.callbacks)
	{
		dispatch.callbacks = std::make_shared<group_state>();
	}
	entry->dispatch = &dispatch;
	entry->generation = dispatch.callbacks;
	if (owner)
	{
		entry->class_group = owner->state_;
	}

	v8::EscapableHandleScope scope(isolate);
	auto& template_handle = entry->generation->carrier_template;
	if (template_handle.IsEmpty())
	{
		auto carrier_template = v8::ObjectTemplate::New(isolate);
		carrier_template->SetInternalFieldCount(1);
		template_handle.Reset(isolate, carrier_template);
	}

	auto context = isolate->GetCurrentContext();
	if (context.IsEmpty())
	{
		context = v8::Context::New(isolate);
	}
	v8::Local<v8::Object> carrier;
	if (!template_handle.Get(isolate)->NewInstance(context).ToLocal(&carrier))
	{
		throw std::runtime_error("could not create native callback data");
	}
	if (!entry->live())
	{
		throw std::runtime_error("native binding has been retired");
	}

	entry->generation->records.insert(entry.get());
	if (entry->class_group)
	{
		try
		{
			entry->class_group->records.insert(entry.get());
		}
		catch (...)
		{
			entry->generation->records.erase(entry.get());
			throw;
		}
	}

	set_aligned_pointer(carrier, 0, entry.get());
	entry->release = entry.get_deleter();
	entry->carrier.Reset(isolate, carrier);
	entry->carrier.SetWeak(entry.get(), &weak_clear, v8::WeakCallbackType::kParameter);
	entry.release();
	return scope.Escape(carrier);
}

V8PP_IMPL void external_data::weak_clear(v8::WeakCallbackInfo<record> const& info)
{
	auto* entry = info.GetParameter();
	entry->carrier.Reset();
	// Cleanup can release the payload between passes. V8 still holds the record.
	entry->weak_pending = true;
	++entry->dispatch->pending_callbacks;
	info.SetSecondPassCallback(&weak_dispose);
}

V8PP_IMPL void external_data::weak_dispose(v8::WeakCallbackInfo<record> const& info)
{
	auto* entry = info.GetParameter();
	auto& dispatch = *entry->dispatch;
	--dispatch.pending_callbacks;
	entry->weak_pending = false;
	if (!entry->retired)
	{
		clear(entry);
	}
	else if (!entry->active)
	{
		destroy_record(entry);
	}
	dispatch.release_if_idle();
}

V8PP_IMPL void external_data::clear(record* entry)
{
	if (!entry->carrier.IsEmpty())
	{
		auto* isolate = entry->isolate;
		v8::HandleScope scope(isolate);
		set_aligned_pointer(entry->carrier.Get(isolate), 0, nullptr);
		entry->carrier.Reset();
	}

	entry->generation->records.erase(entry);
	if (entry->class_group)
	{
		entry->class_group->records.erase(entry);
	}
	entry->retired = true;
	if (!entry->active)
	{
		destroy_record(entry);
	}
}

V8PP_IMPL void external_data::destroy_record(record* entry) noexcept
{
	if (!entry->destroy)
	{
		if (!entry->weak_pending)
		{
			entry->release(entry);
		}
		return;
	}

	// Either the queue or V8's second pass can run first. Keep the record
	// pinned while queued and leave V8 a tombstone if the queue runs first.
	++entry->active;
	entry->dispatch->defer(*entry,
		[](deferred_destruction* item)
		{
			auto* pending = static_cast<record*>(item);
			--pending->active;
			if (pending->weak_pending)
			{
				auto destroy = std::exchange(pending->destroy, nullptr);
				destroy(pending->payload);
			}
			else
			{
				pending->release(pending);
			}
		});
}

V8PP_IMPL void external_data::revoke(group_state& state)
{
	state.live = false;
	state.binding = nullptr;
	while (!state.records.empty())
	{
		clear(*state.records.begin());
	}
	state.carrier_template.Reset();
}

V8PP_IMPL void external_data::retain_resource(v8::Isolate* isolate, std::shared_ptr<void> resource)
{
	check_native_publication(isolate);
	auto& resources = native_dispatch_state::ensure(isolate).plugin_images;
	auto const same_handle = [&resource](auto const& held)
	{
		return held.get() == resource.get();
	};
	if (std::ranges::none_of(resources, same_handle))
	{
		resources.push_back(std::move(resource));
	}
}

V8PP_IMPL void external_data::revoke_all(v8::Isolate* isolate)
{
	if (auto* state = native_dispatch_state::get(isolate); state && state->callbacks)
	{
		auto generation = std::move(state->callbacks);
		revoke(*generation);
	}
}

V8PP_IMPL std::vector<std::shared_ptr<void>> external_data::take_resources(v8::Isolate* isolate)
{
	if (auto* state = native_dispatch_state::get(isolate))
	{
		return std::exchange(state->plugin_images, {});
	}
	return {};
}

} // namespace v8pp::detail
