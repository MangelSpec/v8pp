#include "v8pp/class.hpp"
#include "v8pp/context.hpp"

#include "test.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#if V8PP_ENABLE_MANAGED_WRAPPERS
#include <thread>
#endif

namespace {

struct GCObj
{
	static std::atomic<int> instance_count;
	int value;

	explicit GCObj(int v = 0) : value(v) { ++instance_count; }
	GCObj(GCObj const&) = delete;
	GCObj& operator=(GCObj const&) = delete;
	~GCObj() { --instance_count; }

	int get() const noexcept { return value; }
};

std::atomic<int> GCObj::instance_count = 0;

struct GCBase
{
	static std::atomic<int> base_count;
	int x;

	explicit GCBase(int v = 0) : x(v) { ++base_count; }
	GCBase(GCBase const&) = delete;
	GCBase& operator=(GCBase const&) = delete;
	~GCBase() { --base_count; }

	int get_x() const { return x; }
};

std::atomic<int> GCBase::base_count = 0;

struct GCDerived : GCBase
{
	static std::atomic<int> derived_count;
	int y;

	explicit GCDerived(int v = 0) : GCBase(v), y(v * 2) { ++derived_count; }
	GCDerived(GCDerived const&) = delete;
	GCDerived& operator=(GCDerived const&) = delete;
	~GCDerived() { --derived_count; }

	int get_y() const { return y; }
};

std::atomic<int> GCDerived::derived_count = 0;

void force_gc(v8::Isolate* isolate, bool drain = true)
{
	// Force GC twice to ensure weak callbacks are processed
	isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
	isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
	if (drain)
	{
		v8pp::detail::drain_native_destructions(isolate);
	}
}

template<typename Traits>
void test_repeated_reference(typename Traits::template object_pointer_type<GCObj> const& native)
{
	using Binding = v8pp::class_<GCObj, Traits>;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate);
	binding.function("get", &GCObj::get);
	{
		v8::HandleScope consumers(isolate);
		context.value("first", Binding::reference_external(isolate, native));
		context.value("second", Binding::reference_external(isolate, native));
		check("both consumers share a wrapper", run_script<bool>(context, "first === second"));
		check("one consumer releases its reference", run_script<bool>(context, "first = null; second !== first"));
	}
	force_gc(isolate);
	check_eq("the remaining consumer keeps its wrapper alive", run_script<int>(context, "second.get()"), native->get());
	auto saved = context.run_script("second");
	check("a later reference returns the surviving wrapper", Binding::reference_external(isolate, native) == saved);
	if constexpr (std::same_as<Traits, v8pp::shared_ptr_traits>)
	{
		std::shared_ptr<GCObj> other(std::make_shared<int>(), native.get());
		check_ex<std::runtime_error>("live references require the same owner", [&] { Binding::reference_external(isolate, other); });
	}

	Binding::unreference_external(isolate, native);
	check("one explicit removal invalidates all references", !Binding::unwrap_object(isolate, saved));
	auto fresh = Binding::reference_external(isolate, native);
	check("re-registration leaves old references invalid", !fresh.IsEmpty() && fresh != saved && !Binding::unwrap_object(isolate, saved));
	Binding::unreference_external(isolate, native);

	auto owned = Binding::create_object(isolate, 23);
	auto object = Binding::unwrap_object(isolate, owned);
	check_ex<std::runtime_error>("references cannot take over an owned object", [&] { Binding::reference_external(isolate, object); });
	check("the owned wrapper is unchanged", Binding::find_object(isolate, object) == owned);
}

struct Meter
{
	GCObj reading{ 17 };

	v8::Local<v8::Object> get_reading(v8::Isolate* isolate) { return v8pp::class_<GCObj>::reference_external(isolate, &reading); }
};

template<typename Traits>
void test_reference_internal()
{
	struct Label
	{
		int id = 3;
	};
	struct Device
		: Label
		, Meter
	{
	};

	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<GCObj> reading(isolate);
	reading.function("get", &GCObj::get);
	v8pp::class_<Meter, Traits> meter(isolate);
	meter.property("reading", &Meter::get_reading, v8pp::reference_internal);
	v8pp::class_<Device, Traits> device(isolate);
	device.template inherit<Meter>().template ctor<>();
	context.class_("Device", device);

	int const before = GCObj::instance_count;
	{
		v8::HandleScope locals(isolate);
		check("a delegate and the inherited getter share the same member", run_script<bool>(context, R"(
			var saved;
			(() => {
				const source = new Device();
				const delegate = Object.create(source);
				saved = delegate.reading;
				Object.setPrototypeOf(delegate, null);
				return saved === source.reading && Object.keys(saved).length === 0;
			})()
		)"));
	}
	force_gc(isolate);
	check_eq("the member retains the original receiver", GCObj::instance_count.load(), before + 1);
	check_eq("the member remains usable after collection", run_script<int>(context, "saved.get()"), 17);
	run_script<bool>(context, "saved = null; true");
	force_gc(isolate);
	check_eq("dropping the member releases its owner", GCObj::instance_count.load(), before);
}

void test_internal_retirement()
{
	using Owner = v8pp::class_<Meter>;
	using Member = v8pp::class_<GCObj>;
	Meter first, second;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Member member(isolate);
	member.fast_property<&GCObj::get>("value");
	Owner owner(isolate);
	owner.property("reading", &Meter::get_reading, v8pp::reference_internal)
		.property(
			"alias", [&first, isolate](Meter&) { return first.get_reading(isolate); }, v8pp::reference_internal)
		.property(
			"owned", [isolate](Meter&) { return Member::create_object(isolate, 12); }, v8pp::reference_internal)
		.property(
			"fail",
			[isolate](Meter&)
			{
				isolate->ThrowException(v8::Integer::New(isolate, 42));
				return v8::Local<v8::Object>{};
			},
			v8pp::reference_internal)
		.property(
			"retire",
			[isolate](Meter& self)
			{
				auto result = self.get_reading(isolate);
				Owner::unreference_external(isolate, &self);
				return result;
			},
			v8pp::reference_internal);
	context.value("first", Owner::reference_external(isolate, &first));
	context.value("second", Owner::reference_external(isolate, &second));
	auto saved = context.run_script("first.reading");
	check("a getter exception keeps its identity", run_script<bool>(context, "try { first.fail; false } catch (e) { e === 42 }"));
	check("an owned object cannot become a borrowed member", run_script<bool>(context, "try { first.owned; false } catch { true }"));
	check("a second owner cannot steal a live member", run_script<bool>(context, R"(
		(() => { try { second.alias; } catch { return first.reading.value === 17; } return false; })()
	)"));
	Owner::unreference_external(isolate, &first);
	check("removing the parent invalidates a saved member", !Member::unwrap_object(isolate, saved));
	context.value("again", Owner::reference_external(isolate, &first));
	auto fresh = context.run_script("again.reading");
	check("address reuse gives a new member wrapper", fresh != saved && Member::unwrap_object(isolate, fresh) == &first.reading);
	check("a getter cannot return a member of a retired receiver", run_script<bool>(context, R"(
		(() => { try { again.retire; } catch { return true; } return false; })()
	)"));
	check("retirement during a getter revokes the existing member", !Member::unwrap_object(isolate, fresh));
	check("a first read can also retire the parent", run_script<bool>(context, "try { second.retire; false } catch { true }"));
	check("the failed first read leaves no borrowed registration", Member::find_object(isolate, &second.reading).IsEmpty());
	context.value("second", Owner::reference_external(isolate, &second));
	auto last = context.run_script("second.reading");
	Owner::destroy_objects(isolate);
	check("bulk removal revokes borrowed members", !Member::unwrap_object(isolate, last));
}

template<typename Traits>
void test_gc_stress_bulk()
{
	GCObj::instance_count = 0;

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<GCObj, Traits> GCObj_class(isolate);
	GCObj_class.template ctor<int>().function("get", &GCObj::get);

	context.class_("GCObj", GCObj_class);

	// Create 10k objects in batches via JS, all unreferenced immediately
	for (int batch = 0; batch < 100; ++batch)
	{
		v8::HandleScope batch_scope(isolate);
		run_script<int>(context, "for (var i = 0; i < 100; i++) { new GCObj(i); } 0");
	}

	// Force GC to reclaim all unreferenced objects
	force_gc(isolate);

	check_eq("bulk 10k GC cleanup", GCObj::instance_count.load(), 0);
}

template<typename Traits>
void test_gc_stress_mixed_lifespan()
{
	GCObj::instance_count = 0;

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<GCObj, Traits> GCObj_class(isolate);
	GCObj_class.template ctor<int>().function("get", &GCObj::get);

	context.class_("GCObj", GCObj_class);

	// Hold 100 objects alive via reference_external
	std::vector<typename Traits::template object_pointer_type<GCObj>> held;
	for (int i = 0; i < 100; ++i)
	{
		auto obj = Traits::template create<GCObj>(i);
		v8pp::class_<GCObj, Traits>::reference_external(isolate, obj);
		held.push_back(obj);
	}

	// Create 10k more objects via JS (all unreferenced)
	for (int batch = 0; batch < 100; ++batch)
	{
		v8::HandleScope batch_scope(isolate);
		run_script<int>(context, "for (var i = 0; i < 100; i++) { new GCObj(i); } 0");
	}

	force_gc(isolate);

	// The 100 held objects should survive GC
	check_eq("mixed lifespan after GC", GCObj::instance_count.load(), 100);

	// Unreference all held objects
	for (auto& obj : held)
	{
		v8pp::class_<GCObj, Traits>::unreference_external(isolate, obj);
	}
	bool constexpr use_shared_ptr = std::same_as<Traits, v8pp::shared_ptr_traits>;
	if constexpr (!use_shared_ptr)
	{
		check_eq("unreference leaves borrowed raw objects alive", GCObj::instance_count.load(), 100);
		for (auto obj : held)
		{
			Traits::destroy(obj);
		}
	}
	held.clear();
	force_gc(isolate);
	check_eq("mixed lifespan fully cleaned", GCObj::instance_count.load(), 0);
}

template<typename Traits>
void test_gc_stress_rapid_cycles()
{
	GCObj::instance_count = 0;

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<GCObj, Traits> GCObj_class(isolate);
	GCObj_class.template ctor<int>().function("get", &GCObj::get);

	context.class_("GCObj", GCObj_class);

	// Rapid create-destroy cycles: 100 cycles of 100 objects each
	for (int cycle = 0; cycle < 100; ++cycle)
	{
		v8::HandleScope cycle_scope(isolate);
		run_script<int>(context, "for (var i = 0; i < 100; i++) { new GCObj(i); } 0");
		force_gc(isolate);
	}

	check_eq("rapid cycles cleanup", GCObj::instance_count.load(), 0);
}

template<typename Traits>
void test_gc_stress_inheritance()
{
	GCBase::base_count = 0;
	GCDerived::derived_count = 0;

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<GCBase, Traits> base_class(isolate);
	base_class.template ctor<int>().function("get_x", &GCBase::get_x);

	v8pp::class_<GCDerived, Traits> derived_class(isolate);
	derived_class.template ctor<int>().template inherit<GCBase>().function("get_y", &GCDerived::get_y);

	context.class_("GCBase", base_class);
	context.class_("GCDerived", derived_class);

	// Create 5k derived objects (each also constructs a base)
	for (int batch = 0; batch < 50; ++batch)
	{
		v8::HandleScope batch_scope(isolate);
		run_script<int>(context, "for (var i = 0; i < 100; i++) { new GCDerived(i); } 0");
	}

	force_gc(isolate);

	check_eq("inheritance stress derived cleanup", GCDerived::derived_count.load(), 0);
	check_eq("inheritance stress base cleanup", GCBase::base_count.load(), 0);
}

template<typename Traits>
void test_pending_collection_with_explicit_destruction()
{
	using Binding = v8pp::class_<GCObj, Traits>;
	using Pointer = typename Traits::template object_pointer_type<GCObj>;
	int releases = 0;
	int reentrant_value = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate,
		[&](v8::Isolate*, Pointer const& ptr)
		{
			++releases;
			reentrant_value = run_script<int>(context, "gcControl");
			Traits::destroy(ptr);
		});
	binding.template ctor<int>();
	context.class_("Collected", binding);
	run_script<int>(context, "var gcControl = 42; new Collected(7); 0");
	force_gc(isolate, false);
	check_eq("weak GC queues native destruction for a safe drain", releases, 0);
	Binding::destroy_objects(isolate);
	check_eq("explicit cleanup drains already-collected native objects once", releases, 1);
	check_eq("GC destructor can reenter JavaScript", reentrant_value, 42);
	force_gc(isolate);
	check_eq("later collection cannot destroy the object again", releases, 1);
}

#if V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION == 9 && V8_BUILD_NUMBER == 202 && V8_PATCH_LEVEL == 28
struct WeakPasses
{
	v8::Global<v8::Object>* handle = nullptr;
	bool first = false;
	bool second = false;

	void watch(v8::Isolate* isolate, v8::Global<v8::Object>& witness, v8::Local<v8::Object> wrapper)
	{
		handle = &witness;
		handle->Reset(isolate, wrapper);
		handle->SetWeak(
			this,
			[](v8::WeakCallbackInfo<WeakPasses> const& first)
			{
				auto* observed = first.GetParameter();
				observed->handle->Reset();
				observed->first = true;
				first.SetSecondPassCallback([](v8::WeakCallbackInfo<WeakPasses> const& second) { second.GetParameter()->second = true; });
			},
			v8::WeakCallbackType::kParameter);
	}

	void reach_first_pass(v8::Isolate* isolate) const
	{
		// Ordinary allocation collects the wrapper without forcing the weak
		// second pass. Stop at the first observed collection without pumping tasks.
		for (int allocation = 0; allocation < 4096 && !first; ++allocation)
		{
			v8::HandleScope garbage_scope(isolate);
			v8::Array::New(isolate, 4096);
		}
		check("ordinary GC reached the first weak pass", first);
		check("the weak second pass is still pending at the owner boundary", !second);
	}
};

enum class callback_cleanup
{
	reset,
	dispose,
	during_dispatch,
};

void test_internal_between_weak_passes()
{
	WeakPasses passes;
	Meter native;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	v8pp::class_<GCObj> member(isolate);
	v8pp::class_<Meter> parent(isolate);
	parent.property("reading", &Meter::get_reading, v8pp::reference_internal);
	context.value("meter", parent.reference_external(isolate, &native));
	{
		v8::HandleScope locals(isolate);
		passes.watch(isolate, witness, context.run_script("meter.reading").As<v8::Object>());
	}
	passes.reach_first_pass(isolate);
	auto replacement = context.run_script("meter.reading");
	force_gc(isolate);
	check(
		"the previous member's second pass preserves its replacement", passes.second && replacement == context.run_script("meter.reading"));
	parent.unreference_external(isolate, &native);
	check("the replacement still depends on the parent", !member.unwrap_object(isolate, replacement));
}

void test_callback_cleanup_between_weak_passes(callback_cleanup mode)
{
	WeakPasses passes;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	std::weak_ptr<int> capture;
	bool held_until_return = false;
	if (mode == callback_cleanup::during_dispatch)
	{
		context.function("retire",
			[&]
			{
				v8pp::cleanup(isolate);
				isolate->LowMemoryNotification();
				held_until_return = passes.second && !capture.expired();
			});
	}
	{
		v8::HandleScope callback_scope(isolate);
		auto value = std::make_shared<int>(42);
		capture = value;
		auto carrier = v8pp::detail::external_data::set(isolate, [value] { return *value; });
		passes.watch(isolate, witness, carrier.As<v8::Object>());
	}

	passes.reach_first_pass(isolate);
	check("first weak pass preserves callback captures", !capture.expired());
	if (mode == callback_cleanup::during_dispatch)
	{
		check("cleanup returns to JavaScript", run_script<bool>(context, "retire() === undefined"));
		check("a queued capture survives the second pass inside a callback", held_until_return);
		check("the outermost dispatch releases the queued capture", capture.expired());
	}
	else if (mode == callback_cleanup::dispose)
	{
		v8pp::dispose_bindings(isolate);
		check("final disposal flushed the pending callback pass", passes.second);
		check("final disposal released the callback capture", capture.expired());
	}
	else
	{
		v8pp::cleanup(isolate);
		check("reset released the callback capture before the second pass", capture.expired() && !passes.second);
		context.function("replacement", [] { return 73; });
		force_gc(isolate);
		check("the retired callback's second pass ran", passes.second);
		check_eq("the new generation survives late collection", run_script<int>(context, "replacement()"), 73);
	}
}

template<typename Traits>
void test_explicit_destruction_between_weak_passes()
{
	using Binding = v8pp::class_<GCObj, Traits>;
	using Pointer = typename Traits::template object_pointer_type<GCObj>;
	int releases = 0;
	WeakPasses passes;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	Binding binding(isolate,
		[&](v8::Isolate*, Pointer const& ptr)
		{
			++releases;
			Traits::destroy(ptr);
		});
	Pointer native;
	{
		v8::HandleScope wrapper_scope(isolate);
		auto wrapper = Binding::create_object(isolate, 7);
		native = Binding::unwrap_object(isolate, wrapper);
		passes.watch(isolate, witness, wrapper);
	}

	passes.reach_first_pass(isolate);
	check_eq("first-pass collection leaves native destruction to the owner", releases, 0);
	check_ex<std::runtime_error>("a pending owned object cannot be borrowed", [&] { Binding::reference_external(isolate, native); });

	Binding::destroy_objects(isolate);
	check("explicit retirement ran before the weak second pass", !passes.second);
	check_eq("explicit retirement releases the pending native object once", releases, 1);
	force_gc(isolate);
	check("the queued weak second pass was processed", passes.second);
	check_eq("the late weak callback does not repeat native destruction", releases, 1);
}

template<typename Traits>
void test_reference_between_weak_passes(typename Traits::template object_pointer_type<GCObj> const& native)
{
	using Binding = v8pp::class_<GCObj, Traits>;
	WeakPasses passes;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	Binding binding(isolate);
	binding.template fast_property<&GCObj::get>("value");
	{
		v8::HandleScope wrapper_scope(isolate);
		auto original = Binding::reference_external(isolate, native);
		check("an indexed reference returns the original wrapper", Binding::reference_external(isolate, native) == original);
		passes.watch(isolate, witness, original);
	}
	passes.reach_first_pass(isolate);
	if constexpr (std::same_as<Traits, v8pp::shared_ptr_traits>)
	{
		std::shared_ptr<GCObj> other(std::make_shared<int>(), native.get());
		check_ex<std::runtime_error>("replacement requires the same owner", [&] { Binding::reference_external(isolate, other); });
	}
	auto replacement = Binding::reference_external(isolate, native);
	check("a collected reference can be replaced before the second pass", !passes.second && !replacement.IsEmpty());
	force_gc(isolate);
	check("the late second pass preserves the replacement", passes.second && Binding::find_object(isolate, native) == replacement);
	check("the replacement still references the native object", Binding::unwrap_object(isolate, replacement) == native);
	Binding::unreference_external(isolate, native);
}

void test_shared_reimport_between_weak_passes(bool initially_imported, bool fast = false)
{
	using Traits = v8pp::shared_ptr_traits;
	using Binding = v8pp::class_<GCObj, Traits>;
	int releases = 0;
	WeakPasses passes;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	Binding binding(isolate, [&](v8::Isolate*, std::shared_ptr<GCObj> const&) { ++releases; });
	if (fast)
	{
		binding.fast_property<&GCObj::get>("value");
	}
	auto native = Traits::create<GCObj>(7);
	std::weak_ptr<GCObj> lifetime = native;
	{
		v8::HandleScope wrapper_scope(isolate);
		auto wrapper = initially_imported ? Binding::import_external(isolate, native) : Binding::reference_external(isolate, native);
		// Native lookup may cache a second weak handle. Both must clear in the first pass.
		check("native lookup returns the original wrapper", Binding::find_object(isolate, native) == wrapper);
		passes.watch(isolate, witness, wrapper);
		check_ex<std::runtime_error>("import rejects an already live wrapper", [&] { Binding::import_external(isolate, native); });
	}

	passes.reach_first_pass(isolate);
	check("first-pass collection has cleared the previous wrapper", Binding::find_object(isolate, native).IsEmpty());
	{
		auto other_owner = std::make_shared<int>();
		std::shared_ptr<GCObj> mismatched(other_owner, native.get());
		check_ex<std::runtime_error>(
			"replacement rejects a different owner at the same address", [&] { Binding::import_external(isolate, mismatched); });
		check("owner mismatch leaves the weak second pass pending", !passes.second);
	}
	{
		v8::HandleScope wrapper_scope(isolate);
		auto replacement = Binding::import_external(isolate, native);
		check("a pending wrapper can be replaced", !replacement.IsEmpty());
		check("the replacement wraps the same shared object", Binding::unwrap_object(isolate, replacement) == native);
		check("the import completed before the old second pass", !passes.second);
		force_gc(isolate);
		check("the old second pass ran", passes.second);
		check("the old second pass preserved the replacement identity", Binding::find_object(isolate, native) == replacement);
		check_eq("the replacement retains responsibility for native destruction", releases, 0);
		native.reset();
		check("the replacement keeps the shared object alive", !lifetime.expired());
	}

	force_gc(isolate);
	check_eq("retiring the replacement invokes its native destruction once", releases, 1);
	check("the shared owner is released", lifetime.expired());
}

void test_shared_reimport_with_second_pass_during_preparation(bool throw_from_constant)
{
	struct Item
	{
		std::function<int()> read;
		int constant() const { return read(); }
	};
	using Binding = v8pp::class_<Item, v8pp::shared_ptr_traits>;
	int releases = 0;
	bool collect_during_read = false;
	WeakPasses passes;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::Global<v8::Object> witness;
	Binding binding(isolate, [&](v8::Isolate*, std::shared_ptr<Item> const&) { ++releases; });
	binding.const_property("constant", &Item::constant);
	auto native = std::make_shared<Item>(Item{ [&]
		{
			if (collect_during_read)
			{
				force_gc(isolate, false);
				if (throw_from_constant)
				{
					throw std::runtime_error("constant unavailable during replacement");
				}
			}
			return 42;
		} });
	std::weak_ptr<Item> lifetime = native;
	{
		v8::HandleScope wrapper_scope(isolate);
		passes.watch(isolate, witness, Binding::import_external(isolate, native));
	}

	passes.reach_first_pass(isolate);
	collect_during_read = true;
	if (throw_from_constant)
	{
		std::string error;
		try
		{
			Binding::import_external(isolate, native);
		}
		catch (std::runtime_error const& thrown)
		{
			error = thrown.what();
		}
		check_eq("failed replacement retains the original setup error", error, std::string("constant unavailable during replacement"));
		check("old second pass ran during failed preparation", passes.second);
		check("failed preparation did not publish a wrapper", Binding::find_object(isolate, native).IsEmpty());
		force_gc(isolate);
		check_eq("rollback retires only the old import", releases, 1);
		check("rollback leaves the caller's owner alive", !lifetime.expired());
		native.reset();
	}
	else
	{
		{
			v8::HandleScope wrapper_scope(isolate);
			auto replacement = Binding::import_external(isolate, native);
			check("old second pass ran during successful preparation", passes.second);
			check("the replacement is registered", Binding::find_object(isolate, native) == replacement);
			auto constant = replacement->Get(context.impl(), v8pp::to_v8(isolate, "constant")).ToLocalChecked();
			check_eq("replacement exposes the prepared JavaScript constant", v8pp::from_v8<int>(isolate, constant), 42);
			check_eq("replacement keeps the old import's destruction pending", releases, 0);
			native.reset();
		}
		force_gc(isolate);
	}
	check_eq("the imported object was retired exactly once", releases, 1);
	check("the native shared owner was released", lifetime.expired());
}
#endif

#if V8PP_ENABLE_MANAGED_WRAPPERS
void test_managed_wrapper_thread_transfer()
{
	using Binding = v8pp::class_<GCObj>;
	auto* platform = managed_test_platform();
	if (!platform)
	{
		return;
	}

	int releases = 0;
	auto managed = v8pp::context::create_isolate(*platform);
	auto* isolate = managed.get();
	check("thread-transfer test uses managed wrappers", v8pp::context::has_managed_wrappers(isolate));
	std::unique_ptr<v8pp::context> context;
	std::exception_ptr worker_error;
	std::thread worker(
		[&]
		{
			v8::Locker lock(isolate);
			v8::Isolate::Scope isolate_scope(isolate);
			v8::HandleScope scope(isolate);
			try
			{
				auto bound = std::make_unique<v8pp::context>(isolate, nullptr, false, false);
				v8::Context::Scope context_scope(bound->impl());
				Binding binding(isolate,
					[&](v8::Isolate*, GCObj* const& ptr)
					{
						++releases;
						delete ptr;
					});
				binding.ctor<int>().function("get", &GCObj::get);
				bound->class_("TransferObject", binding);
				check_eq("worker registers a wrapper on a transferred isolate",
					run_script<int>(*bound, "var transferObject = new TransferObject(42); transferObject.get()"), 42);
				context = std::move(bound);
			}
			catch (...)
			{
				worker_error = std::current_exception();
			}
		});
	worker.join();
	if (worker_error)
	{
		std::rethrow_exception(worker_error);
	}

	{
		v8::Locker lock(isolate);
		v8::Isolate::Scope isolate_scope(isolate);
		v8::HandleScope scope(isolate);
		auto bound = std::move(context);
		v8::Context::Scope context_scope(bound->impl());
		check_eq("the same wrapper dispatches after returning to the creator thread", run_script<int>(*bound, "transferObject.get()"), 42);
		run_script<bool>(*bound, "transferObject = null; true");
		force_gc(isolate);
		check_eq("GC retires the transferred managed wrapper once", releases, 1);
		v8pp::dispose_bindings(isolate);
		check_eq("final disposal preserves the transferred wrapper's release count", releases, 1);
	}
}
#endif

} // anonymous namespace

void test_gc_stress()
{
	{
		std::weak_ptr<int> captured;
		{
			auto context = make_test_context();
			v8::HandleScope scope(context.isolate());
			auto value = std::make_shared<int>(42);
			captured = value;
			context.function("captured", [value] { return *value; });
			value.reset();
			check_eq("captured callback works before teardown", run_script<int>(context, "captured()"), 42);
		}
		check("context teardown releases native callback captures without GC", captured.expired());
	}

	{
		struct Left
		{
			int value = 11;
		};
		struct Right
		{
			int value = 22;
			int get() const { return value; }
		};
		struct Both
			: Left
			, Right
		{
		};
		auto check_const_property = []<typename Traits>()
		{
			auto context = make_test_context();
			auto* isolate = context.isolate();
			v8::HandleScope scope(isolate);
			v8pp::class_<Right, Traits> base(isolate);
			base.const_property("constant", &Right::get);
			v8pp::class_<Both, Traits> derived(isolate);
			derived.template inherit<Right>().template ctor<>();
			context.class_("Both", derived);
			check_eq("inherited constant property adjusts the base pointer", run_script<int>(context, "new Both().constant"), 22);
		};
		check_const_property.template operator()<v8pp::raw_ptr_traits>();
		check_const_property.template operator()<v8pp::shared_ptr_traits>();
	}

	{
		GCObj item(42);
		test_repeated_reference<v8pp::raw_ptr_traits>(&item);
		test_repeated_reference<v8pp::shared_ptr_traits>(std::make_shared<GCObj>(42));
	}
	test_reference_internal<v8pp::raw_ptr_traits>();
	test_reference_internal<v8pp::shared_ptr_traits>();
	test_internal_retirement();
	test_gc_stress_bulk<v8pp::raw_ptr_traits>();
	test_gc_stress_bulk<v8pp::shared_ptr_traits>();

	test_gc_stress_mixed_lifespan<v8pp::raw_ptr_traits>();
	test_gc_stress_mixed_lifespan<v8pp::shared_ptr_traits>();

	test_gc_stress_rapid_cycles<v8pp::raw_ptr_traits>();
	test_gc_stress_rapid_cycles<v8pp::shared_ptr_traits>();

	test_gc_stress_inheritance<v8pp::raw_ptr_traits>();
	test_gc_stress_inheritance<v8pp::shared_ptr_traits>();
	test_pending_collection_with_explicit_destruction<v8pp::raw_ptr_traits>();
	test_pending_collection_with_explicit_destruction<v8pp::shared_ptr_traits>();
#if V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION == 9 && V8_BUILD_NUMBER == 202 && V8_PATCH_LEVEL == 28
	test_internal_between_weak_passes();
	test_callback_cleanup_between_weak_passes(callback_cleanup::reset);
	test_callback_cleanup_between_weak_passes(callback_cleanup::dispose);
	test_callback_cleanup_between_weak_passes(callback_cleanup::during_dispatch);
	test_explicit_destruction_between_weak_passes<v8pp::raw_ptr_traits>();
	test_explicit_destruction_between_weak_passes<v8pp::shared_ptr_traits>();
	{
		GCObj item(42);
		test_reference_between_weak_passes<v8pp::raw_ptr_traits>(&item);
		test_reference_between_weak_passes<v8pp::shared_ptr_traits>(std::make_shared<GCObj>(42));
	}
	test_shared_reimport_between_weak_passes(false);
	test_shared_reimport_between_weak_passes(true);
	test_shared_reimport_between_weak_passes(true, true);
	test_shared_reimport_with_second_pass_during_preparation(false);
	test_shared_reimport_with_second_pass_during_preparation(true);
#endif
#if V8PP_ENABLE_MANAGED_WRAPPERS
	test_managed_wrapper_thread_transfer();
#endif
}
