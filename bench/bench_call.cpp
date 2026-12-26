#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

#include "v8pp/context.hpp"
#include "v8pp/dispatch_diagnostics.hpp"
#include "v8pp/module.hpp"
#include "v8pp/fast_api.hpp"
#include "bench.hpp"

namespace {

void noop()
{
}
int noop_return()
{
	return 0;
}
int32_t add_ints(int32_t a, int32_t b)
{
	return a + b;
}
std::string concat(std::string const& a, std::string const& b)
{
	return a + b;
}
double compute(double a, double b, double c)
{
	return a * b + c;
}

} // anonymous namespace

void bench_numeric_calls()
{
	using namespace v8pp::bench;
	static uint32_t numeric_calls = 0;
	struct counter
	{
		static uint32_t add(uint32_t a, uint32_t b) noexcept
		{
			++numeric_calls;
			return a + b;
		}
	};
	auto context = make_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	v8::TryCatch caught(isolate);
	context.function("ordinary", &counter::add);
	context.function("tagged", v8pp::fast_fn<&counter::add>);
	context.value("numeric", v8pp::wrap_fast_function<&counter::add>(isolate, "numeric"));

	constexpr uint32_t calls = 500'000;
	constexpr uint32_t checksum = calls / 32 * (31 * 32 / 2);
	constexpr int rounds = 12;
	std::array<result, 3> samples{ result{ "ordinary", calls, {} }, result{ "tagged", calls, {} }, result{ "numeric", calls, {} } };
	std::array<v8::Local<v8::Function>, 3> runners;
	for (size_t i = 0; i < samples.size(); ++i)
	{
		auto runner = context.run_script(
			"(function(n) { let x = 0; for (let i = 0; i < n; ++i) x = " + samples[i].name + "(x, i & 31); return x; })");
		if (runner.IsEmpty() || !runner->IsFunction())
		{
			throw std::runtime_error("Could not compile the numeric loop");
		}
		runners[i] = runner.As<v8::Function>();
	}

	// Rotate each binding through all three positions in both orders after warmup.
	constexpr size_t order[][3]{ { 0, 1, 2 }, { 2, 1, 0 }, { 1, 2, 0 }, { 0, 2, 1 }, { 2, 0, 1 }, { 1, 0, 2 } };
	v8::Local<v8::Value> count = v8::Integer::NewFromUnsigned(isolate, calls);
	for (int round = -2; round < rounds; ++round)
	{
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
		if (round == 0)
		{
			v8pp::detail::reset_dispatch_counts();
		}
#endif
		for (auto i : order[(round + 2) % 6])
		{
			v8::HandleScope run_scope(isolate);
			v8::Local<v8::Value> sum;
			numeric_calls = 0;
			auto start = std::chrono::steady_clock::now();
			bool ok = runners[i]->Call(context.impl(), v8::Undefined(isolate), 1, &count).ToLocal(&sum);
			auto elapsed = std::chrono::steady_clock::now() - start;
			if (!ok || caught.HasCaught() || numeric_calls != calls || !sum->IsUint32() || sum.As<v8::Uint32>()->Value() != checksum)
			{
				throw std::runtime_error("Numeric loop failed its invocation count or checksum");
			}
			if (round >= 0)
			{
				samples[i].samples_ns.push_back(std::chrono::duration<double, std::nano>(elapsed).count() / calls);
			}
		}
	}
	std::cout << "calls=" << calls << " checksum=" << checksum << " rounds=" << rounds << '\n';
	for (auto const& sample : samples)
	{
		print_result(sample);
	}
#if V8PP_ENABLE_DISPATCH_DIAGNOSTICS
	auto const counts = v8pp::detail::read_dispatch_counts();
	if (counts.checked_numeric_entries + counts.optimized_numeric_entries != calls * rounds)
	{
		throw std::runtime_error("Numeric loop dispatch count mismatch");
	}
	std::cout << "numeric checked=" << counts.checked_numeric_entries << " optimized=" << counts.optimized_numeric_entries
			  << " retries=" << counts.numeric_retries << '\n';
#endif
}

void bench_call()
{
	auto context = v8pp::bench::make_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	using namespace v8pp::bench;
	size_t const N = 10000;
	size_t const S = 20;

	// Bind functions into global scope
	context.function("noop", &noop);
	context.function("noop_return", &noop_return);
	context.function("add_ints", &add_ints);
	context.function("concat", &concat);
	context.function("compute", &compute);

#if V8_MAJOR_VERSION >= 10
	context.function("fast_add", v8pp::fast_fn<&add_ints>);
#endif

	// Baseline: empty function call overhead
	print_result(run_script_bench("JS->C++ void noop()", context, "noop()", N, S));

	print_result(run_script_bench("JS->C++ int noop_return()", context, "noop_return()", N, S));

	// Primitive argument passing
	print_result(run_script_bench("JS->C++ add_ints(int, int)", context, "add_ints(1, 2)", N, S));

#if V8_MAJOR_VERSION >= 10
	// Fast API vs slow path
	print_result(run_script_bench("JS->C++ fast_add(int, int)", context, "fast_add(1, 2)", N, S));
#endif

	// String arguments
	print_result(run_script_bench("JS->C++ concat(str, str)", context, "concat('hello', ' world')", N, S));

	// Multiple arguments
	print_result(run_script_bench("JS->C++ compute(dbl, dbl, dbl)", context, "compute(1.5, 2.5, 3.5)", N, S));

	// Tight loop from JS (V8 JIT)
	context.function("add", &add_ints);
	print_result(
		run_script_bench("JS loop: 1000x add_ints", context, "var s = 0; for (var i = 0; i < 1000; i++) s = add(s, 1); s", N / 100, S));

	// Module-scoped function call
	{
		v8pp::module m(isolate);
		m.function("add", &add_ints);
		context.module("mod", m);

		print_result(run_script_bench("JS->C++ mod.add(int, int)", context, "mod.add(1, 2)", N, S));
	}
}
