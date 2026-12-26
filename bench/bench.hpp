#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "v8pp/context.hpp"
#include "v8pp/convert.hpp"

namespace v8pp::bench {

context make_context();

struct property_case
{
	int count;
	std::string_view receiver;
	std::string_view order;
	std::string_view property;
	std::string_view ownership = "shared";
	std::string_view binding{};
	std::string_view access{};
};

struct result
{
	std::string name;
	size_t iterations = 0;
	std::vector<double> samples_ns; // per-iteration time in nanoseconds

	double min_ns() const { return std::ranges::min(samples_ns); }

	double max_ns() const { return std::ranges::max(samples_ns); }

	double mean_ns() const { return std::accumulate(samples_ns.begin(), samples_ns.end(), 0.0) / static_cast<double>(samples_ns.size()); }

	double median_ns() const
	{
		std::vector<double> sorted = samples_ns;
		std::ranges::sort(sorted);
		auto const n = sorted.size();
		if (n % 2 == 0)
		{
			return (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0;
		}
		return sorted[n / 2];
	}

	double ops_per_sec() const
	{
		auto const med = median_ns();
		return med > 0.0 ? 1'000'000'000.0 / med : 0.0;
	}
};

/// Run a benchmark: warmup, then collect timing samples.
/// Each sample times `iterations_per_sample` calls of `fn`.
inline result run(std::string_view name, size_t iterations_per_sample, size_t sample_count, std::function<void()> const& fn)
{
	// Warmup: 10% of iterations, minimum 10
	size_t warmup = std::max<size_t>(iterations_per_sample / 10, 10);
	for (size_t i = 0; i < warmup; ++i)
	{
		fn();
	}

	result r;
	r.name = name;
	r.iterations = iterations_per_sample;
	r.samples_ns.reserve(sample_count);

	for (size_t s = 0; s < sample_count; ++s)
	{
		auto start = std::chrono::steady_clock::now();
		for (size_t i = 0; i < iterations_per_sample; ++i)
		{
			fn();
		}
		auto end = std::chrono::steady_clock::now();

		double elapsed_ns = std::chrono::duration<double, std::nano>(end - start).count();
		r.samples_ns.push_back(elapsed_ns / static_cast<double>(iterations_per_sample));
	}

	return r;
}

/// Convenience: benchmark a JS script executed via context.run_script()
inline result run_script_bench(
	std::string_view name, v8pp::context& ctx, std::string_view script, size_t iterations = 10000, size_t samples = 20)
{
	v8::Isolate* isolate = ctx.isolate();
	return run(name, iterations, samples,
		[&]()
		{
			v8::HandleScope scope(isolate);
			v8::TryCatch try_catch(isolate);
			if (ctx.run_script(script).IsEmpty() || try_catch.HasCaught())
			{
				throw std::runtime_error("JavaScript failed during " + std::string(name));
			}
		});
}

inline void print_result(result const& r)
{
	auto const fmt_time = [](double ns)
	{
		if (ns < 1'000.0)
		{
			return std::format("{:.1f} ns", ns);
		}
		if (ns < 1'000'000.0)
		{
			return std::format("{:.2f} us", ns / 1'000.0);
		}
		return std::format("{:.2f} ms", ns / 1'000'000.0);
	};

	auto const fmt_ops = [](double ops)
	{
		if (ops >= 1'000'000.0)
		{
			return std::format("{:.2f} M", ops / 1'000'000.0);
		}
		if (ops >= 1'000.0)
		{
			return std::format("{:.2f} K", ops / 1'000.0);
		}
		return std::format("{:.0f}", ops);
	};

	std::cout << std::format("{:<45}  median={:<12}  min={:<12}  max={:<12}  ops/s={}\n", r.name, fmt_time(r.median_ns()),
		fmt_time(r.min_ns()), fmt_time(r.max_ns()), fmt_ops(r.ops_per_sec()));
}

} // namespace v8pp::bench
