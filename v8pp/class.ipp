#include "v8pp/class.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <tuple>
#include <utility>

#if V8PP_ENABLE_MANAGED_WRAPPERS
#include <cppgc/allocation.h>
#include <v8-cppgc.h>
#endif

namespace v8pp::detail {

static V8PP_IMPL std::string pointer_str(void const* ptr)
{
	std::string buf(sizeof(void*) * 2 + 3, 0); // +3 for 0x and \0 terminator
	int const len = std::snprintf(buf.data(), buf.size(), "%p", ptr);
	buf.resize(len < 0 ? 0 : static_cast<size_t>(len));
	return buf;
}

V8PP_IMPL class_info::class_info(type_info const& type, type_info const& traits, pointer_kind kind)
	: type(type), traits(traits), kind(kind), callbacks(*this)
{
}

V8PP_IMPL std::string class_info::class_name() const
{
	return class_name(type, traits);
}

V8PP_IMPL std::string class_info::class_name(type_info const& type, type_info const& traits)
{
	return "v8pp::class_<" + std::string(type.name()) + ", " + std::string(traits.name()) + ">";
}

V8PP_IMPL weak_wrapper::weak_wrapper(classes& state) : state(state)
{
}

V8PP_IMPL void weak_wrapper::reset_weak_handle()
{
	if (auto* handle = std::exchange(weak_handle, nullptr))
	{
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
		if (receiver_slot)
		{
			state.erase_receiver(std::exchange(receiver_slot, 0));
		}
#endif
		handle->Reset();
	}
}

V8PP_IMPL void weak_wrapper::make_weak(v8::Global<v8::Object>& handle)
{
	assert(!weak_handle && "Only one weak handle may track a wrapper");
	weak_handle = &handle;
	handle.SetWeak(
		this,
		[](v8::WeakCallbackInfo<weak_wrapper> const& first)
		{
			auto& entry = *first.GetParameter();
			entry.reset_weak_handle();
			auto*& head = entry.state.pending_weak_;
			entry.previous = &head;
			entry.next = head;
			if (head)
			{
				head->previous = &entry.next;
			}
			head = &entry;
			first.SetSecondPassCallback(
				[](v8::WeakCallbackInfo<weak_wrapper> const& second)
				{
					auto* entry = second.GetParameter();
					*entry->previous = entry->next;
					if (entry->next)
					{
						entry->next->previous = entry->previous;
					}
					entry->previous = nullptr;
					if (entry->detached)
					{
						auto& state = entry->state;
						delete entry;
						state.release_if_idle();
					}
					else
					{
						entry->collect();
					}
				});
		},
		v8::WeakCallbackType::kParameter);
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::object_registry(classes& state, v8::Isolate* isolate, type_info const& type, dtor_function&& dtor)
	: class_info(type, type_id<Traits>(), kind_of<Traits>)
	, state_(state)
	, isolate_(isolate)
	, dtor_(std::make_shared<dtor_function>(std::move(dtor)))
	, managed_wrappers_(has_managed_wrappers(isolate))
{
	v8::HandleScope scope(isolate_);

	v8::Local<v8::FunctionTemplate> func = v8::FunctionTemplate::New(isolate_);
	v8::Local<v8::FunctionTemplate> js_func = v8::FunctionTemplate::New(
		isolate_,
		[](v8::FunctionCallbackInfo<v8::Value> const& args)
		{
			v8::Isolate* isolate = args.GetIsolate();
			v8::TryCatch try_catch(isolate);
			try
			{
				native_dispatch_scope dispatch(isolate);
				external_data::pin callback(args.Data());
				if (!args.IsConstructCall())
				{
					throw std::runtime_error("must be called with new");
				}
				auto* this_ = callback.get<object_registry*>();
				auto registry = this_->shared_from_this();
				auto wrapped = this_->wrap_object(args, { callback, try_catch });
				if (!try_catch.HasCaught())
				{
					if (wrapped.IsEmpty())
					{
						throw std::runtime_error("wrapped nullptr");
					}
					args.GetReturnValue().Set(wrapped);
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
		},
		external_data::set(isolate, this, &callbacks));

	func_.Reset(isolate, func);
	js_func_.Reset(isolate, js_func);

	// Reserve the API-wrapper layout used by both constructors. Native metadata
	// is published only after either constructor registers the actual instance.
	js_func->InstanceTemplate()->SetInternalFieldCount(2);
	func->InstanceTemplate()->SetInternalFieldCount(2);
	if (!managed_wrappers_)
	{
		// The marker must survive a binding reset. Only the per-generation private key authenticates a live wrapper.
		auto marker = state_.wrapper_marker();
		js_func->InstanceTemplate()->SetPrivate(marker, v8::True(isolate_));
		func->InstanceTemplate()->SetPrivate(marker, v8::True(isolate_));
	}
	func->Inherit(js_func);
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::~object_registry()
{
	assert(objects_.empty() && "Retire all objects before destroying the registry");
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::retire()
{
	retired = true;
	callbacks.revoke();
	for (auto& base : bases_)
	{
		std::erase(base.info->derivatives_, this);
	}
	for (auto* derived : derivatives_)
	{
		std::erase_if(derived->bases_, [this](base_class_info const& base) { return base.info == this; });
	}
	bases_.clear();
	derivatives_.clear();
	remove_objects();
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::wrapped_object::wrapped_object(object_registry& registry, object_id id, size_t size)
	: weak_wrapper(registry.state_), registry(registry), id(id), size(size)
{
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::wrapped_object::collect()
{
	// An explicit wrap in progress will publish a replacement or retire this receipt.
	if (!replacement)
	{
		registry.detach_object(id);
	}
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::external_replacement::external_replacement(wrapped_object& receipt)
	: registry(receipt.registry), id(receipt.id)
{
	receipt.replacement = this;
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::external_replacement::cancel() const
{
	if (auto* receipt = find())
	{
		receipt->replacement = nullptr;
		if (!receipt->previous)
		{
			registry.detach_object(id);
		}
	}
}

template<typename Traits>
V8PP_IMPL typename object_registry<Traits>::wrapped_object* object_registry<Traits>::external_replacement::find() const
{
	auto const position = registry.objects_.find(id);
	if (position == registry.objects_.end() || position->second.receipt->replacement != this)
	{
		return nullptr;
	}
	return position->second.receipt.get();
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::factory_call::factory_call(object_registry& registry)
	: registry(registry), previous(std::exchange(registry.factory_call_, this))
{
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>::factory_call::~factory_call()
{
	registry.factory_call_ = previous;
}

template<typename Traits>
V8PP_IMPL bool object_registry<Traits>::owns_new_factory_result(object_id id) const
{
	if (objects_.contains(id))
	{
		return false;
	}
	auto const& retired_objects = factory_call_->retired_objects;
	if (std::ranges::find(retired_objects, id) != retired_objects.end())
	{
		return false;
	}
	auto found = state_.classes_.find(type.id());
	return found == state_.classes_.end() || found->second->traits != traits ||
		!static_cast<object_registry const&>(*found->second).objects_.contains(id);
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::rollback_factory_result(pointer_type const& object, size_t size)
{
	if (object && size && owns_new_factory_result(Traits::pointer_id(object)))
	{
		defer_native_destruction(isolate_, [isolate = isolate_, destroy = dtor_, object] { (*destroy)(isolate, object); });
	}
}

template<typename Traits>
V8PP_IMPL bool object_registry<Traits>::apply_const_properties(
	v8::Local<v8::Object> obj, pointer_type const& ext, snapshot_scope const* derived)
{
	if (retired || (bases_.empty() && const_properties.empty()))
	{
		return !retired;
	}
	snapshot_scope const scope{ *this, derived };
	auto apply_base = [&](std::shared_ptr<class_info> const& base, cast_function cast)
	{
		if (!scope.live() || base->retired)
		{
			return false;
		}
		auto& registry = static_cast<object_registry&>(*base);
		if constexpr (std::same_as<Traits, raw_ptr_traits> || std::same_as<Traits, shared_ptr_traits>)
		{
			if (registry.bases_.empty() && registry.const_properties.empty())
			{
				return true;
			}
			if constexpr (std::same_as<Traits, shared_ptr_traits>)
			{
				count_dispatch(&dispatch_counts::shared_owner_copies);
				return registry.apply_const_properties(obj, pointer_type(ext, cast(ext.get())), &scope);
			}
			else
			{
				return registry.apply_const_properties(obj, cast(ext), &scope);
			}
		}
		else
		{
			// A custom pointer adjustment can reenter before the inherited getter runs.
			rethrow_scope errors(isolate_);
			snapshot_scope const path{ registry, &scope };
			cast_guard const guard{ path, errors.caught };
			auto const adjusted = cast(ext, guard);
			return adjusted && guard.live() && registry.apply_const_properties(obj, adjusted, &scope);
		}
	};

	// Pin the base registrations before calling user code. Single inheritance needs no temporary vector.
	if (bases_.size() == 1)
	{
		auto const& base = bases_.front();
		if (!apply_base(base.info->shared_from_this(), base.cast))
		{
			return false;
		}
	}
	else if (!bases_.empty())
	{
		std::vector<std::pair<std::shared_ptr<class_info>, cast_function>> bases;
		bases.reserve(bases_.size());
		for (auto const& base : bases_)
		{
			bases.emplace_back(base.info->shared_from_this(), base.cast);
		}
		for (auto const& [base, cast] : bases)
		{
			if (!apply_base(base, cast))
			{
				return false;
			}
		}
	}

	// A getter may append a property and reallocate the vector. The pointed-to
	// entries stay put and the new getter starts with the next wrapper.
	for (size_t index = 0, count = const_properties.size(); index < count; ++index)
	{
		auto& property = *const_properties[index];
		auto value = property.get(isolate_, ext, scope);
		if (!scope.live() || value.IsEmpty())
		{
			return false;
		}
		auto key = property.key.Get(isolate_);
		if (key.IsEmpty())
		{
			key = v8pp::to_v8_name(isolate_, property.name);
			property.key.Reset(isolate_, key);
		}
		if (!obj->DefineOwnProperty(isolate_->GetCurrentContext(), key, value, v8::PropertyAttribute(v8::ReadOnly | v8::DontDelete))
				.FromMaybe(false) ||
			!scope.live())
		{
			return false;
		}
	}
	return scope.live();
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::add_base(object_registry& info, cast_function cast)
{
	if (std::ranges::find(bases_, &info, &base_class_info::info) != bases_.end())
	{
		throw std::runtime_error(class_name() + " is already inherited from " + info.class_name());
	}
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	if (info.fast_members_)
	{
		enable_fast_members();
	}
#endif
	bases_.reserve(bases_.size() + 1);
	info.derivatives_.reserve(info.derivatives_.size() + 1);
	bases_.emplace_back(info, cast);
	info.derivatives_.emplace_back(this);
}

template<typename Traits>
V8PP_IMPL bool object_registry<Traits>::cast(cast_pointer& ptr, type_info const& actual_type) const
{
	if (this->type == actual_type || !ptr)
	{
		return true;
	}

	// fast way - search a direct parent
	for (base_class_info const& base : bases_)
	{
		if (base.info->type == actual_type)
		{
			ptr = base.cast(ptr);
			return true;
		}
	}

	// Try indirect bases after checking all direct parents.
	for (base_class_info const& base : bases_)
	{
		cast_pointer p = base.cast(ptr);
		if (base.info->cast(p, actual_type))
		{
			ptr = p;
			return true;
		}
	}
	return false;
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::remove_object(object_id const& obj)
{
	auto* isolate = isolate_;
	{
		native_dispatch_scope dispatch(isolate);
		detach_object(obj);
	}
	drain_native_destructions(isolate);
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::detach_object(object_id id)
{
	if (auto position = objects_.find(id); position != objects_.end())
	{
		auto receipt = std::move(position->second.receipt);
		receipt->registration->registry = nullptr;
		receipt->reset_weak_handle();
		objects_.erase(position);
		v8::HandleScope scope(isolate_);
		reset_object(std::move(receipt));
	}
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::remove_objects()
{
	auto* isolate = isolate_;
	{
		native_dispatch_scope dispatch(isolate);
		v8::HandleScope scope(isolate);
		for (auto& [id, entry] : objects_)
		{
			entry.receipt->registration->registry = nullptr;
			entry.receipt->reset_weak_handle();
		}
		decltype(objects_) objects;
		objects.swap(objects_);
		for (auto& [id, entry] : objects)
		{
			reset_object(std::move(entry.receipt));
		}
	}
	drain_native_destructions(isolate);
}

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::find_v8_object(pointer_type const& ptr) const
{
	return find_v8_object_by_id(Traits::pointer_id(ptr));
}

#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
// Only indexed wrappers need an alias. After the first weak pass there
// is no live handle to return, even if the native entry still exists.
static V8PP_IMPL v8::Local<v8::Object> cache_weak_alias(v8::Isolate* isolate, v8::Global<v8::Object>& alias, weak_wrapper const& entry)
{
	auto const* handle = entry.weak_handle;
	if (!handle)
	{
		return {};
	}
	assert(entry.receiver_slot);
	auto wrapper = handle->Get(isolate);
	alias.Reset(isolate, wrapper);
	alias.SetWeak();
	return wrapper;
}
#endif

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::find_v8_object_by_id(object_id const& id) const
{
	auto it = objects_.find(id);
	if (it != objects_.end())
	{
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
		if (it->second.wrapper.IsEmpty()) [[unlikely]]
		{
			return cache_weak_alias(isolate_, it->second.wrapper, *it->second.receipt);
		}
#endif
		return to_local(isolate_, it->second.wrapper);
	}

	v8::Local<v8::Object> result;
	for (auto const info : derivatives_)
	{
		count_dispatch(&dispatch_counts::derived_registry_probes);
		result = info->find_v8_object_by_id(id);
		if (!result.IsEmpty())
		{
			break;
		}
	}
	return result;
}

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::wrap_this(
	v8::Local<v8::Object> obj, pointer_type const& object, size_t size, external_replacement const* replacement)
{
	if (!object || obj.IsEmpty())
	{
		return {};
	}

	// Both creation paths pin the registry and hold a dispatch scope.
	if (retired)
	{
		throw std::runtime_error("native class has been retired");
	}
	object_id const id = Traits::pointer_id(object);
	if (replacement ? !replacement->find() : objects_.contains(id))
	{
		throw std::runtime_error(class_name() + " duplicate object " + pointer_str(id));
	}

	v8::HandleScope scope(isolate_);
	if (obj->InternalFieldCount() != 2)
	{
		throw std::runtime_error("invalid native wrapper instance");
	}
	if (!apply_const_properties(obj, object) || (replacement ? !replacement->find() : objects_.contains(id)))
	{
		throw std::runtime_error("native wrapper registration changed during construction");
	}

	auto wrapped = std::make_unique<wrapped_object>(*this, id, size);
	v8::Local<v8::Object> portable_cell;
#if V8PP_ENABLE_MANAGED_WRAPPERS
	managed_wrapper_registration* managed_cell = nullptr;
	if (managed_wrappers_)
	{
		managed_cell = cppgc::MakeGarbageCollected<managed_wrapper_registration>(isolate_->GetCppHeap()->GetAllocationHandle());
		wrapped->managed_registration = managed_cell;
		wrapped->registration = &managed_cell->registration;
	}
	else
#endif
	{
		wrapped->portable_registration = std::make_unique<wrapper_registration>();
		wrapped->registration = wrapped->portable_registration.get();
		v8::Local<v8::Context> context = isolate_->GetCurrentContext();
		portable_cell = state_.create_portable_cell(context);
		if (portable_cell.IsEmpty() || !obj->SetPrivate(context, state_.portable_key(), portable_cell).FromMaybe(false))
		{
			throw std::runtime_error("native wrapper registration failed");
		}
		wrapped->portable_cell.Reset(isolate_, portable_cell);
	}
	if (retired)
	{
		throw std::runtime_error("native wrapper registration changed during construction");
	}
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	if (fast_members_)
	{
		state_.reserve_receivers(1);
	}
#endif
	std::unique_ptr<wrapped_object> replaced;
	auto position = objects_.end();
	if (replacement)
	{
		position = objects_.find(id);
		if (position == objects_.end() || position->second.receipt->replacement != replacement)
		{
			throw std::runtime_error("native wrapper registration changed during construction");
		}
		replaced = std::exchange(position->second.receipt, std::move(wrapped));
		replaced->registration->registry = nullptr;
		if (replaced->size)
		{
			replaced->size = 0;
			size = 0; // The replacement inherits the existing external-memory charge.
		}
	}
	else
	{
		auto const [inserted_position, inserted] = objects_.try_emplace(id, std::move(wrapped));
		if (!inserted)
		{
			throw std::runtime_error("duplicate native wrapper registration");
		}
		position = inserted_position;
	}
	auto& slot = position->second;
	auto& entry = *slot.receipt;
	slot.wrapper.Reset(isolate_, obj);
	if (replaced)
	{
		entry.registration->owner = std::move(replaced->registration->owner);
	}
	else
	{
		entry.registration->owner.template emplace<pointer_type>(object);
	}
	entry.registration->registry = this;
#if V8PP_ENABLE_MANAGED_WRAPPERS
	if (managed_wrappers_)
	{
		v8::Object::Wrap<managed_wrapper_tag>(isolate_, obj, managed_cell);
	}
	else
#endif
	{
		set_aligned_pointer(portable_cell, 0, entry.registration);
	}
	// Detach resets the weak handle before erasing its storage.
	entry.make_weak(slot.wrapper);
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	if (fast_members_)
	{
		state_.index_receiver(entry, obj, *entry.registration);
	}
#endif
	if (replaced)
	{
		reset_object(std::move(replaced));
	}
	if (size)
	{
		increase_allocated_memory(size);
	}

	return obj;
}

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::wrap_external(pointer_type const& object, size_t size)
{
	if constexpr (std::same_as<Traits, raw_ptr_traits> || std::same_as<Traits, shared_ptr_traits>)
	{
		// A raw import transfers ownership and must always create a new registration.
		if (size && std::same_as<Traits, raw_ptr_traits>)
		{
			return wrap_object(object, size);
		}
		auto const position = objects_.find(Traits::pointer_id(object));
		if (position != objects_.end())
		{
			auto& receipt = *position->second.receipt;
			bool compatible = !receipt.replacement && (!receipt.size || receipt.size == size);
			if constexpr (std::same_as<Traits, shared_ptr_traits>)
			{
				auto const& owner = std::get<pointer_type>(receipt.registration->owner);
				compatible = compatible && object.use_count() && !object.owner_before(owner) && !owner.owner_before(object);
			}
			if (compatible && !size && receipt.weak_handle)
			{
				return receipt.weak_handle->Get(isolate_);
			}
			// Only the first weak pass can leave a replaceable registration.
			if (!compatible || !receipt.previous)
			{
				throw std::runtime_error(class_name() + " duplicate object " + pointer_str(receipt.id));
			}
			native_dispatch_scope dispatch(isolate_);
			auto self = shared_from_this();
			external_replacement replacement(receipt);
			v8::Local<v8::Object> result;
			try
			{
				result = wrap_object(object, size, &replacement);
			}
			catch (...)
			{
				replacement.cancel();
				throw;
			}
			replacement.cancel();
			return result;
		}
	}
	return wrap_object(object, size);
}

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::wrap_object(
	pointer_type const& object, size_t size, external_replacement const* replacement)
{
	if (!object)
	{
		return {};
	}

	native_dispatch_scope dispatch(isolate_);
	auto self = shared_from_this();
	if (retired)
	{
		throw std::runtime_error("native class has been retired");
	}
	v8::EscapableHandleScope scope(isolate_);

	v8::Local<v8::Context> context = isolate_->GetCurrentContext();
	v8::Local<v8::Function> func;
	v8::Local<v8::Object> obj;
	if (class_function_template()->GetFunction(context).ToLocal(&func) && func->NewInstance(context).ToLocal(&obj))
	{
		return scope.Escape(wrap_this(obj, object, size, replacement));
	}

	return {};
}

template<typename Traits>
V8PP_IMPL v8::Local<v8::Object> object_registry<Traits>::wrap_object(
	v8::FunctionCallbackInfo<v8::Value> const& args, conversion_guard const& guard)
{
	// The constructor callback pins the registry and owns the dispatch and exception scopes.
	auto ctor = ctor_;
	if (retired || !ctor || !*ctor)
	{
		throw std::runtime_error(class_name() + " has no constructor");
	}
	factory_call factory(*this);
	pointer_type object = nullptr;
	size_t size = 0;
	try
	{
		std::tie(object, size) = (*ctor)(args, guard);
		if (!guard.caught.HasCaught())
		{
			return wrap_this(args.This(), object, size);
		}
	}
	catch (...)
	{
		rollback_factory_result(object, size);
		throw;
	}
	rollback_factory_result(object, size);
	return {};
}

template<typename Traits>
V8PP_IMPL typename object_registry<Traits>::pointer_type object_registry<Traits>::unwrap_object(
	v8::Isolate* isolate, type_info const& type, v8::Local<v8::Value> value)
{
	// An authenticated wrapper of the requested type already identifies its class.
	// Walking a delegate may enter embedder hooks, so resolve the target class first.
	wrapper_registration* registration = nullptr;
	if (!value.IsEmpty() && value->IsObject() && value.As<v8::Object>()->InternalFieldCount() == 2)
	{
		if (auto* state = classes::instance(classes::operation::get, isolate))
		{
			registration = state->find_registration(value, has_managed_wrappers(isolate), {});
		}
	}
	if (registration && registration->registry->type == type && registration->registry->uses_traits<Traits>())
	{
		// An exact match needs no pointer adjustment. Copy only the requested owner.
		auto const& object = std::get<pointer_type>(registration->owner);
		if constexpr (std::same_as<pointer_type, std::shared_ptr<void>>)
		{
			count_dispatch(&dispatch_counts::shared_owner_copies);
		}
		return object;
	}
	count_dispatch(&dispatch_counts::expected_class_lookups);
	auto& registry = classes::find<Traits>(isolate, type);
	if (!registration)
	{
		registration = registry.state_.find_registration(value, registry.managed_wrappers_, registry.callbacks.lifetime());
		if (!registration)
		{
			return nullptr;
		}
	}
	return registry.template unwrap<false>(*registration);
}

template<typename Traits>
V8PP_IMPL void* object_registry<Traits>::borrow_receiver(v8::Local<v8::Value> value, v8::Local<v8::Object>* registered_wrapper)
{
	auto* registration = state_.find_registration(value, managed_wrappers_, callbacks.lifetime());
	if (!registration)
	{
		return nullptr;
	}
	auto* result = unwrap<true>(*registration);
	if (result && registered_wrapper)
	{
		*registered_wrapper = value.As<v8::Object>();
	}
	return result;
}

#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
V8PP_IMPL v8::Local<v8::Function> member_callbacks::make_adapter(
	v8::Isolate* isolate, v8::Local<v8::Context> context, v8::Local<v8::Value> data) const
{
	auto tmpl = v8::FunctionTemplate::New(
		isolate, explicit_receiver, data, {}, 0, v8::ConstructorBehavior::kThrow, v8::SideEffectType::kHasSideEffect, optimized);
	auto invoke = checked_local(tmpl->GetFunction(context));
	auto fallback = checked_local(v8::Function::New(context, explicit_receiver, data, 0, v8::ConstructorBehavior::kThrow));
	// Pass the original receiver explicitly. Neither entry is exposed to
	// JavaScript, and this does not depend on a mutable Function.prototype.call.
	v8::ScriptCompiler::Source source(v8::String::NewFromUtf8Literal(isolate, R"(
		"use strict";
		const fast = arguments[0], checked = arguments[1];
		return { read() {
			if (arguments.length) return checked(this, arguments.length);
			const result = fast(this);
			return result === result ? result : checked(this);
		}}.read;
	)"));
	auto factory = checked_local(v8::ScriptCompiler::CompileFunction(context, &source));
	v8::Local<v8::Value> params[]{ invoke, fallback };
	auto reader = checked_local(factory->Call(context, v8::Undefined(isolate), 2, params));
	return reader.As<v8::Function>();
}
#endif

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::install_reader(std::string_view name, bool property, member_callbacks entries)
{
	auto* iso = isolate();
	v8::HandleScope scope(iso);
	auto context = iso->GetCurrentContext();
	if (context.IsEmpty())
	{
		throw std::runtime_error("fast members require an entered context");
	}
	native_dispatch_scope dispatch(iso);
	auto registry = shared_from_this();
	rethrow_scope errors(iso);
	auto key = v8pp::to_v8_name(iso, name);
	v8::Isolate::SuppressMicrotaskExecutionScope suppress(iso, context->GetMicrotaskQueue());
	auto data = external_data::set(iso, this, &callbacks);
	external_data::pin registration(data);
	auto constructor = checked_local(js_function_template()->GetFunction(context));
	auto target = checked_local(constructor->Get(context, v8::String::NewFromUtf8Literal(iso, "prototype")));
	if (!target->IsObject() || target->IsProxy() || registry->retired || !registration.live())
	{
		throw std::runtime_error("invalid prototype for fast member registration");
	}
	v8::Local<v8::Function> reader;
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	bool const use_adapter = context->IsCodeGenerationFromStringsAllowed();
	if (use_adapter)
	{
		reader = entries.make_adapter(iso, context, data);
	}
	else
#endif
	{
		reader = checked_local(v8::Function::New(context, entries.checked, data, 0, v8::ConstructorBehavior::kThrow));
	}
	if (registry->retired || !registration.live() || errors.caught.HasCaught())
	{
		throw std::runtime_error("native class changed during fast member registration");
	}
	checked_property(reader->DefineOwnProperty(
		context, v8::String::NewFromUtf8Literal(iso, "name"), key, v8::PropertyAttribute(v8::ReadOnly | v8::DontEnum)));
	auto prototype = target.template As<v8::Object>();
	if (property)
	{
		v8::PropertyDescriptor descriptor(reader, v8::Undefined(iso));
		descriptor.set_enumerable(true);
		descriptor.set_configurable(false);
		checked_property(prototype->DefineProperty(context, key, descriptor));
	}
	else
	{
		checked_property(prototype->DefineOwnProperty(context, key, reader));
	}
	if (registry->retired || !registration.live())
	{
		throw std::runtime_error("native class changed during fast member registration");
	}
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	if (use_adapter && !managed_wrappers_)
	{
		enable_fast_members();
	}
#endif
}

#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
// V8 uses fewer than 32 hash bits. Spread them across large tables too.
static V8PP_IMPL size_t receiver_bucket(int hash, size_t mask)
{
	return (static_cast<uint32_t>(hash) * 2654435761u) & mask;
}

V8PP_IMPL void classes::reserve_receivers(size_t extra)
{
	if (receiver_used_ + extra <= receivers_.size() / 2)
	{
		return;
	}
	// Rebuild before publication, leaving room for churn even if most
	// of the occupied slots are tombstones. Slot numbers are one-based.
	auto const count = receiver_count_ + extra;
	auto const capacity = std::bit_ceil(std::max<size_t>({ 16, count * 2, receiver_count_ * 3 }));
	if (capacity > (std::numeric_limits<uint32_t>::max)())
	{
		throw std::length_error("too many fast member receivers");
	}
	std::vector<fast_receiver> old(capacity);
	std::vector<weak_wrapper*> previous(capacity);
	receivers_.swap(old);
	receipts_.swap(previous);
	receiver_count_ = 0;
	receiver_used_ = 0;
	for (size_t i = 0; i != old.size(); ++i)
	{
		if (previous[i])
		{
			insert_receiver(std::move(old[i]), *previous[i]);
		}
	}
}

V8PP_IMPL void classes::insert_receiver(fast_receiver&& entry, weak_wrapper& receipt)
{
	auto const mask = receivers_.size() - 1;
	auto i = receiver_bucket(entry.hash, mask);
	while (receivers_[i].registry)
	{
		i = (i + 1) & mask;
	}
	auto& slot = receivers_[i];
	receiver_used_ += !slot.hash;
	slot = std::move(entry);
	receipts_[i] = &receipt;
	receipt.receiver_slot = static_cast<uint32_t>(i + 1);
	receipt.weak_handle = &slot.handle;
	++receiver_count_;
}

V8PP_IMPL void classes::erase_receiver(uint32_t index)
{
	// A first weak pass can only reset its own handle. Keep the hash as a
	// tombstone so a collision never hides a later live wrapper.
	auto& slot = receivers_[index - 1];
	receipts_[index - 1] = nullptr;
	slot.object = nullptr;
	slot.registry = nullptr;
	--receiver_count_;
}

V8PP_IMPL void classes::index_receiver(weak_wrapper& entry, v8::Local<v8::Object> wrapper, wrapper_registration const& registration)
{
	auto const* raw = std::get_if<void*>(&registration.owner);
	void* object = raw ? *raw : std::get<std::shared_ptr<void>>(registration.owner).get();
	insert_receiver({ wrapper->GetIdentityHash(), std::move(*entry.weak_handle), registration.registry, object }, entry);
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::enable_fast_members()
{
	if (fast_members_)
	{
		return;
	}
	for (auto* child : derivatives_)
	{
		child->enable_fast_members();
	}
	state_.reserve_receivers(objects_.size());
	for (auto& [id, entry] : objects_)
	{
		if (!entry.wrapper.IsEmpty())
		{
			v8::HandleScope scope(isolate_);
			state_.index_receiver(*entry.receipt, entry.wrapper.Get(isolate_), *entry.receipt->registration);
		}
	}
	fast_members_ = true;
}

template<typename Traits>
V8PP_IMPL void* object_registry<Traits>::borrow_fast_receiver(v8::Local<v8::Value> value)
{
#if V8PP_ENABLE_MANAGED_WRAPPERS
	if (managed_wrappers_)
	{
		// With delegation disabled the managed lookup only reads V8's tagged wrapper cell.
		auto* registration = state_.find_registration(value, true, {});
		return registration ? unwrap<true>(*registration) : nullptr;
	}
#endif
	if (!value->IsObject())
	{
		return nullptr;
	}
	// GetPrivate and prototype walks can enter JS. Match an existing weak
	// handle instead. A hash collision never authenticates a receiver.
	count_dispatch(&dispatch_counts::receiver_checks);
	auto obj = value.As<v8::Object>();
	auto const& receivers = state_.receivers_;
	if (receivers.empty())
	{
		return nullptr;
	}
	auto const hash = obj->GetIdentityHash();
	auto const mask = receivers.size() - 1;
	for (auto i = receiver_bucket(hash, mask); receivers[i].hash; i = (i + 1) & mask)
	{
		auto const& entry = receivers[i];
		if (entry.hash == hash && entry.registry && entry.handle == obj)
		{
			auto ptr = entry.object;
			auto const* source = entry.registry;
			if (source != this &&
				(source->retired || source->traits != traits || !static_cast<object_registry const*>(source)->cast(ptr, type)))
			{
				return nullptr;
			}
			return ptr;
		}
	}
	return nullptr;
}
#endif

// An empty lifetime restricts lookup to the receiver. On success value is the exact wrapper.
V8PP_IMPL wrapper_registration* classes::find_registration(
	v8::Local<v8::Value>& value, [[maybe_unused]] bool managed, std::shared_ptr<callback_group> const& delegation)
{
	constexpr int max_prototype_depth = 16;
	for (int depth = 0; depth <= max_prototype_depth && !value.IsEmpty() && value->IsObject(); ++depth)
	{
		count_dispatch(&dispatch_counts::receiver_checks);
		auto obj = value.As<v8::Object>();
		if (obj->IsProxy())
		{
			return nullptr;
		}

		wrapper_registration* registration = nullptr;
#if V8PP_ENABLE_MANAGED_WRAPPERS
		if (managed)
		{
			if (obj->IsApiWrapper())
			{
				auto* cell = v8::Object::Unwrap<managed_wrapper_tag, managed_wrapper_registration>(isolate_, obj);
				if (!cell)
				{
					return nullptr;
				}
				registration = &cell->registration;
			}
		}
		else
#endif
		{
			auto context = isolate_->GetCurrentContext();
			v8::Local<v8::Value> cell;
			if (context.IsEmpty() || !obj->GetPrivate(context, portable_key()).ToLocal(&cell))
			{
				return nullptr;
			}
			if (cell->IsObject())
			{
				registration = static_cast<wrapper_registration*>(aligned_pointer(cell.As<v8::Object>(), 0));
				if (!registration)
				{
					return nullptr;
				}
			}
			else
			{
				// HasPrivate can run queued jobs. The binding may be gone or replaced
				// when it returns, even if the delegate now points to a valid wrapper.
				auto const lifetime = delegation; // NOLINT(performance-unnecessary-copy-initialization)
				if (!lifetime || obj->HasPrivate(context, wrapper_marker()).FromMaybe(true) || !lifetime->live ||
					obj->InternalFieldCount() != 0)
				{
					return nullptr;
				}
			}
		}

		if (registration)
		{
			return registration->registry && !registration->registry->retired ? registration : nullptr;
		}
		if (!delegation)
		{
			return nullptr;
		}
		value = wrapper_prototype(obj);
	}
	return nullptr;
}

V8PP_IMPL void classes::retain_parent(v8::Isolate* isolate, v8::Local<v8::Object> child, v8::Local<v8::Object> parent)
{
	auto* state = instance(operation::get, isolate);
	auto context = isolate->GetCurrentContext();
	v8::Isolate::SuppressMicrotaskExecutionScope suppress(isolate, context->GetMicrotaskQueue());
	auto const managed = has_managed_wrappers(isolate);
	v8::Local<v8::Value> value = child;
	auto* member = state->find_registration(value, managed, {});
	value = parent;
	auto* owner = state->find_registration(value, managed, {});
	if (!member || member->registry->kind != class_info::pointer_kind::raw)
	{
		throw std::runtime_error("reference_internal requires a borrowed member");
	}

	auto& links = state->internal_refs_;
	auto& link = links[member];
	if (link.parent)
	{
		if (link.parent != owner)
		{
			throw std::runtime_error("member already belongs to another receiver");
		}
		return;
	}
	auto& registry = *static_cast<object_registry<raw_ptr_traits>*>(member->registry);
	auto* id = std::get<void*>(member->owner);
	if (registry.objects_.at(id).receipt->size)
	{
		throw std::runtime_error("reference_internal cannot borrow an owned object");
	}
	if (!owner)
	{
		// The getter retired its receiver before this member could be linked.
		registry.detach_object(id);
		throw std::runtime_error("reference_internal receiver was retired during the getter");
	}
	for (auto* ancestor = owner; ancestor;)
	{
		if (ancestor == member)
		{
			throw std::runtime_error("cyclic reference_internal ownership");
		}
		auto const next = links.find(ancestor);
		ancestor = next == links.end() ? nullptr : next->second.parent;
	}

	// Only the child wrapper holds a strong V8 reference. The registry must not root the pair.
	if (state->parent_key_.IsEmpty())
	{
		state->parent_key_.Reset(isolate, v8::Private::New(isolate));
	}
	if (!child->SetPrivate(context, state->parent_key_.Get(isolate), parent).FromMaybe(false))
	{
		throw std::runtime_error("could not retain the parent wrapper");
	}
	links[owner].children.push_back(member);
	link.parent = owner;
}

V8PP_IMPL void classes::detach_internal(wrapper_registration* registration)
{
	// Explicit removal can retire a parent even while JavaScript still holds a member.
	auto link = internal_refs_.extract(registration);
	if (!link)
	{
		return;
	}
	if (auto* parent = link.mapped().parent)
	{
		if (auto owner = internal_refs_.find(parent); owner != internal_refs_.end())
		{
			std::erase(owner->second.children, registration);
		}
	}
	for (auto* member : link.mapped().children)
	{
		// Bulk teardown clears all registry pointers before resetting individual receipts.
		if (member->registry)
		{
			auto& registry = *static_cast<object_registry<raw_ptr_traits>*>(member->registry);
			registry.detach_object(std::get<void*>(member->owner));
		}
	}
}

V8PP_IMPL v8::Local<v8::Object> overload_receiver(v8::Isolate* isolate, v8::Local<v8::Object> receiver)
{
	auto* state = classes::instance(classes::operation::get, isolate);
	v8::Local<v8::Value> value = receiver;
	if (state && state->find_registration(value, has_managed_wrappers(isolate), native_dispatch_state::get(isolate)->callbacks))
	{
		return value.As<v8::Object>();
	}
	return {};
}

template<typename Traits>
V8PP_IMPL bool object_registry<Traits>::cast_guard::live() const
{
	if (caught.HasCaught() || !path.live() || (callback && !callback->live()))
	{
		return false;
	}
	if (!source || retirements == native_dispatch_state::get(source->isolate_)->retirements)
	{
		return true;
	}
	// A different object may have retired. Recheck the original wrapper, never its delegate.
	auto current = wrapper;
	auto* registration = source->state_.find_registration(current, source->managed_wrappers_, source->callbacks.lifetime());
	return registration && registration->registry == source && current == wrapper;
}

template<typename Traits>
template<typename T, typename Result>
V8PP_IMPL Result object_registry<Traits>::unwrap_custom(
	v8::Local<v8::Value> value, v8::Local<v8::Object>* registered_wrapper, external_data::pin const* callback)
{
	constexpr bool borrow = std::is_void_v<T>;
	rethrow_scope errors(isolate_);
	auto* registration = state_.find_registration(value, managed_wrappers_, callbacks.lifetime());
	if (!registration || registration->registry->traits != traits)
	{
		return nullptr;
	}
	auto const* source = static_cast<object_registry const*>(registration->registry);
	// Resolve and pin the complete path before entering a user cast. A cast can
	// remove a base or the receiver, invalidating both the graph and its iterators.
	struct step
	{
		snapshot_scope path;
		step const* previous;
		cast_function adjust;

		bool apply(cast_pointer& ptr, cast_guard const& guard) const
		{
			if (!previous)
			{
				return true;
			}
			if (!previous->apply(ptr, guard))
			{
				return false;
			}
			ptr = adjust(ptr, guard);
			return ptr && guard.live();
		}
	};
	Result result = nullptr;
	auto const visit = [&](auto const& self, object_registry const& node, step const* previous, cast_function adjust) -> bool
	{
		auto pin = node.shared_from_this();
		step const current{ { node, previous ? &previous->path : nullptr }, previous, adjust };
		if (&node != this)
		{
			auto const direct = std::ranges::find(node.bases_, this, &base_class_info::info);
			if (direct != node.bases_.end())
			{
				return self(self, *this, &current, direct->cast);
			}
			for (auto const& base : node.bases_)
			{
				if (self(self, *base.info, &current, base.cast))
				{
					return true;
				}
			}
			return false;
		}

		cast_guard const guard{ current.path, errors.caught, source, value, native_dispatch_state::get(isolate_)->retirements, callback };
		// A user trait can retire the registration while inspecting its argument.
		// Keep the pointer itself alive, including for traits taking a const reference.
		if constexpr (std::same_as<pointer_type, std::shared_ptr<void>>)
		{
			count_dispatch(&dispatch_counts::shared_owner_copies);
		}
		auto object = std::get<pointer_type>(registration->owner);
		if constexpr (borrow)
		{
			decltype(auto) id = Traits::pointer_id(std::as_const(object));
			if (guard.live())
			{
				cast_pointer ptr = Traits::key(std::forward<decltype(id)>(id));
				if (ptr && guard.live() && current.apply(ptr, guard))
				{
					result = Traits::pointer_id(ptr);
				}
			}
		}
		else
		{
			// Returning to the host may drain a destructor that retires the receiver.
			native_dispatch_scope dispatch(isolate_);
			if (object && guard.live() && current.apply(object, guard))
			{
				result = Traits::template static_pointer_cast<T>(std::move(object));
			}
		}
		if (!guard.live())
		{
			if constexpr (borrow)
			{
				// Stop overload selection as well as ordinary dispatch.
				throw std::runtime_error("native receiver changed during pointer adjustment");
			}
			result = nullptr;
		}
		return true;
	};
	visit(visit, *source, nullptr, nullptr);
	if (result && registered_wrapper)
	{
		*registered_wrapper = value.As<v8::Object>();
	}
	return result;
}

template<typename Traits>
template<bool Borrow>
V8PP_IMPL auto object_registry<Traits>::unwrap(wrapper_registration const& registration) -> std::conditional_t<Borrow, void*, pointer_type>
{
	auto const* registry = registration.registry;
	if (registry != this && registry->traits != traits)
	{
		return nullptr;
	}
	auto const& object = std::get<pointer_type>(registration.owner);
	// Borrowed calls keep the canonical owner pinned through native dispatch.
	// Adjust only the address, then alias the owner if an owning result is needed.
	auto ptr = [&object]() -> cast_pointer
	{
		if constexpr (std::same_as<Traits, shared_ptr_traits>)
		{
			return object.get();
		}
		else if constexpr (Borrow)
		{
			return Traits::key(Traits::pointer_id(object));
		}
		else
		{
			if constexpr (std::same_as<pointer_type, std::shared_ptr<void>>)
			{
				count_dispatch(&dispatch_counts::shared_owner_copies);
			}
			return object;
		}
	}();
	if (registry != this && !static_cast<object_registry const*>(registry)->cast(ptr, type))
	{
		return nullptr;
	}
	if constexpr (std::same_as<Traits, shared_ptr_traits> && !Borrow)
	{
		count_dispatch(&dispatch_counts::shared_owner_copies);
		return pointer_type(object, ptr);
	}
	else if constexpr (Borrow && !std::same_as<Traits, shared_ptr_traits>)
	{
		return Traits::pointer_id(ptr);
	}
	else
	{
		return ptr;
	}
}

template<typename Traits>
V8PP_IMPL void object_registry<Traits>::reset_object(std::unique_ptr<wrapped_object> wrapped)
{
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	// Drop a large, empty table outside the first weak pass. Keep the
	// smallest allocation for hosts that repeatedly wrap a single object.
	if (fast_members_ && !state_.receiver_count_ && state_.receivers_.size() > 16)
	{
		decltype(state_.receivers_){}.swap(state_.receivers_);
		decltype(state_.receipts_){}.swap(state_.receipts_);
		state_.receiver_used_ = 0;
	}
#endif
	++native_dispatch_state::get(isolate_)->retirements;
	assert(!wrapped->registration->registry && "Remove the registry link before releasing the owner");
	assert(!wrapped->weak_handle && "Reset the weak handle before releasing the owner");
	if (!state_.internal_refs_.empty())
	{
		state_.detach_internal(wrapped->registration);
	}
	pointer_type object = std::get<pointer_type>(std::move(wrapped->registration->owner));
	wrapped->registration->owner.template emplace<0>(nullptr);
	if (!wrapped->portable_cell.IsEmpty())
	{
		set_aligned_pointer(to_local(isolate_, wrapped->portable_cell), 0, nullptr);
		wrapped->portable_cell.Reset();
	}
	wrapped->portable_registration.reset();
#if V8PP_ENABLE_MANAGED_WRAPPERS
	if (managed_wrappers_)
	{
		wrapped->managed_registration.Clear();
	}
#endif
	wrapped->registration = nullptr;
	auto const size = wrapped->size;
	if (wrapped->previous)
	{
		wrapped->detached = true;
		// The already-scheduled V8 second pass owns the detached receipt.
		wrapped.release();
	}
	if (size)
	{
		for (auto* factory = factory_call_; factory; factory = factory->previous)
		{
			factory->retired_objects.push_back(Traits::pointer_id(object));
		}
		decrease_allocated_memory(size);
	}
	if constexpr (std::is_same_v<pointer_type, void*>)
	{
		if (!size)
		{
			return;
		}
	}
	else if (!object && !size)
	{
		return;
	}
	defer_native_destruction(isolate_,
		[isolate = isolate_, destroy = dtor_, object = std::move(object), size]
		{
			if (size)
			{
				(*destroy)(isolate, object);
			}
		});
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>& classes::add(
	v8::Isolate* isolate, type_info const& type, typename object_registry<Traits>::dtor_function&& dtor)
{
	check_native_publication(isolate);
	native_dispatch_scope dispatch(isolate);
	classes* info = instance(operation::add, isolate);
	auto it = info->classes_.find(type.id());
	if (it != info->classes_.end())
	{
		throw std::runtime_error(it->second->class_name() + " is already exist in isolate " + pointer_str(isolate));
	}
	auto registry_ptr = std::make_shared<object_registry<Traits>>(*info, isolate, type, std::move(dtor));
	info->classes_[type.id()] = registry_ptr;
	return *registry_ptr;
}

template<typename Traits>
V8PP_IMPL void classes::remove(v8::Isolate* isolate, type_info const& type)
{
	native_dispatch_scope dispatch(isolate);
	classes* info = instance(operation::get, isolate);
	if (info)
	{
		auto it = info->classes_.find(type.id());
		if (it != info->classes_.end())
		{
			type_info const& traits = type_id<Traits>();
			if (it->second->traits != traits)
			{
				throw std::runtime_error(it->second->class_name() + " is already registered in isolate " + pointer_str(isolate) +
					" before of " + class_info::class_name(type, traits));
			}
			it->second->retired = true;
			auto registry = info->classes_.extract(it);
			registry.mapped()->retire();
		}
	}
}

template<typename Traits>
V8PP_IMPL object_registry<Traits>& classes::find(v8::Isolate* isolate, type_info const& type)
{
	classes* info = instance(operation::get, isolate);
	type_info const& traits = type_id<Traits>();
	if (info)
	{
		auto it = info->classes_.find(type.id());
		if (it != info->classes_.end())
		{
			if (it->second->traits != traits)
			{
				throw std::runtime_error(it->second->class_name() + " is already registered in isolate " + pointer_str(isolate) +
					" before of " + class_info::class_name(type, traits));
			}
			return *static_cast<object_registry<Traits>*>(it->second.get());
		}
	}
	throw std::runtime_error(class_info::class_name(type, traits) + " is not registered in isolate " + pointer_str(isolate));
}

V8PP_IMPL void classes::remove_all(v8::Isolate* isolate)
{
	native_dispatch_scope dispatch(isolate);
	auto* info = instance(operation::get, isolate);
	if (!info)
	{
		return;
	}
	for (auto& [id, registry] : info->classes_)
	{
		registry->retired = true;
	}
	classes_info retired;
	retired.swap(info->classes_);
	info->portable_key_.Reset();
	info->parent_key_.Reset();
	for (auto& [id, registry] : retired)
	{
		registry->retire();
	}
}

V8PP_IMPL classes* classes::instance(operation op, v8::Isolate* isolate)
{
	auto* state = op == operation::add ? &native_dispatch_state::ensure(isolate) : native_dispatch_state::get(isolate);
	if (!state)
	{
		return nullptr;
	}
	if (!state->registrations && op == operation::add)
	{
		state->registrations.reset(new classes(isolate));
	}
	return static_cast<classes*>(state->registrations.get());
}

V8PP_IMPL v8::Local<v8::Private> classes::wrapper_marker()
{
	if (wrapper_marker_.IsEmpty())
	{
		wrapper_marker_.Reset(isolate_, v8::Private::ForApi(isolate_, v8pp::to_v8_name(isolate_, "v8pp.wrapper")));
	}
	return wrapper_marker_.Get(isolate_);
}

V8PP_IMPL v8::Local<v8::Private> classes::portable_key()
{
	if (portable_key_.IsEmpty())
	{
		portable_key_.Reset(isolate_, v8::Private::New(isolate_));
	}
	return to_local(isolate_, portable_key_);
}

V8PP_IMPL v8::Local<v8::Object> classes::create_portable_cell(v8::Local<v8::Context> context)
{
	if (portable_template_.IsEmpty())
	{
		auto cell_template = v8::ObjectTemplate::New(isolate_);
		cell_template->SetInternalFieldCount(1);
		portable_template_.Reset(isolate_, cell_template);
	}
	v8::Local<v8::Object> cell;
	if (!to_local(isolate_, portable_template_)->NewInstance(context).ToLocal(&cell))
	{
		return {};
	}
	// Until publication succeeds, a receiver with this private cell must reject lookup.
	set_aligned_pointer(cell, 0, nullptr);
	return cell;
}

V8PP_IMPL void classes::release_if_idle()
{
	native_dispatch_state::get(isolate_)->release_if_idle();
}

V8PP_IMPL void dispose_native_registrations(v8::Isolate* isolate, std::exception_ptr* deferred_error)
{
	if (auto* state = native_dispatch_state::get(isolate); state && (state->depth || state->draining))
	{
		throw std::runtime_error("cannot dispose bindings during native dispatch");
	}

	auto* info = classes::instance(classes::operation::get, isolate);
	auto* state = native_dispatch_state::get(isolate);
	if ((info && info->pending_weak_) || (state && state->pending_callbacks))
	{
		// Forced collection synchronously runs V8's queued second passes.
		native_dispatch_scope dispatch(isolate);
		isolate->LowMemoryNotification();
	}
	try
	{
		drain_native_destructions(isolate);
	}
	catch (...)
	{
		if (!deferred_error)
		{
			throw;
		}
		*deferred_error = std::current_exception();
	}
}

} // namespace v8pp::detail

namespace v8pp {

V8PP_IMPL void cleanup(v8::Isolate* isolate)
{
	detail::native_dispatch_scope dispatch(isolate);
	detail::external_data::revoke_all(isolate);
	detail::classes::remove_all(isolate);
}

V8PP_IMPL std::vector<std::shared_ptr<void>> dispose_bindings(v8::Isolate* isolate, std::exception_ptr* deferred_error)
{
	detail::native_disposal_scope disposing(isolate);
	cleanup(isolate);
	detail::dispose_native_registrations(isolate, deferred_error);
	return detail::external_data::take_resources(isolate);
}

} // namespace v8pp
