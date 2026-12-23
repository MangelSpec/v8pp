#include "v8pp/class.hpp"
#include "v8pp/module.hpp"

#include "test.hpp"

namespace {

struct Widget
{
	int value = 42;
};

struct NumericValue
{
	double val;
	explicit NumericValue(double v) : val(v) {}
	double to_number(std::string_view) const { return val; }
};

struct Tag
{
	std::string name;
	explicit Tag(std::string n) : name(std::move(n)) {}
};

struct NumberList
{
	std::vector<int> numbers;

	auto begin() const { return numbers.begin(); }
	auto end() const { return numbers.end(); }
};

struct WordList
{
	std::vector<std::string> words;

	auto begin() const { return words.begin(); }
	auto end() const { return words.end(); }
};

struct TrackedList
{
	static int instances;
	std::vector<int> numbers{ 11, 22 };
	TrackedList() { ++instances; }
	TrackedList(TrackedList const&) = delete;
	TrackedList& operator=(TrackedList const&) = delete;
	~TrackedList() { --instances; }
	auto begin() const { return numbers.begin(); }
	auto end() const { return numbers.end(); }
};

int TrackedList::instances = 0;

template<typename Traits>
void test_iterator_retirement()
{
	using Binding = v8pp::class_<TrackedList, Traits>;
	int end_calls = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate);
	auto list = Traits::template create<TrackedList>();
	binding.iterable(
		[isolate, list](TrackedList const& item)
		{
			Binding::destroy_object(isolate, list);
			return item.begin();
		},
		[&end_calls](TrackedList const& item)
		{
			++end_calls;
			return item.end();
		});
	context.value("list", Binding::import_external(isolate, list));
	check("iterator rejects a container retired by begin", run_script<bool>(context, R"(
		(() => { try { list[Symbol.iterator](); } catch (e) { return e instanceof Error; } return false; })()
	)"));
	check_eq("end never receives a retired container", end_calls, 0);
}

template<typename Traits>
void test_iterator_retirement_on_read()
{
	using Binding = v8pp::class_<TrackedList, Traits>;
	struct Cursor
	{
		v8::Isolate* isolate;
		typename Binding::object_pointer_type list;
		bool& advanced;
		bool operator==(int) const { return advanced; }
		int operator*() const
		{
			Binding::destroy_object(isolate, list);
			return 42;
		}
		void operator++() { advanced = true; }
	};
	bool advanced = false;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate);
	auto list = Traits::template create<TrackedList>();
	binding.iterable(
		[isolate, list, &advanced](TrackedList const&) { return Cursor{ isolate, list, advanced }; }, [](TrackedList const&) { return 0; });
	context.value("list", Binding::import_external(isolate, list));
	check("iterator rejects retirement during dereference", run_script<bool>(context, R"(
		(() => {
			const iter = list[Symbol.iterator]();
			try { iter.next(); } catch (e) { return e instanceof Error; }
			return false;
		})()
	)"));
	check("retired iterator never advances", !advanced);
}

void test_recursive_iterator()
{
	struct Cursor
	{
		v8pp::context& context;
		int position = 0;
		bool first = true;
		bool operator==(int end) const { return position == end; }
		int operator*()
		{
			if (std::exchange(first, false))
			{
				check("recursive next is rejected", run_script<bool>(context, R"(
					(() => { try { iter.next(); } catch (error) { return error instanceof Error; } return false; })()
				)"));
				throw std::runtime_error("interrupted read");
			}
			return position;
		}
		void operator++() { ++position; }
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<TrackedList> binding(isolate);
	binding.ctor<>().iterable([&context](TrackedList const&) { return Cursor{ context }; }, [](TrackedList const&) { return 1; });
	context.class_("TrackedList", binding);
	check("a failed read leaves the same item available for a later next", run_script<bool>(context, R"(
		var iter = new TrackedList()[Symbol.iterator]();
		try { iter.next(); false; } catch (error) {
			error.message === "interrupted read" && iter.next().value === 0 && iter.next().done;
		}
	)"));
}

template<typename Traits>
void test_iterator_lifetime()
{
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8pp::class_<TrackedList, Traits> binding(isolate);
	binding.template ctor<>().iterable(&TrackedList::begin, &TrackedList::end);
	context.class_("TrackedList", binding);
	{
		v8::HandleScope inner_scope(isolate);
		context.run_script("globalThis.savedNext = new TrackedList()[Symbol.iterator]().next;");
	}
	auto collect = [isolate]
	{
		isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
		isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
		v8pp::drain_native_destructions(isolate);
	};
	collect();
	check_eq("extracted next keeps its native container alive", TrackedList::instances, 1);
	check_eq("extracted next survives iterator collection", run_script<int>(context, "savedNext().value"), 11);
	{
		v8::HandleScope inner_scope(isolate);
		context.run_script("savedNext = null;");
	}
	collect();
	check_eq("discarded next releases its native container", TrackedList::instances, 0);
	{
		v8::HandleScope inner_scope(isolate);
		context.run_script("(() => { let list = new TrackedList(); list.iterator = list[Symbol.iterator](); })();");
	}
	collect();
	check_eq("unreachable container-iterator cycle is collectable", TrackedList::instances, 0);
}

} // namespace

void test_symbol()
{
	test_iterator_retirement<v8pp::raw_ptr_traits>();
	test_iterator_retirement<v8pp::shared_ptr_traits>();
	test_iterator_retirement_on_read<v8pp::raw_ptr_traits>();
	test_iterator_retirement_on_read<v8pp::shared_ptr_traits>();
	test_recursive_iterator();
	test_iterator_lifetime<v8pp::raw_ptr_traits>();
	test_iterator_lifetime<v8pp::shared_ptr_traits>();

	// Test to_string_tag
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<Widget> widget_class(isolate);
		widget_class.ctor<>().var("value", &Widget::value).to_string_tag("Widget");

		context.class_("Widget", widget_class);

		check_eq("to_string_tag", run_script<std::string>(context, "let w = new Widget(); Object.prototype.toString.call(w)"),
			"[object Widget]");
	}

	// Test to_primitive with member function
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<NumericValue> nv_class(isolate);
		nv_class.ctor<double>().to_primitive(&NumericValue::to_number);

		context.class_("NumericValue", nv_class);

		check_eq("to_primitive +", run_script<double>(context, "let nv = new NumericValue(10); nv + 5"), 15.0);

		check_eq("to_primitive *", run_script<double>(context, "nv * 3"), 30.0);
	}

	// Test to_primitive with lambda
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<Tag> tag_class(isolate);
		tag_class.ctor<std::string>()
			.var("name", &Tag::name)
			.to_primitive([](Tag const& t, std::string_view) -> std::string { return t.name; });

		context.class_("Tag", tag_class);

		check_eq("to_primitive string concat", run_script<std::string>(context, "let t = new Tag('hello'); '' + t"), "hello");
	}

	{
		v8pp::context context;
		auto* isolate = context.isolate();
		v8::HandleScope scope(isolate);
		v8pp::class_<Widget> binding(isolate);
		binding.ctor<>().to_primitive(
			[](Widget const&, std::string_view const& hint) -> std::string_view const&
			{
				// Return a reference to the hint object itself to exercise its lifetime.
				return hint; // NOLINT(bugprone-return-const-ref-from-parameter)
			});
		context.class_("Hint", binding);
		check_eq("to_primitive keeps the returned hint alive", run_script<std::string>(context, "String(new Hint())"), "string");
	}

	// Test iterable with int vector (member begin/end)
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<NumberList> nl_class(isolate);
		nl_class.ctor<>().iterable(&NumberList::begin, &NumberList::end);

		context.class_("NumberList", nl_class);

		auto* nl = new NumberList{ { 1, 2, 3, 4, 5 } };
		auto nl_obj = v8pp::class_<NumberList>::import_external(isolate, nl);
		v8pp::set_option(isolate, context.isolate()->GetCurrentContext()->Global(), "nl", nl_obj);

		check_eq("for...of sum", run_script<int>(context, "let sum = 0; for (const n of nl) sum += n; sum"), 15);

		check_eq("spread to array", run_script<std::string>(context, "JSON.stringify([...nl])"), "[1,2,3,4,5]");

		check_eq("Array.from", run_script<int>(context, "Array.from(nl).length"), 5);
	}

	// Test iterable with string vector
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<WordList> wl_class(isolate);
		wl_class.ctor<>().iterable(&WordList::begin, &WordList::end);

		context.class_("WordList", wl_class);

		auto* wl = new WordList{ { "hello", "world" } };
		auto wl_obj = v8pp::class_<WordList>::import_external(isolate, wl);
		v8pp::set_option(isolate, context.isolate()->GetCurrentContext()->Global(), "wl", wl_obj);

		check_eq("string iterable", run_script<std::string>(context, "let parts = []; for (const w of wl) parts.push(w); parts.join(' ')"),
			"hello world");
	}

	// Test iterable with empty container
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<NumberList> nl_class(isolate);
		nl_class.ctor<>().iterable(&NumberList::begin, &NumberList::end);

		context.class_("NumberList", nl_class);

		auto* nl = new NumberList{ {} };
		auto nl_obj = v8pp::class_<NumberList>::import_external(isolate, nl);
		v8pp::set_option(isolate, context.isolate()->GetCurrentContext()->Global(), "empty_nl", nl_obj);

		check_eq("empty iterable", run_script<int>(context, "let count = 0; for (const n of empty_nl) count++; count"), 0);
	}

	// Test iterable with lambda begin/end
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<NumberList> nl_class(isolate);
		nl_class.ctor<>().iterable(
			[](NumberList const& nl) { return nl.numbers.begin(); }, [](NumberList const& nl) { return nl.numbers.end(); });

		context.class_("NumberList", nl_class);

		auto* nl = new NumberList{ { 10, 20, 30 } };
		auto nl_obj = v8pp::class_<NumberList>::import_external(isolate, nl);
		v8pp::set_option(isolate, context.isolate()->GetCurrentContext()->Global(), "nl2", nl_obj);

		check_eq("lambda iterable", run_script<int>(context, "let s = 0; for (const n of nl2) s += n; s"), 60);
	}

	// Test combined: to_string_tag + iterable
	{
		auto context = make_test_context();
		v8::Isolate* isolate = context.isolate();
		v8::HandleScope scope(isolate);

		v8pp::class_<NumberList> nl_class(isolate);
		nl_class.ctor<>().to_string_tag("NumberList").iterable(&NumberList::begin, &NumberList::end);

		context.class_("NumberList", nl_class);

		auto* nl = new NumberList{ { 1, 2 } };
		auto nl_obj = v8pp::class_<NumberList>::import_external(isolate, nl);
		v8pp::set_option(isolate, context.isolate()->GetCurrentContext()->Global(), "nl3", nl_obj);

		check_eq("tag + iterable tag", run_script<std::string>(context, "Object.prototype.toString.call(nl3)"), "[object NumberList]");

		check_eq("tag + iterable spread", run_script<int>(context, "[...nl3].reduce((a, b) => a + b, 0)"), 3);
	}
}
