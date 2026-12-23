#include "v8pp/class.hpp"
#include "v8pp/context.hpp"
#include "v8pp/module.hpp"
#include "v8pp/overload.hpp"

#include "test.hpp"

namespace {

struct option_argument
{
	bool enabled;
};

} // namespace

template<>
struct v8pp::is_wrapped_class<option_argument> : std::false_type
{
};

template<>
struct v8pp::convert<option_argument>
{
	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		return value->IsObject() &&
			value.As<v8::Object>()->Has(isolate->GetCurrentContext(), v8pp::to_v8_name(isolate, "option")).FromMaybe(false);
	}

	static option_argument from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		v8::Local<v8::Value> option;
		return { value.As<v8::Object>()->Get(isolate->GetCurrentContext(), v8pp::to_v8_name(isolate, "option")).ToLocal(&option) &&
			option->IsTrue() };
	}
};

// Free functions for overload testing
static int add_int(int a, int b)
{
	return a + b;
}
static double add_double(double a, double b)
{
	return a + b;
}
static std::string add_string(std::string const& a, std::string const& b)
{
	return a + b;
}
static int negate_int(int a)
{
	return -a;
}

template<typename Traits>
void test_wrapped_overload_selection()
{
	struct A
	{
	};
	struct B
	{
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<A, Traits> a(isolate);
	v8pp::class_<B, Traits> b(isolate);
	a.template ctor<>();
	b.template ctor<>();
	context.class_("OverloadA", a).class_("OverloadB", b);
	using APointer = typename Traits::template object_pointer_type<A>;
	using BPointer = typename Traits::template object_pointer_type<B>;
	context.value("wrapped_overload",
		v8pp::wrap_overload<Traits>(
			isolate, "wrapped_overload", [](APointer const& value) { return value ? 1 : -1; },
			[](BPointer const& value) { return value ? 2 : -2; }));
	check_eq("overload selects actual wrapped type", run_script<int>(context, "wrapped_overload(new OverloadB())"), 2);
	check_eq(
		"overload rejects unrelated objects", run_script<bool>(context, "try { wrapped_overload({}); false; } catch (e) { true; }"), true);
}

template<typename Traits>
void test_overload_probe_receiver()
{
	struct Item
	{
		explicit Item(int id) : id(id) {}
		int read(option_argument option) const { return option.enabled ? id : 0; }
		int fallback(v8::Local<v8::Value>) const { return -id; }
		int id;
	};
	using Binding = v8pp::class_<Item, Traits>;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate);
	binding.template ctor<int>()
		.function("read", &Item::read, &Item::fallback)
		.function("mixed", [](option_argument) { return 7; }, &Item::fallback);
	context.class_("Item", binding);
	context.function(
		"retire", [isolate](v8::Local<v8::Value> item) { Binding::destroy_object(isolate, Binding::unwrap_object(isolate, item)); });

	check("a successful probe cannot redirect a call to a replacement receiver", run_script<bool>(context, R"(
		(() => {
			const original = new Item(1), replacement = new Item(2);
			const delegate = Object.create(original);
			let converted = false;
			const input = new Proxy({ get option() { converted = true; return true; } }, { has() {
				retire(original);
				Object.setPrototypeOf(delegate, replacement);
				return true;
			} });
			try { delegate.read(input); } catch (error) {
				return !converted && error.message.includes("retired") && delegate.read({ option: true }) === 2;
			}
			return false;
		})()
	)"));
	check("a static probe cannot redirect a later member", run_script<bool>(context, R"(
		(() => {
			const delegate = Object.create(new Item(1));
			const input = new Proxy({}, { has() {
				Object.setPrototypeOf(delegate, new Item(2));
				return false;
			} });
			return delegate.mixed(input) === -1 && Item.mixed({ option: true }) === 7;
		})()
	)"));
	check("overload selection and fallback keep a live original receiver", run_script<bool>(context, R"(
		[true, false].every(match => {
			const delegate = Object.create(new Item(1));
			const input = new Proxy({ option: true }, { has() {
				Object.setPrototypeOf(delegate, new Item(2));
				return match;
			} });
			return delegate.read(input) === (match ? 1 : -1) && delegate.read({}) === -2;
		})
	)"));
}

void test_interrupted_argument_conversion()
{
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto read = [](option_argument first, option_argument second)
	{
		return first.enabled && second.enabled;
	};
	context.function("readBoth", read);
	context.function("readDefault", read, v8pp::defaults(option_argument{ true }));
	context.function("readOverload", read, [] { return false; });
	context.function("readOverloadDefault", v8pp::with_defaults(read, v8pp::defaults(option_argument{ true })), [] { return false; });
	context.function("retire", [isolate] { v8pp::cleanup(isolate); });
	check("a pending conversion exception stops later argument getters", run_script<bool>(context, R"(
		[readBoth, readDefault, readOverload, readOverloadDefault].every(read => {
			let reads = 0;
			const original = {};
			const input = { get option() { ++reads; throw original; } };
			try { read(input, input); } catch (error) { return error === original && reads === 1; }
			return false;
		})
	)"));
	check("retirement during conversion stops later argument getters", run_script<bool>(context, R"(
		(() => {
			let reads = 0;
			const input = { get option() { if (++reads === 1) retire(); return true; } };
			try { readBoth(input, input); } catch (error) { return error.message.includes("retired") && reads === 1; }
			return false;
		})()
	)"));
}

void test_overload()
{
	test_wrapped_overload_selection<v8pp::raw_ptr_traits>();
	test_wrapped_overload_selection<v8pp::shared_ptr_traits>();
	test_overload_probe_receiver<v8pp::raw_ptr_traits>();
	test_overload_probe_receiver<v8pp::shared_ptr_traits>();
	test_interrupted_argument_conversion();
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	// Arity-based dispatch
	// f(int) vs f(int, int)
	context.function("arity_test", static_cast<int (*)(int)>(&negate_int), static_cast<int (*)(int, int)>(&add_int));

	check_eq("overload: arity 1 arg", run_script<int>(context, "arity_test(5)"), -5);
	check_eq("overload: arity 2 args", run_script<int>(context, "arity_test(3, 7)"), 10);

	// Type-based dispatch
	// f(int, int) vs f(string, string)
	context.function("type_test", &add_int, &add_string);

	check_eq("overload: type int", run_script<int>(context, "type_test(10, 20)"), 30);
	check_eq("overload: type string", run_script<std::string>(context, "type_test('hello', ' world')"), "hello world");

	// Mixed arity + type
	// f(int) vs f(double, double)
	context.function("mixed_test", static_cast<int (*)(int)>(&negate_int), static_cast<double (*)(double, double)>(&add_double));

	check_eq("overload: mixed 1 arg", run_script<int>(context, "mixed_test(42)"), -42);
	check_eq("overload: mixed 2 args", run_script<double>(context, "mixed_test(1.5, 2.5)"), 4.0);

	// Lambda overloads
	context.function("lambda_test", [](int x) { return x * 2; }, [](std::string const& s) { return s + s; });

	check_eq("overload: lambda int", run_script<int>(context, "lambda_test(7)"), 14);
	check_eq("overload: lambda string", run_script<std::string>(context, "lambda_test('ab')"), "abab");

	// No match → error
	check_ex<std::runtime_error>("overload: no match", [&context] { run_script<int>(context, "arity_test()"); });

	// Module function overloads
	{
		v8pp::module m(isolate);
		m.function("compute", [](int x) { return x * x; }, [](int x, int y) { return x + y; });
		context.module("ovl_mod", m);

		check_eq("overload: module 1 arg", run_script<int>(context, "ovl_mod.compute(5)"), 25);
		check_eq("overload: module 2 args", run_script<int>(context, "ovl_mod.compute(3, 4)"), 7);
	}

	// Overload with defaults
	{
		context.function("defaults_overload", v8pp::with_defaults([](int a, int b) { return a + b; }, v8pp::defaults(10)),
			[](std::string s) { return s; });

		check_eq("overload: defaults int both", run_script<int>(context, "defaults_overload(3, 7)"), 10);
		check_eq("overload: defaults int default", run_script<int>(context, "defaults_overload(5)"), 15);
		check_eq("overload: explicit undefined uses default", run_script<int>(context, "defaults_overload(5, undefined)"), 15);
		check_eq("overload: defaults string", run_script<std::string>(context, "defaults_overload('hi')"), "hi");
	}

	// Class member overloads
	{
		struct Calc
		{
			int value = 0;
			int add_one(int n)
			{
				value += n;
				return value;
			}
			int add_two(int a, int b)
			{
				value += a + b;
				return value;
			}
		};

		v8pp::class_<Calc> calc_class(isolate);
		calc_class.ctor().function("add", v8pp::with_defaults(&Calc::add_one, v8pp::defaults(2)), &Calc::add_two);
		context.class_("Calc", calc_class);

		check_eq("overload: class 1 arg", run_script<int>(context, "var calc = new Calc(); calc.add(5)"), 5);
		check_eq("overload: class 2 args", run_script<int>(context, "calc.add(3, 7)"), 15);
		check_eq("member overload applies its default to the same receiver", run_script<int>(context, "calc.add()"), 17);
	}

	// v8pp::overload<Sig> selector
	{
		struct Multi
		{
			int compute(int x) { return x * 2; }
			int compute(int x, int y) { return x + y; }
		};

		v8pp::class_<Multi> multi_class(isolate);
		multi_class.ctor().function(
			"compute", v8pp::overload<int (Multi::*)(int)>(&Multi::compute), v8pp::overload<int (Multi::*)(int, int)>(&Multi::compute));
		context.class_("Multi", multi_class);

		check_eq("overload: selector 1 arg", run_script<int>(context, "var m = new Multi(); m.compute(5)"), 10);
		check_eq("overload: selector 2 args", run_script<int>(context, "m.compute(3, 4)"), 7);
	}
	context.function("optional_default_overload",
		v8pp::with_defaults([](std::optional<int> value) { return value.value_or(-1); }, v8pp::defaults(std::optional<int>{ 42 })),
		[]() { return -2; });
	check_eq("overload optional default does not underflow", run_script<int>(context, "optional_default_overload()"), 42);
	check_eq("overload optional default accepts value", run_script<int>(context, "optional_default_overload(7)"), 7);

	context.function("stateful_overload", [count = 0](int) mutable { return ++count; }, []() { return -1; });
	check_eq("overload retains callable state", run_script<int>(context, "stateful_overload(1); stateful_overload(1)"), 2);
	context.function("stateful_default_overload", v8pp::with_defaults([count = 0](int) mutable { return ++count; }, v8pp::defaults(0)),
		[](int, int) { return -1; });
	check_eq(
		"default overload retains callable state", run_script<int>(context, "stateful_default_overload(); stateful_default_overload()"), 2);

	int fallback_calls = 0;
	context.function(
		"throwing_overload",
		[](int value)
		{
			if (value == 1)
			{
				throw std::runtime_error("selected body failure");
			}
			if (value == 2)
			{
				throw value;
			}
			return value;
		},
		[&fallback_calls](double)
		{
			++fallback_calls;
			return -1;
		});
	check_eq("overload propagates selected body failure",
		run_script<std::string>(context, "try { throwing_overload(1); 'missing'; } catch (e) { e.message; }"), "selected body failure");
	check("overload translates non-standard exceptions",
		run_script<bool>(context, "try { throwing_overload(2); false; } catch (e) { e instanceof Error; }"));
	check_eq("overload never falls back after body failure", fallback_calls, 0);

	context.function(
		"container_overload", [](std::vector<int> const& value) { return static_cast<int>(value.size()); },
		[](std::vector<std::string> const& value) { return static_cast<int>(value.size()) + 10; });
	check_eq("overload falls back on conversion mismatch", run_script<int>(context, "container_overload(['a', 'b'])"), 12);

	context.function(
		"throwing_conversion_overload", [](std::string const&) { return 1; },
		[&fallback_calls](v8::Local<v8::Value>)
		{
			++fallback_calls;
			return 2;
		});
	check("overload preserves conversion exception identity", run_script<bool>(context, R"(
		(() => { const original = {}; try {
			throwing_conversion_overload({ toString() { throw original; } });
		} catch (e) { return e === original; } return false; })()
	)"));
	check_eq("JavaScript conversion exception prevents fallback", fallback_calls, 0);

	struct Option
	{
	};
	v8pp::class_<Option> option_class(isolate);
	option_class.ctor([](option_argument) { return new Option; },
		[&fallback_calls](v8::Local<v8::Value>)
		{
			++fallback_calls;
			return new Option;
		});
	context.class_("Option", option_class);
	context.function(
		"readOption", [](option_argument) { return 1; },
		[&fallback_calls](v8::Local<v8::Value>)
		{
			++fallback_calls;
			return 2;
		});
	check("throwing overload probes preserve the original error", run_script<bool>(context, R"(
		(() => {
			const original = {};
			const input = new Proxy({}, { has() { throw original; } });
			return [() => readOption(input), () => new Option(input)].every(invoke => {
				try { invoke(); } catch (error) { return error === original; }
				return false;
			});
		})()
	)"));
	check_eq("throwing overload probes never invoke fallback bodies", fallback_calls, 0);

	auto capture = std::make_shared<int>(23);
	std::weak_ptr<int> weak = capture;
	context.function("retainedOverload", [capture](int add) { return *capture + add; }, [](std::string value) { return value; });
	capture.reset();
	check_eq("overload alias works before reset", run_script<int>(context, "var saved = retainedOverload; saved(2)"), 25);
	v8pp::cleanup(isolate);
	check("overload payload releases despite retained alias", weak.expired());
	check("retained overload rejects after reset", run_script<bool>(context, R"(
		try { saved(2); false; } catch (e) { e.message.includes("retired"); }
	)"));
}
