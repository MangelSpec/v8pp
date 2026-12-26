#include "bench.hpp"
#include "v8pp/class.hpp"

#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
#include "v8pp/dispatch_diagnostics.hpp"
#endif

#include <chrono>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <ratio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

constexpr std::string_view short_label = "Tab ";
constexpr std::string_view long_label = "Show advanced option ";
constexpr int reads = 1'000'000;
constexpr int removal_stride = 17;

using clock_type = std::chrono::steady_clock;

struct scale_measurement
{
	int checksum;
	v8pp::bench::result samples{ "scaled property reads", reads, {} };
	clock_type::duration setup;
	clock_type::duration forced_gc;
	clock_type::duration wrapping{};
	std::int64_t heap_delta = 0;
	double first_pass_ns = 0;
	int native_calls = 0;
	clock_type::time_point teardown_start{};
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	v8pp::detail::dispatch_counts dispatch{};
#endif
};

struct Control
{
	explicit Control(int initial) : value(initial) {}
	int get_value() const { return value; }
	void set_value(int next) { value = next; }
	int operation() { return value; }
	int value;
};

struct LabeledControl
{
	explicit LabeledControl(int index) : label(std::string(index % 2 == 0 ? short_label : long_label) + std::to_string(index)) {}
	std::string const& get_label() const { return label; }
	void set_label(std::string const& next) { label = next; }
	std::string label;
};

struct Population
{
	struct Record
	{
		std::int32_t value;
	};
	std::map<int, Record> records;
	std::map<int, Record const*> active;
	int calls = 0;
};

struct MemberControl
{
	MemberControl(Population& population, int id) : population(population), id(id), value((id * 13 + 17) & 1023) {}

	std::int32_t read() const noexcept
	{
		++population.calls;
		return value;
	}

	std::int32_t lookup() const noexcept
	{
		++population.calls;
		auto const active = population.active.find(id);
		if (active != population.active.end())
		{
			return active->second->value;
		}
		auto const entry = population.records.find(id);
		return entry == population.records.end() ? -1 : entry->second.value;
	}

	Population& population;
	int id;
	std::int32_t value;
};

template<typename Base>
struct DerivedControl : Base
{
	using Base::Base;
};

struct ParentControl
{
	explicit ParentControl(std::shared_ptr<LabeledControl> child) : child(std::move(child)) {}
	std::shared_ptr<LabeledControl> get_child() const { return child; }
	std::shared_ptr<LabeledControl> child;
};

template<typename Base, typename Traits = v8pp::shared_ptr_traits, typename Configure>
void register_controls(v8pp::context& context, Configure configure)
{
	v8pp::class_<Base, Traits> base(context.isolate());
	base.template ctor<int>();
	configure(base);
	v8pp::class_<DerivedControl<Base>, Traits> child(context.isolate());
	child.template ctor<int>().template inherit<Base>();
	context.class_("Control", base);
	context.class_("DerivedControl", child);
}

template<typename Base, typename Traits, auto Field, auto Getter>
void register_binding(v8pp::context& context, v8pp::bench::property_case const& test)
{
	register_controls<Base, Traits>(context,
		[&test](auto& base)
		{
			if (test.binding == "var")
			{
				base.var(test.property, Field);
			}
			else if (test.binding == "snapshot")
			{
				base.const_property(test.property, Getter);
			}
			else if (test.binding == "fast")
			{
				base.property(test.property, v8pp::fast_fn<Getter>);
			}
			else
			{
				base.property(test.property, Getter);
			}
		});
}

template<typename Traits, auto Getter>
void register_member(v8pp::context& context, v8pp::bench::property_case const& test, Population& population)
{
	auto set_factory = [&population]<typename T>(v8pp::class_<T, Traits>& binding)
	{
		binding.ctor([&population](v8::FunctionCallbackInfo<v8::Value> const& args)
			{ return Traits::template create<T>(population, v8pp::from_v8<int>(args.GetIsolate(), args[0])); });
	};
	v8pp::class_<MemberControl, Traits> base(context.isolate());
	set_factory(base);
	bool const method = test.access == "method";
	auto bind = [&](auto getter)
	{
		if (method)
		{
			base.function("operation", getter);
		}
		else
		{
			base.property("operation", getter);
		}
	};
	if (test.binding == "tagged")
	{
		bind(v8pp::fast_fn<Getter>);
	}
	else if (test.binding == "ordinary")
	{
		bind(Getter);
	}
	v8pp::class_<DerivedControl<MemberControl>, Traits> child(context.isolate());
	set_factory(child);
	child.template inherit<MemberControl>();
	context.class_("Control", base);
	context.class_("DerivedControl", child);
	if (test.binding == "optimized")
	{
		if (method)
		{
			base.template fast_method<Getter>("operation");
		}
		else
		{
			base.template fast_property<Getter>("operation");
		}
	}
}

template<typename Traits>
void register_binding(v8pp::context& context, v8pp::bench::property_case const& test, Population& population)
{
	if (test.property == "lookup")
	{
		for (int id = 0; id < test.count; ++id)
		{
			auto const entry = population.records.emplace_hint(population.records.end(), id, Population::Record{ (id * 13 + 17) & 1023 });
			// Include both receiver types in the subset when the population is mixed.
			if (id % 4 < 2)
			{
				population.active.emplace_hint(population.active.end(), id, &entry->second);
			}
		}
		register_member<Traits, &MemberControl::lookup>(context, test, population);
	}
	else if (!test.access.empty())
	{
		register_member<Traits, &MemberControl::read>(context, test, population);
	}
	else if (test.property == "label")
	{
		register_binding<LabeledControl, Traits, &LabeledControl::label, &LabeledControl::get_label>(context, test);
	}
	else
	{
		register_binding<Control, Traits, &Control::value, &Control::get_value>(context, test);
	}
}

std::int64_t used_heap(v8::Isolate* isolate)
{
	v8::HeapStatistics stats;
	isolate->GetHeapStatistics(&stats);
	return static_cast<std::int64_t>(stats.used_heap_size());
}

scale_measurement measure_property_scale(v8pp::bench::property_case const& test)
{
	auto const& [count, receiver, order, property, ownership, binding, access] = test;
	bool const compare_bindings = !binding.empty();
	Population population;
	auto const setup_start = clock_type::now();
	auto context = v8pp::bench::make_context();
	auto* isolate = context.isolate();
	v8::HandleScope handles(isolate);
	bool const labels = property == "label";
	bool const returns_child = property == "child" || property == "child-label";
	bool const member_call = property == "member" || property == "fast-member";
	if (compare_bindings)
	{
		if (ownership == "raw")
		{
			register_binding<v8pp::raw_ptr_traits>(context, test, population);
		}
		else
		{
			register_binding<v8pp::shared_ptr_traits>(context, test, population);
		}
	}
	else if (labels || returns_child)
	{
		register_controls<LabeledControl>(
			context, [](auto& base) { base.property("label", &LabeledControl::get_label, &LabeledControl::set_label); });
	}
	else
	{
		register_controls<Control>(context,
			[&](auto& base)
			{
				if (property == "fast-member")
				{
					base.function("operation", v8pp::fast_fn<&Control::operation>);
				}
				else if (property == "member")
				{
					base.function("operation", &Control::operation);
				}
				else if (property == "fast-value")
				{
					base.property("value", v8pp::fast_fn<&Control::get_value>, &Control::set_value);
				}
				else
				{
					base.property("value", &Control::get_value, &Control::set_value);
				}
			});
	}
	if (returns_child)
	{
		v8pp::shared_class<ParentControl> parent(isolate);
		parent.ctor<std::shared_ptr<LabeledControl>>().property("child", &ParentControl::get_child);
		v8pp::shared_class<DerivedControl<ParentControl>> derived(isolate);
		derived.ctor<std::shared_ptr<LabeledControl>>().inherit<ParentControl>();
		context.class_("Parent", parent);
		context.class_("DerivedParent", derived);
	}
	context.value("count", v8pp::to_v8(isolate, count));
	context.value("shape", v8pp::to_v8(isolate, std::string(receiver)));
	context.value("useIndex", v8pp::to_v8(isolate, labels || !access.empty()));

	// Keep the order and property choices outside the timed JavaScript loop.
	constexpr std::string_view indices = R"JS(
            const indices = Uint32Array.from({ length: count }, (_, i) => i);
            let state = 0x1234567;
            for (let i = count - 1; i > 0; --i) {
                state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
                const j = state % (i + 1);
                [indices[i], indices[j]] = [indices[j], indices[i]];
            })JS";
	std::string source = "(() => {";
	if (compare_bindings)
	{
		// Prepare the index vector and compile the script before timing population creation.
		source += indices;
		source += "\n            return () => {";
	}
	if (returns_child)
	{
		source += R"JS(
            const useDerived = i => shape === 'derived' || (shape === 'mixed' && i % 2 === 1);
            const children = Array.from({ length: count }, (_, i) =>
                useDerived(i) ? new DerivedControl(i) : new Control(i));
            const controls = children.map((child, i) =>
                useDerived(i) ? new DerivedParent(child) : new Parent(child));
            // Keep the original JS wrappers live while the native owners return their children.
            globalThis.benchmarkChildren = children;
            for (let i = 0; i < count; ++i) {
                if (controls[i].child !== children[i])
                    throw new Error('The native getter did not return the registered child');
            }
        )JS";
	}
	else
	{
		source += R"JS(
            const controls = Array.from({ length: count }, (_, i) => {
                const Type = shape === 'derived' || (shape === 'mixed' && i % 2) ? DerivedControl : Control;
                return new Type(useIndex ? i : (i * 13 + 17) & 1023);
            });
        )JS";
	}
	if (!compare_bindings)
	{
		source += indices;
	}
	source += R"JS(
            return passes => {
                let sum = 0;
                for (let pass = 0; pass < passes; ++pass) {
                    for (let i = 0; i < controls.length; ++i) {
                        sum += )JS";
	std::string const index = order == "shuffled" ? "indices[i]" : "i";
	source += "controls[" + index + "]";
	if (property == "child")
	{
		source += ".child === children[" + index + "]";
	}
	else if (property == "child-label")
	{
		source += ".child.label.length";
	}
	else if (member_call || access == "method")
	{
		source += ".operation()";
	}
	else if (access == "getter")
	{
		source += ".operation";
	}
	else
	{
		source += labels ? ".label.length" : ".value";
	}
	source += R"JS(;
                    }
                }
                return sum;
            };)JS";
	if (compare_bindings)
	{
		source += "\n            };";
	}
	source += R"JS(
        })()
    )JS";

	v8::TryCatch caught(isolate);
	auto runner = context.run_script(source);
	if (runner.IsEmpty() || caught.HasCaught() || !runner->IsFunction())
	{
		throw std::runtime_error("Could not construct the property benchmark population");
	}
	std::int64_t heap_before = 0;
	clock_type::duration baseline_gc{};
	clock_type::duration wrapping{};
	if (compare_bindings)
	{
		// Compare live V8 heap sizes after collection. Native storage is outside this metric.
		auto const before_gc = clock_type::now();
		isolate->LowMemoryNotification();
		baseline_gc = clock_type::now() - before_gc;
		heap_before = used_heap(isolate);
		// This includes native construction and filling the JS array in every binding mode.
		auto const start = clock_type::now();
		auto populated = runner.As<v8::Function>()->Call(isolate->GetCurrentContext(), v8::Undefined(isolate), 0, nullptr);
		wrapping = clock_type::now() - start;
		if (!populated.ToLocal(&runner) || caught.HasCaught() || !runner->IsFunction())
		{
			throw std::runtime_error("Could not wrap the binding benchmark population");
		}
	}
	auto const gc_start = clock_type::now();
	isolate->LowMemoryNotification();
	auto const gc_finish = clock_type::now();
	auto const heap_delta = compare_bindings ? used_heap(isolate) - heap_before : 0;

	int const passes = reads / count;
	int sum = 0;
	for (int i = 0; i < count; ++i)
	{
		if (property == "child")
		{
			++sum;
		}
		else if (labels || property == "child-label")
		{
			sum += static_cast<int>(std::to_string(i).size() + (i % 2 == 0 ? short_label.size() : long_label.size()));
		}
		else
		{
			sum += (i * 13 + 17) & 1023;
		}
	}
	int warm_sum = sum;
	if (property == "lookup")
	{
		for (int id = 0; id < count; id += removal_stride)
		{
			warm_sum -= ((id * 13 + 17) & 1023) + 1;
		}
	}
	int const expected = warm_sum * passes;

	scale_measurement measurement{ .checksum = expected,
		.setup = gc_start - setup_start - wrapping - baseline_gc,
		.forced_gc = gc_finish - gc_start + baseline_gc,
		.wrapping = wrapping,
		.heap_delta = heap_delta };
	// A separate first pass touches every wrapper exactly once, before the two normal warmups.
	for (int sample = compare_bindings ? -1 : 0; sample < 9; ++sample)
	{
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
		if (sample == 2)
		{
			v8pp::detail::reset_dispatch_counts();
		}
#endif
		v8::HandleScope scope(isolate);
		v8::Local<v8::Value> argument = v8::Int32::New(isolate, sample < 0 ? 1 : passes);
		v8::Local<v8::Value> actual;
		population.calls = 0;
		auto start = clock_type::now();
		bool ok = runner.As<v8::Function>()->Call(isolate->GetCurrentContext(), v8::Undefined(isolate), 1, &argument).ToLocal(&actual);
		auto stop = clock_type::now();
		if (!ok || caught.HasCaught() || !actual->IsNumber() || actual.As<v8::Number>()->Value() != (sample < 0 ? sum : expected))
		{
			throw std::runtime_error("Property benchmark failed its checksum");
		}
		if (!access.empty() && population.calls != (sample < 0 ? count : reads))
		{
			throw std::runtime_error("Member benchmark failed its native call count");
		}
		if (sample < 0)
		{
			measurement.first_pass_ns = std::chrono::duration<double, std::nano>(stop - start).count() / count;
			if (property == "lookup")
			{
				// Leave every wrapper alive. Removed IDs must resolve to -1 on all later reads.
				for (int id = 0; id < count; id += removal_stride)
				{
					population.active.erase(id);
					population.records.erase(id);
				}
			}
		}
		else if (sample >= 2)
		{
			measurement.native_calls += population.calls;
			measurement.samples.samples_ns.push_back(std::chrono::duration<double, std::nano>(stop - start).count() / reads);
		}
	}
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	measurement.dispatch = v8pp::detail::read_dispatch_counts();
	auto const& counts = measurement.dispatch;
	// Ordinary property access uses the property callback, outside member dispatch.
	if (!access.empty() && (access == "method" || binding != "ordinary") &&
		counts.checked_member_entries + counts.optimized_member_entries != static_cast<std::uint64_t>(measurement.native_calls))
	{
		throw std::runtime_error("Member benchmark failed its dispatch count");
	}
#endif
	measurement.teardown_start = clock_type::now();
	return measurement;
}

} // namespace

void bench_property_scale(v8pp::bench::property_case const& test)
{
	auto const& [count, receiver, order, property, ownership, binding, access] = test;
	auto const measurement = measure_property_scale(test);
	auto const teardown = clock_type::now() - measurement.teardown_start;
	using milliseconds = std::chrono::duration<double, std::milli>;

	std::cout << "objects,receiver,order,property,reads_per_sample,warmups,samples,checksum,min_ns,median_ns,max_ns,setup_ms,forced_gc_ms,"
				 "teardown_ms";
	if (!binding.empty())
	{
		std::cout << ",ownership,binding,wrap_ms,heap_delta_bytes,first_pass_ns_per_read";
	}
	if (!access.empty())
	{
		std::cout << ",access,native_calls";
	}
	std::cout << '\n'
			  << count << ',' << receiver << ',' << order << ',' << property << ',' << reads << ",2,7," << measurement.checksum << ','
			  << measurement.samples.min_ns() << ',' << measurement.samples.median_ns() << ',' << measurement.samples.max_ns() << ','
			  << milliseconds(measurement.setup).count() << ',' << milliseconds(measurement.forced_gc).count() << ','
			  << milliseconds(teardown).count();
	if (!binding.empty())
	{
		std::cout << ',' << ownership << ',' << binding << ',' << milliseconds(measurement.wrapping).count() << ','
				  << measurement.heap_delta << ',' << measurement.first_pass_ns;
	}
	if (!access.empty())
	{
		std::cout << ',' << access << ',' << measurement.native_calls;
	}
	std::cout << '\n';
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	auto const& counts = measurement.dispatch;
	std::cout << "receiver_checks,expected_class_lookups,derived_registry_probes,shared_owner_copies,string_conversions,checked_member_"
				 "entries,optimized_member_entries"
			  << (access.empty() ? "" : ",member_retries") << '\n'
			  << counts.receiver_checks << ',' << counts.expected_class_lookups << ',' << counts.derived_registry_probes << ','
			  << counts.shared_owner_copies << ',' << counts.string_conversions << ',' << counts.checked_member_entries << ','
			  << counts.optimized_member_entries;
	if (!access.empty())
	{
		std::cout << ',' << counts.member_retries;
	}
	std::cout << '\n';
#endif
}
