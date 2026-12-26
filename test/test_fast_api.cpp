#include "v8pp/class.hpp"
#include "v8pp/context.hpp"
#include "v8pp/fast_api.hpp"
#include "v8pp/module.hpp"

#include "test.hpp"

// Free functions for fast API testing
static int32_t fast_add(int32_t a, int32_t b)
{
	return a + b;
}
static double fast_mul(double a, double b)
{
	return a * b;
}
static bool fast_negate(bool x) noexcept
{
	return !x;
}
static uint32_t fast_square(uint32_t x)
{
	return x * x;
}

// Non-compatible functions (should silently fall back to slow-only)
static std::string slow_greet(std::string const& name)
{
	return "hello " + name;
}
static int isolate_func(v8::Isolate* isolate, int x)
{
	return isolate == v8::Isolate::GetCurrent() ? x : -1;
}

// Compile-time compatibility checks
static_assert(v8pp::detail::is_fast_api_compatible<decltype(&fast_add)>::value);
static_assert(v8pp::detail::is_fast_api_compatible<decltype(&fast_mul)>::value);
static_assert(v8pp::detail::is_fast_api_compatible<decltype(&fast_negate)>::value);
static_assert(v8pp::detail::is_fast_api_compatible<decltype(&fast_square)>::value);
static_assert(!v8pp::detail::is_fast_api_compatible<decltype(&slow_greet)>::value);
static_assert(!v8pp::detail::is_fast_api_compatible<decltype(&isolate_func)>::value);

// Return type checks
static_assert(v8pp::detail::is_fast_return_type_v<void>);
static_assert(v8pp::detail::is_fast_return_type_v<bool>);
static_assert(v8pp::detail::is_fast_return_type_v<int32_t>);
static_assert(v8pp::detail::is_fast_return_type_v<float>);
static_assert(v8pp::detail::is_fast_return_type_v<double>);
static_assert(!v8pp::detail::is_fast_return_type_v<int64_t>);
static_assert(!v8pp::detail::is_fast_return_type_v<std::string>);

// Arg type checks
static_assert(v8pp::detail::is_fast_arg_type_v<int32_t>);
static_assert(v8pp::detail::is_fast_arg_type_v<int64_t>);
static_assert(v8pp::detail::is_fast_arg_type_v<uint64_t>);
static_assert(!v8pp::detail::is_fast_arg_type_v<std::string>);
static_assert(!v8pp::detail::is_fast_arg_type_v<v8::Isolate*>);

namespace {

int32_t numeric_identity(int32_t value) noexcept
{
	return value;
}

template<auto Function>
concept can_wrap_numeric = requires(v8::Isolate* isolate) { v8pp::wrap_fast_function<Function>(isolate); };

static_assert(can_wrap_numeric<&numeric_identity>);
static_assert(!can_wrap_numeric<&fast_add>);
static_assert(!can_wrap_numeric<&fast_negate>);

#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
void test_numeric_registration()
{
	bool ran = false;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto install = [isolate](std::string_view name, v8::BeforeCallEnteredCallback hook)
	{
		struct hook_scope
		{
			hook_scope(v8::Isolate* isolate, v8::BeforeCallEnteredCallback hook) : isolate(isolate), hook(hook)
			{
				isolate->AddBeforeCallEnteredCallback(hook);
			}
			~hook_scope() { isolate->RemoveBeforeCallEnteredCallback(hook); }
			hook_scope(hook_scope const&) = delete;
			hook_scope& operator=(hook_scope const&) = delete;
			v8::Isolate* isolate;
			v8::BeforeCallEnteredCallback hook;
		};
		hook_scope guard{ isolate, hook };
		return v8pp::wrap_fast_function<&numeric_identity>(isolate, name);
	};
	static thread_local std::string name;
	name = "initial";
	isolate->EnqueueMicrotask([](void* data) { *static_cast<bool*>(data) = true; }, &ran);
	auto fn = install(name, [](v8::Isolate*) { name.front() = 'X'; });
	bool const early = ran;
	isolate->PerformMicrotaskCheckpoint();
	check("registration leaves queued microtasks for the host checkpoint", !early && ran);
	context.value("alias", fn);
	check("registration copies the name before invoking embedder hooks", run_script<bool>(context, "alias.name === 'initial'"));
	check_ex<std::runtime_error>("cleanup during registration prevents publication",
		[&install] { (void)install("retired", [](v8::Isolate* current) { v8pp::cleanup(current); }); });
}
#endif

void test_numeric_callbacks()
{
	static unsigned numeric_calls = 0;
	struct counter
	{
		static uint32_t add(uint32_t a, uint32_t b) noexcept
		{
			++numeric_calls;
			return a + b;
		}
	};
	bool drained = false;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	numeric_calls = 0;
	context.value("add", v8pp::wrap_fast_function<&counter::add>(isolate, "add"));
	context.value("integer", v8pp::wrap_fast_function<&numeric_identity>(isolate, "integer"));
	check("integer calls preserve the full range and reject construction", run_script<bool>(context, R"(
		(() => {
			if (add.name !== "add" || add.length !== 0 || "prototype" in add ||
				add(-1, 0) !== 4294967295 || add(4294967295, 2) !== 1 ||
				integer(4294967295) !== -1 || integer(-2.75) !== -2 ||
				integer(NaN) !== 0 || integer(Infinity) !== 0) return false;
			try { new add(1, 2); return false; } catch (e) { return e instanceof TypeError; }
		})()
	)"));

	check("wrong arity and non-numeric inputs never reach the native function", run_script<bool>(context, R"(
		(() => {
			for (const values of [[], [1], [1, 2, 3, 4], ["2", 3], [1, null], [2, true], [1n, 2]]) {
				try { add(...values); return false; } catch (e) {
					if (!(e instanceof Error)) return false;
					if (values.length !== 2 && !e.message.endsWith("Expected 2 but got " + values.length)) return false;
				}
			}
			return true;
		})()
	)"));
	check_eq("only the two valid additions ran", numeric_calls, 2u);

	auto entered = isolate->GetCurrentContext();
	bool const allowed = entered->IsCodeGenerationFromStringsAllowed();
	entered->AllowCodeGenerationFromStrings(false);
	auto restricted = v8pp::wrap_fast_function<&counter::add>(isolate, "restricted");
	entered->AllowCodeGenerationFromStrings(allowed);
	context.value("restricted", restricted);
	check_eq("a context with string compilation disabled still has a checked binding", run_script<int>(context, "restricted(1, 2)"), 3);

#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	v8pp::detail::reset_dispatch_counts();
#endif
	check_eq("a saved numeric function warms up with the right result", run_script<int>(context, R"(
		const savedAdd = add;
		function increment(n) { return savedAdd(n, 1); }
		let total = 0;
		for (let i = 0; i < 100000; ++i) total = increment(total);
		total
	)"),
		100000);
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	auto const counts = v8pp::detail::read_dispatch_counts();
	check_eq("each warmed call chose one entry", counts.optimized_numeric_entries + counts.checked_numeric_entries, 100000u);
#endif
	v8pp::detail::defer_native_destruction(isolate, [&drained] { drained = true; });
	check_eq("a pending destructor selects checked dispatch", run_script<int>(context, "increment(41)"), 42);
	check("the pending destructor ran", drained);
	check_eq("retry invokes native code exactly once", numeric_calls, 100004u);
	v8pp::cleanup(isolate);
	context.value("add", v8pp::wrap_fast_function<&counter::add>(isolate, "add"));
	check("a saved numeric call cannot resume on a replacement registration", run_script<bool>(context, R"(
		(() => {
			for (const call of [() => increment(1), () => savedAdd(1, "x"), () => savedAdd(1, 2, 3)]) {
				try { call(); return false; } catch (e) {
					if (!(e instanceof Error) || e.message !== "native binding has been retired") return false;
				}
			}
			return add(40, 2) === 42;
		})()
	)"));
	check_eq("retired entries skipped native work", numeric_calls, 100005u);
}

} // namespace

void test_fast_api()
{
#ifdef V8PP_HAS_FAST_NUMERIC_CALLS
	test_numeric_registration();
#endif
	test_numeric_callbacks();

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	// Free function: int32_t + int32_t
	context.function("fast_add", v8pp::fast_fn<&fast_add>);
	check_eq("fast_api: add ints", run_script<int>(context, "fast_add(10, 20)"), 30);
	check_eq("fast_api: add negative", run_script<int>(context, "fast_add(-5, 3)"), -2);

	// Free function: double * double
	context.function("fast_mul", v8pp::fast_fn<&fast_mul>);
	check_eq("fast_api: mul doubles", run_script<double>(context, "fast_mul(1.5, 3.0)"), 4.5);

	// Bool return
	context.function("fast_negate", v8pp::fast_fn<&fast_negate>);
	check_eq("fast_api: negate true", run_script<bool>(context, "fast_negate(true)"), false);
	check_eq("fast_api: negate false", run_script<bool>(context, "fast_negate(false)"), true);

	// uint32_t
	context.function("fast_square", v8pp::fast_fn<&fast_square>);
	check_eq("fast_api: square", run_script<int>(context, "fast_square(7)"), 49);
	context.function("unsignedIdentity", [](uint32_t value) { return value; });
	check("primitive callback results preserve the full numeric range", run_script<bool>(context, R"(
		fast_add(-2147483648, 0) === -2147483648 &&
		fast_add(2147483647, 0) === 2147483647 &&
		unsignedIdentity(4294967295) === 4294967295 &&
		Object.is(fast_mul(-0, 1), -0) && Number.isNaN(fast_mul(NaN, 1))
	)"));

	// Non-compatible function silently falls back to slow
	context.function("slow_greet", v8pp::fast_fn<&slow_greet>);
	check_eq("fast_api: slow fallback", run_script<std::string>(context, "slow_greet('world')"), "hello world");
	context.function("withIsolate", v8pp::fast_fn<&isolate_func>);
	check_eq("fast-tagged fallback receives the active isolate", run_script<int>(context, "withIsolate(42)"), 42);

	// Module function with fast API
	{
		v8pp::module m(isolate);
		m.function("compute", v8pp::fast_fn<&fast_add>);
		context.module("fast_mod", m);

		check_eq("fast_api: module func", run_script<int>(context, "fast_mod.compute(3, 4)"), 7);
	}

	// Class member function with fast API
	{
		struct Vec
		{
			int32_t x = 0;
			int32_t y = 0;
			int32_t sum() const { return x + y; }
			int32_t dot(int32_t ox, int32_t oy) const { return x * ox + y * oy; }
		};

		v8pp::class_<Vec> vec_class(isolate);
		vec_class.ctor<>()
			.var("x", &Vec::x)
			.var("y", &Vec::y)
			.function("sum", v8pp::fast_fn<&Vec::sum>)
			.function("dot", v8pp::fast_fn<&Vec::dot>);
		context.class_("Vec", vec_class);

		check_eq("fast_api: member sum", run_script<int>(context, "var v = new Vec(); v.x = 3; v.y = 4; v.sum()"), 7);
		check_eq("fast_api: member dot", run_script<int>(context, "v.dot(2, 3)"), 18);
	}

	// Class property with fast API getter (read-only)
	{
		struct Point
		{
			int32_t x = 0;
			int32_t y = 0;
			int32_t get_x() const noexcept { return x; }
			int32_t get_y() const { return y; }
			void set_x(int32_t v) noexcept { x = v; }
			void set_y(int32_t v) { y = v; }
		};

		static_assert(v8pp::fast_function<&Point::get_x>::compatible);
		static_assert(v8pp::fast_function<&Point::set_x>::compatible);
		v8pp::class_<Point> point_class(isolate);
		point_class.ctor<>()
			.var("x", &Point::x)
			.var("y", &Point::y)
			.property("fast_x", v8pp::fast_fn<&Point::get_x>)
			.property("fast_xy", v8pp::fast_fn<&Point::get_x>, v8pp::fast_fn<&Point::set_x>);
		context.class_("Point", point_class);

		// Read-only fast property
		check_eq("fast_api: class read-only property", run_script<int>(context, "var p = new Point(); p.x = 42; p.fast_x"), 42);

		// Read-only should not be writable
		check_eq("fast_api: class read-only property is readonly", run_script<int>(context, "p.fast_x = 999; p.fast_x"), 42);

		// Read-write fast property
		check_eq("fast_api: class read-write property get", run_script<int>(context, "p = new Point(); p.x = 10; p.fast_xy"), 10);

		check_eq("fast_api: class read-write property set", run_script<int>(context, "p.fast_xy = 77; p.x"), 77);
	}

	// Class property with fast getter + slow setter
	{
		struct Gauge
		{
			int32_t val = 0;
			int32_t get_val() const { return val; }
			void set_val(v8::Isolate*, int32_t v) { val = v; }
		};

		v8pp::class_<Gauge> gauge_class(isolate);
		gauge_class.ctor<>().property("mixed", v8pp::fast_fn<&Gauge::get_val>, &Gauge::set_val);
		context.class_("Gauge", gauge_class);

		check_eq("fast_api: mixed property get", run_script<int>(context, "var g = new Gauge(); g.mixed"), 0);

		check_eq("fast_api: mixed property set+get", run_script<int>(context, "g.mixed = 42; g.mixed"), 42);
	}

	// Module property with fast API
	{
		static int32_t mod_value = 0;

		struct ModState
		{
			static int32_t get_val() { return mod_value; }
			static void set_val(int32_t v) { mod_value = v; }
			static int32_t get_const() { return 123; }
		};

		v8pp::module m(isolate);
		m.property("fast_val", v8pp::fast_fn<&ModState::get_val>, v8pp::fast_fn<&ModState::set_val>);
		m.property("fast_const", v8pp::fast_fn<&ModState::get_const>);
		context.module("fmod", m);

		// Read-write module property
		mod_value = 0;
		check_eq("fast_api: module read-write property set+get", run_script<int>(context, "fmod.fast_val = 55; fmod.fast_val"), 55);
		check_eq("fast_api: module property updated C++ side", mod_value, 55);

		// Read-only module property
		check_eq("fast_api: module read-only property", run_script<int>(context, "fmod.fast_const"), 123);

		// Read-only should not be writable
		check_eq(
			"fast_api: module read-only property is readonly", run_script<int>(context, "fmod.fast_const = 999; fmod.fast_const"), 123);
	}

	// Module property with fast getter + slow setter
	{
		static int32_t mixed_val = 0;

		struct MixedMod
		{
			static int32_t get_val() { return mixed_val; }
			static void set_val(int32_t v) { mixed_val = v; }
		};

		v8pp::module m(isolate);
		m.property("mixed", v8pp::fast_fn<&MixedMod::get_val>, &MixedMod::set_val);
		context.module("mmod", m);

		mixed_val = 0;
		check_eq("fast_api: module mixed property set+get", run_script<int>(context, "mmod.mixed = 33; mmod.mixed"), 33);
		check_eq("fast_api: module mixed property updated C++ side", mixed_val, 33);
	}

	struct FirstBase
	{
		int32_t unrelated = 900;
	};
	struct SecondBase
	{
		int32_t value = 3;
		int32_t read() const { return value; }
		int32_t add(int32_t delta)
		{
			value += delta;
			return value;
		}
	};
	struct BothBases
		: FirstBase
		, SecondBase
	{
	};
	BothBases probe;
	check("secondary base requires address adjustment", static_cast<void*>(&probe) != static_cast<void*>(static_cast<SecondBase*>(&probe)));

	v8pp::class_<SecondBase> second(isolate);
	second.function("read", v8pp::fast_fn<&SecondBase::read>)
		.function("add", v8pp::fast_fn<&SecondBase::add>)
		.property("fastValue", v8pp::fast_fn<&SecondBase::read>);
	v8pp::class_<BothBases> both(isolate);
	both.ctor<>().inherit<SecondBase>();
	context.class_("BothBases", both);
	check_eq("fast-tagged operations address the secondary base", run_script<int>(context, R"(
		var receiver = new BothBases();
		receiver.add(8) + receiver.read() + receiver.fastValue
	)"),
		33);
	run_script<int>(context, "for (let i = 0; i < 10000; ++i) receiver.add(0); receiver.read()");
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	v8pp::detail::reset_dispatch_counts();
#endif
	check_eq("warmed fast-tagged operations preserve receiver", run_script<int>(context, R"(
		var total = 0;
		for (let i = 0; i < 10000; ++i) total += receiver.add(0) + receiver.read() + receiver.fastValue;
		total
	)"),
		330000);
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	auto counts = v8pp::detail::read_dispatch_counts();
	check_eq("fast-tagged members used checked dispatch", counts.checked_member_entries, 30000u);
	check_eq("no unchecked optimized dispatch ran", counts.optimized_member_entries, 0u);
	check_eq("class callbacks reuse their registered class", counts.expected_class_lookups, 0u);
	check_eq("class callbacks still authenticate each receiver", counts.receiver_checks, 30000u);
#endif
	context.function("readSecond", v8pp::fast_fn<&SecondBase::read>);
	check_eq("standalone member calls can resolve a secondary base",
		run_script<int>(context, "var savedRead = receiver.read; readSecond.call(receiver)"), 11);
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	check_eq("a standalone member looks up the declaring class", v8pp::detail::read_dispatch_counts().expected_class_lookups, 1u);
#endif
	v8pp::class_<SecondBase>::destroy(isolate);
	v8pp::class_<SecondBase> rebound(isolate);
	rebound.ctor<>();
	context.class_("Rebound", rebound);
	check("a saved class method cannot use a replacement registration", run_script<bool>(context, R"(
		var fresh = new Rebound();
		try { savedRead.call(fresh); false; } catch (e) { e.message.includes("retired") && readSecond.call(fresh) === 3; }
	)"));
	check_eq("fast-tagged module alias works before reset", run_script<int>(context, "var savedFast = fast_add; savedFast(2, 4)"), 6);
	v8pp::cleanup(isolate);
	check("fast-tagged function alias is revoked", run_script<bool>(context, R"(
		try { savedFast(2, 4); false; } catch (e) { e.message.includes("retired"); }
	)"));
}
