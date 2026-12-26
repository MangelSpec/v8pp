#include "v8pp/function.hpp"
#include "v8pp/class.hpp"
#include "v8pp/context.hpp"
#include "v8pp/module.hpp"

#include "test.hpp"

#ifdef V8PP_TEST_CONSOLE_PLUGIN
#include <filesystem>
#ifdef _WIN32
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
#endif

static int f(int const& x)
{
	return x;
}
static std::string g(char const* s)
{
	return s ? s : "";
}
static int h(v8::Isolate*, int x, int y)
{
	return x + y;
}

struct X
{
	int operator()(int x) const { return -x; }
};

namespace {

struct native_value
{
	int value = 7;
	int read() const noexcept { return value; }
	void write(int next) noexcept { value = next; }
};

void test_named_callables()
{
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto const base = std::make_shared<int>(40);
	auto add = [base](int value) noexcept
	{
		return base ? *base + value : -1;
	};
	auto const twice = [](int value) noexcept
	{
		return value * 2;
	};
	context.function("add", add).function("twice", twice, v8pp::defaults(21));
	check_eq("registering a function preserves the caller's capture", add(2), 42);

	v8pp::module functions(isolate);
	functions.function("add", add, v8pp::defaults(2)).function("twice", twice);
	context.module("functions", functions);
	check_eq("registering a defaulted function preserves the caller's capture", add(3), 43);
	check("named functions work across registrations", run_script<bool>(context, R"(
		add(2) === 42 && twice() === 42 && functions.add() === 42 && functions.twice(3) === 6
	)"));

	std::weak_ptr<int> getter_capture;
	{
		auto const offset = std::make_shared<int>(2);
		getter_capture = offset;
		auto get = [offset](native_value const& item) noexcept
		{
			return offset ? item.value + *offset : -1;
		};
		auto const set = [](native_value& item, int value) noexcept
		{
			item.write(value);
		};
		auto const read = &native_value::read;
		v8pp::class_<native_value> binding(isolate);
		binding.ctor<>().property("adjusted", get, set).const_property("initial", get).function("read", read).function("add", add);
		context.class_("Named", binding);
		check_eq("registering a property preserves the caller's capture", get(native_value{}), 9);
	}
	check("the registered getter retains the capture", !getter_capture.expired());
	check("named accessors and methods dispatch on the bound instance", run_script<bool>(context, R"(
		const item = new Named();
		item.adjusted = 40;
		item.read() === 40 && item.adjusted === 42 && item.initial === 9 && item.add(2) === 42
	)"));
	v8pp::class_<native_value>::destroy(isolate);
	check("retiring the class releases the getter while the JS instance is live", getter_capture.expired());
}

void test_returned_argument_lifetimes()
{
	struct text_methods
	{
		std::string_view tail(std::string_view text) const noexcept { return text.substr(1); }
		std::string_view const& echo(std::string_view const& text) const noexcept
		{
			// Exercise a reference to the view itself, including the implicit conversion.
			return text; // NOLINT(bugprone-return-const-ref-from-parameter)
		}
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto tail = [](std::string_view text) noexcept
	{
		return text.substr(1);
	};
	auto integer = [](int value) noexcept
	{
		return value;
	};
	auto const default_text = std::string(4096, 'z');
	context.function("tail", tail);
	context.function("tailDefault", tail, v8pp::defaults(default_text));
	context.function("tailOverload", integer, tail);
	context.function("tailDefaultOverload", integer, v8pp::with_defaults(tail, v8pp::defaults(default_text)));
	context.function("echoPointer", [](char const* text) { return text; });
	context.function("echoPointerReference",
		[](char const* const& text) -> char const* const&
		{
			// The argument's pointer object must also survive until the result is consumed.
			return text; // NOLINT(bugprone-return-const-ref-from-parameter)
		});
	context.function("echoReference",
		[](std::string const& text) -> std::string const&
		{
			// The binding must keep its converted argument alive through return conversion.
			return text; // NOLINT(bugprone-return-const-ref-from-parameter)
		});
	context.function("tailWithIsolate", [](v8::Isolate*, std::string_view text) { return text.substr(1); });

	v8pp::class_<text_methods> binding(isolate);
	binding.ctor<>()
		.function("echo", &text_methods::echo)
		.function("tail", &text_methods::tail)
		.function("tailDefault", &text_methods::tail, v8pp::defaults(default_text))
		.function("tailOverload", integer, &text_methods::tail)
		.function("tailDefaultOverload", integer, v8pp::with_defaults(&text_methods::tail, v8pp::defaults(default_text)));
	context.class_("Text", binding);

	// Exercise both inline and allocated string storage through the actual JS boundary.
	check("returned views, pointers and references retain their converted arguments", run_script<bool>(context, R"(
		(() => {
			const receiver = new Text();
			return ['abc', 'z'.repeat(4096)].every(text => {
				const expected = text.slice(1);
				return tail(text) === expected && tailDefault(text) === expected &&
					tailOverload(text) === expected && tailDefaultOverload(text) === expected &&
					echoPointer(text) === text && echoReference(text) === text &&
					echoPointerReference(text) === text && receiver.echo(text) === text &&
					tailWithIsolate(text) === expected &&
					receiver.tail(text) === expected && receiver.tailDefault(text) === expected &&
					receiver.tailOverload(text) === expected && receiver.tailDefaultOverload(text) === expected;
			});
		})()
	)"));
	check("returned views retain omitted and explicitly undefined defaults", run_script<bool>(context, R"(
		(() => {
			const receiver = new Text();
			const expected = 'z'.repeat(4095);
			return [
				() => tailDefault(), () => tailDefault(undefined),
				() => tailDefaultOverload(), () => tailDefaultOverload(undefined),
				() => receiver.tailDefault(), () => receiver.tailDefault(undefined),
				() => receiver.tailDefaultOverload(), () => receiver.tailDefaultOverload(undefined)
			].every(invoke => invoke() === expected);
		})()
	)"));
}

void test_argument_copy_exceptions()
{
	struct copy_state
	{
		v8::Isolate* isolate;
		v8::Local<v8::Value> exception;
		int copies = 0;
		int calls = 0;
	};
	struct copied_argument
	{
		copy_state* state;
		explicit copied_argument(copy_state& value) : state(&value) {}
		copied_argument(copied_argument const& other) : state(other.state)
		{
			++state->copies;
			state->isolate->ThrowException(state->exception);
			throw std::runtime_error("argument copy failed");
		}
		int get() const { return 0; }
		void set(copied_argument) { ++state->calls; }
	};

	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	copy_state state{ isolate, v8::Object::New(isolate) };
	copied_argument input(state);
	v8pp::class_<copied_argument> binding(isolate);
	binding.property("value", &copied_argument::get, &copied_argument::set);
	context.value("input", binding.reference_external(isolate, &input));
	context.value("original", state.exception);
	context.function("consume", [&state](copied_argument) { ++state.calls; });

	check("native argument copy failures preserve the original JavaScript exception", run_script<bool>(context, R"(
		(() => {
			let caught = 0;
			try { consume(input); } catch (e) { if (e === original) ++caught; }
			try { input.value = input; } catch (e) { if (e === original) ++caught; }
			return caught === 2;
		})()
	)"));
	check_eq("function and setter each attempt the native argument copy", state.copies, 2);
	check_eq("native unwinding skips the function and setter bodies", state.calls, 0);
}

void test_retirement_during_conversion()
{
	int calls = 0;
	std::string text = "original";
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto set = [&calls](std::string const&)
	{
		++calls;
	};
	for (auto const* expression : { "ordinary(input)", "defaulted(input)", "overloaded(input)", "variables.text = input" })
	{
		context.function("retire", [isolate] { v8pp::cleanup(isolate); });
		context.function("ordinary", set);
		context.function("defaulted", set, v8pp::defaults("default"));
		context.function("overloaded", set, [](int) {});
		v8pp::module variables(isolate);
		variables.var("text", text);
		context.module("variables", variables);
		auto const script = std::string(R"(
			(() => {
				const input = { toString() { retire(); return "changed"; } };
				try { )") +
			expression + R"(; } catch (e) { return e.message.includes("retired"); }
				return false;
			})()
		)";
		check(expression, run_script<bool>(context, script));
		check_eq("conversion cannot enter a retired callback", calls, 0);
		check_eq("conversion cannot write to a retired module variable", text, "original");
	}
}

void test_nonstandard_exceptions()
{
	struct native_error
	{
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	context.function("fail", [] { throw native_error{}; });
	context.function("failWithOriginal",
		[](v8::Isolate* current, v8::Local<v8::Value> original)
		{
			current->ThrowException(original);
			throw native_error{};
		});
	v8pp::class_<native_value> binding(isolate);
	binding.ctor<>()
		.var("value", &native_value::value)
		.property("broken",
			[](native_value const& item)
			{
				if (item.value == 7)
				{
					throw native_error{};
				}
				return item.value;
			});
	context.class_("Value", binding);
	check("non-standard native exceptions become catchable JavaScript errors", run_script<bool>(context, R"(
		[() => fail(), () => new Value().broken].every(invoke => {
			try { invoke(); } catch (e) { return e instanceof Error; }
			return false;
		})
	)"));
	check("a native exception preserves the original JavaScript error", run_script<bool>(context, R"(
		const original = {};
		try { failWithOriginal(original); false; } catch (e) { e === original; }
	)"));
	check_eq("a getter can recover after a native exception",
		run_script<int>(context, "const item = new Value(); try { item.broken; } catch {} item.value = 42; item.broken"), 42);
}

void test_retained_bindings()
{
	auto main = make_test_context();
	auto* isolate = main.isolate();
	v8::HandleScope scope(isolate);
	v8pp::context auxiliary(isolate, nullptr, false, false);

	auto capture = std::make_shared<int>(28);
	std::weak_ptr<int> captured = capture;
	main.function("withCapture", [capture](int add) { return *capture + add; }, v8pp::defaults(1));
	main.function("withPointer", &f);
	v8pp::class_<native_value> binding(isolate);
	binding.ctor<>().function("read", &native_value::read).property("value", &native_value::read, &native_value::write);
	main.class_("Original", binding);
#if V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)
	main.value("accessorDescriptors", v8::True(isolate));
#else
	main.value("accessorDescriptors", v8::False(isolate));
#endif
	capture.reset();

	auto saved = main.run_script(R"(
		(() => {
			const instance = new Original();
			const descriptor = accessorDescriptors ? Object.getOwnPropertyDescriptor(Original.prototype, "value") : {};
			if (accessorDescriptors && (typeof descriptor.get !== "function" || typeof descriptor.set !== "function"))
				throw new Error("missing accessors");
			return { instance, Constructor: Original, getter: descriptor.get,
				setter: descriptor.set, method: instance.read, withCapture, withPointer, plain: 45 };
		})()
	)");
	check("original callables are reachable", !saved.IsEmpty() && saved->IsObject());
	{
		v8::Context::Scope entered(auxiliary.impl());
		auxiliary.value("saved", saved);
		check_eq("retained function works before reset", run_script<int>(auxiliary, "saved.withCapture()"), 29);
		check_eq("retained getter works before reset",
			run_script<int>(auxiliary, "saved.getter ? saved.getter.call(saved.instance) : saved.instance.value"), 7);
	}

#if V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)
	v8pp::class_<native_value>::destroy(isolate);
	v8pp::class_<native_value> rebound(isolate);
	rebound.ctor<>().property("value", &native_value::read, &native_value::write);
	main.class_("Rebound", rebound);
	auto rebound_object = main.run_script("new Rebound()");
	{
		v8::Context::Scope entered(auxiliary.impl());
		auxiliary.value("rebound", rebound_object);
		check("old class getter rejects a genuine receiver after class-only rebind", run_script<bool>(auxiliary, R"(
				try { saved.getter.call(rebound); false; }
				catch (e) { e.message.includes("retired") && rebound.value === 7; }
			)"));
		check_eq("unrelated callback survives class-only rebind", run_script<int>(auxiliary, "saved.withCapture()"), 29);
	}
#endif

	for (int generation = 1; generation <= 2; ++generation)
	{
		v8pp::cleanup(isolate);
		check("retired function releases capture while JS retains it", captured.expired());
		v8pp::class_<native_value> next_binding(isolate);
		next_binding.ctor<>().property("value", &native_value::read, &native_value::write);
		main.class_("Fresh", next_binding);
		main.function("freshFunction", [generation] { return generation; });
		auto fresh = main.run_script("new Fresh()");
		check("fresh receiver is registered", !fresh.IsEmpty() && fresh->IsObject());
		check_eq("new generation has working functions", run_script<int>(main, "freshFunction()"), generation);

		v8::Context::Scope entered(auxiliary.impl());
		auxiliary.value("fresh", fresh);
		check("callback and constructor aliases reject after reset", run_script<bool>(auxiliary, R"(
			[
				() => saved.withCapture(),
				() => saved.withPointer(3),
				() => new saved.Constructor(),
				saved.getter && (() => saved.getter.call(fresh)),
				saved.setter && (() => saved.setter.call(fresh, 99)),
				() => saved.method.call(fresh),
			].filter(Boolean).every(invoke => {
				try { invoke(); } catch (e) { return e.message.includes("retired"); }
				return false;
			})
		)"));
		check_eq("plain auxiliary data survives main reset", run_script<int>(auxiliary, "saved.plain"), 45);
		check_eq("retired setters do not change a fresh receiver", run_script<int>(auxiliary, "fresh.value"), 7);
	}
}

void test_reentrant_callback()
{
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto scalar = std::make_shared<int>(19);
	std::weak_ptr<int> weak = scalar;
	context.function("finishScalar",
		[scalar, isolate]
		{
			v8pp::cleanup(isolate);
			return *scalar;
		});
	scalar.reset();

	check_eq("in-flight callable keeps its capture across reset", run_script<int>(context, "finishScalar()"), 19);
	check("in-flight capture releases after return", weak.expired());

	auto object = std::make_shared<native_value>();
	v8pp::shared_class<native_value> binding(isolate);
	binding.property("value", &native_value::read);
	context.value("old", v8pp::shared_class<native_value>::reference_external(isolate, object));
	context.function("finishWrapped",
		[object, &context, isolate]
		{
			v8pp::cleanup(isolate);
			v8pp::shared_class<native_value> replacement(isolate);
			replacement.property("value", &native_value::read);
			context.value("fresh", v8pp::shared_class<native_value>::reference_external(isolate, object));
			return object;
		});

	check("retired in-flight callable cannot return a new generation wrapper", run_script<bool>(context, R"(
		(() => {
			try { finishWrapped(); } catch (e) {
				return e.message.includes("retired") && fresh.value === 7;
			}
			return false;
		})()
	)"));
}

void test_retained_iterator()
{
	struct sequence
	{
		std::vector<int> values;
		auto begin() const { return values.begin(); }
		auto end() const { return values.end(); }
	};
	sequence first{ { 4, 5 } };
	sequence second{ { 6 } };
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<sequence> binding(isolate);
	binding.iterable(&sequence::begin, &sequence::end);
	context.value("first", v8pp::class_<sequence>::reference_external(isolate, &first));
	context.value("second", v8pp::class_<sequence>::reference_external(isolate, &second));

	check_eq("extracted iterator next initially uses the original registration", run_script<int>(context, R"(
		var delegate = Object.create(first);
		var next = delegate[Symbol.iterator]().next;
		next().value
	)"),
		4);
	v8pp::class_<sequence>::unreference_external(isolate, &first);
	context.value("freshFirst", v8pp::class_<sequence>::reference_external(isolate, &first));
	check("retired iterator stays retired across delegate retargeting and native address reuse", run_script<bool>(context, R"(
			Object.setPrototypeOf(delegate, second);
			try { next(); false; } catch (e) { e.message.includes("retired"); }
		)"));
	check_eq("a fresh iterator works after original registration retirement",
		run_script<int>(context, "freshFirst[Symbol.iterator]().next().value"), 4);
}

void test_borrowed_lifetime_handoff()
{
	auto allocator = std::unique_ptr<v8::ArrayBuffer::Allocator>(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
	auto* isolate = v8pp::context::create_isolate(allocator.get());
	auto image = std::make_shared<int>(1);
	std::weak_ptr<int> weak_image = image;
	std::vector<std::shared_ptr<void>> resources;
	{
		v8::Isolate::Scope entered(isolate);
		v8::HandleScope scope(isolate);
		v8::Context::Scope host(v8::Context::New(isolate));
		{
			v8pp::context borrower(isolate);
			v8pp::detail::external_data::retain_resource(isolate, std::move(image));
		}
		check("last borrowed context keeps the plugin resource rooted", !weak_image.expired());
		resources = v8pp::dispose_bindings(isolate);
		check_eq("borrowed host receives the retained plugin resource", resources.size(), size_t{ 1 });
		check("final binding cleanup leaves the resource live", !weak_image.expired());
	}
	isolate->Dispose();
	check("borrowed host retains plugin resource through physical disposal", !weak_image.expired());
	resources.clear();
	check("borrowed host releases the resource after physical disposal", weak_image.expired());
}

void test_throwing_overloaded_factory()
{
	struct constructed
	{
		int& destructions;
		explicit constructed(int& count) : destructions(count) {}
		constructed(constructed const&) = delete;
		constructed& operator=(constructed const&) = delete;
		~constructed() { ++destructions; }
	};
	int destructions = 0;
	int fallback_calls = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<constructed> binding(isolate);
	binding.ctor(
		[&](v8::Isolate* current, v8::Local<v8::Value> error)
		{
			current->ThrowException(error);
			return new constructed{ destructions };
		},
		[&]()
		{
			++fallback_calls;
			return new constructed{ destructions };
		});
	context.class_("ThrowingFactory", binding);
	check("overloaded factory preserves the original JS exception", run_script<bool>(context, R"(
		const original = {};
		try { new ThrowingFactory(original); false; } catch (e) { e === original; }
	)"));
	check_eq("raw result from throwing overloaded factory is destroyed once", destructions, 1);
	check_eq("throwing overloaded factory does not fall back", fallback_calls, 0);
}

#ifdef V8PP_TEST_CONSOLE_PLUGIN

#if defined(_WIN32) || defined(RTLD_NOLOAD)
bool console_image_loaded(std::filesystem::path const& plugin)
{
#ifdef _WIN32
	return GetModuleHandleW(plugin.c_str()) != nullptr;
#else
	auto* handle = dlopen(plugin.c_str(), RTLD_NOW | RTLD_NOLOAD);
	if (handle)
	{
		dlclose(handle);
	}
	return handle != nullptr;
#endif
}
#endif

void test_retained_plugin_callback()
{
	auto const plugin = std::filesystem::path(V8PP_TEST_CONSOLE_PLUGIN).make_preferred();
#if defined(_WIN32) || defined(RTLD_NOLOAD)
	check("console plugin is initially unloaded", !console_image_loaded(plugin));
#endif
	{
		auto owner = make_test_context();
		auto* isolate = owner.isolate();
		v8::HandleScope scope(isolate);
		v8pp::context auxiliary(isolate, nullptr, false, false);
		{
			v8pp::context loader(isolate, nullptr, true, false);
			loader.set_lib_path(plugin.parent_path().string());
			v8::Local<v8::Value> saved;
			{
				v8::Context::Scope entered(loader.impl());
				saved = loader.run_script("require('console').log");
				check("console plugin exports a callable", !saved.IsEmpty() && saved->IsFunction());
			}
			v8pp::context moved(std::move(loader));
			{
				v8::Context::Scope entered(moved.impl());
				auto const cached = moved.run_script("require('console').log");
				check("moving the loader preserves cached plugin exports", !cached.IsEmpty() && cached->StrictEquals(saved));
			}
			{
				v8::Context::Scope entered(auxiliary.impl());
				auxiliary.value("savedPlugin", saved);
			}
		}
#if defined(_WIN32) || defined(RTLD_NOLOAD)
		check("plugin image is rooted past loading context departure", console_image_loaded(plugin));
#endif
		{
			v8::Context::Scope entered(auxiliary.impl());
			check("retained console plugin still invokes", run_script<bool>(auxiliary, "savedPlugin() === undefined"));
		}
		v8pp::cleanup(isolate);
#if defined(_WIN32) || defined(RTLD_NOLOAD)
		check("plugin image remains loaded while a retired trampoline is callable", console_image_loaded(plugin));
#endif
		{
			v8::Context::Scope entered(auxiliary.impl());
			check("retired console plugin call makes a JS exception", run_script<bool>(auxiliary, R"(
				try { savedPlugin(); false; } catch (e) { e.message.includes("retired"); }
			)"));
		}
	}
#if defined(_WIN32) || defined(RTLD_NOLOAD)
	check("console plugin unloads after isolate disposal", !console_image_loaded(plugin));
#endif
}

#endif // V8PP_TEST_CONSOLE_PLUGIN

} // namespace

void test_function()
{
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	context.function("f", f);
	check_eq("f", run_script<int>(context, "f(1)"), 1);

	context.function("g", &g);
	check_eq("g", run_script<std::string>(context, "g('abc')"), "abc");

	context.function("h", h);
	check_eq("h", run_script<int>(context, "h(1, 2)"), 3);

	int x = 1, y = 2;
	struct moveonly
	{
		double v = 3;
		moveonly() = default;
		moveonly(moveonly const&) = delete;
		moveonly& operator=(moveonly const&) = delete;
		moveonly(moveonly&&) = default;
		moveonly& operator=(moveonly&&) = default;
		~moveonly() = default;
	};
	moveonly z;
	context.function("lambda", [x, y, z = std::move(z)](int a) { return a + x + y + z.v; });
	check_eq("lambda", run_script<int>(context, "lambda(3)"), 9);

	auto lambda2 = []()
	{
		return 99;
	};

	context.function("lambda2", lambda2);
	check_eq("lambda2", run_script<int>(context, "lambda2()"), 99);

	X xfun;
	context.function("xfun", xfun);
	check_eq("xfun", run_script<int>(context, "xfun(5)"), -5);

	std::function<int(int)> fun = f;
	context.function("fun", fun);
	check_eq("fun", run_script<int>(context, "fun(42)"), 42);
	check("function preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { g({ toString() { throw original; } }); }
		catch (e) { return e === original; } return false; })()
	)"));
	context.function("default_exception", [](std::string value) { return value; }, v8pp::defaults("default"));
	check("function with defaults preserves original exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { default_exception({ toString() { throw original; } }); }
		catch (e) { return e === original; } return false; })()
	)"));

	int module_value = 7;
	std::string module_string;
	v8pp::module variables(isolate);
	variables.var("value", module_value)
		.var("text", module_string)
		.property(
			"throwing",
			[&module_value]
			{
				if (module_value == 7)
				{
					throw std::runtime_error("getter failed");
				}
				return module_value;
			},
			[&module_value](int value)
			{
				if (value == 1)
				{
					throw std::runtime_error("setter failed");
				}
				module_value = value;
			});
	context.module("variables", variables);
	check("module variable conversion failures are JavaScript exceptions",
		run_script<bool>(context, "try { variables.value = 'invalid'; false; } catch (e) { e instanceof Error; }"));
	check_eq("failed variable conversion preserves value", module_value, 7);
	check_eq("property getter failure propagates in sloppy mode",
		run_script<std::string>(context, "try { variables.throwing; 'missing'; } catch (e) { e.message; }"), "getter failed");
	check_eq("property setter failure propagates in sloppy mode",
		run_script<std::string>(context, "try { variables.throwing = 1; 'missing'; } catch (e) { e.message; }"), "setter failed");
	check_eq("module property recovers after exceptions", run_script<int>(context, "variables.throwing = 42; variables.throwing"), 42);
	check("module variable preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { variables.text = { toString() { throw original; } }; }
		catch (e) { return e === original; } return false; })()
	)"));

	test_named_callables();
	test_returned_argument_lifetimes();
	test_argument_copy_exceptions();
	test_retirement_during_conversion();
	test_nonstandard_exceptions();
	test_retained_bindings();
	test_reentrant_callback();
	test_retained_iterator();
	test_borrowed_lifetime_handoff();
	test_throwing_overloaded_factory();
#ifdef V8PP_TEST_CONSOLE_PLUGIN
	test_retained_plugin_callback();
#endif
}
