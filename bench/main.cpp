#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>
#include <utility>

#include "bench.hpp"
#include "test/v8_runtime.hpp"
#include "v8pp/version.hpp"

v8pp::context v8pp::bench::make_context()
{
	return v8pp::test::runtime::make_context();
}

void bench_property_scale(int count, std::string_view receiver, std::string_view order, std::string_view property);

constexpr char property_scale_usage[] = "--property-scale <10000|100000> <base|derived|mixed> <sequential|shuffled> "
										"[value|label|child|child-label|fast-value|member|fast-member]";

bool is_scaled_property(std::string_view property)
{
	return property == "value" || property == "label" || property == "child" || property == "child-label" || property == "fast-value" ||
		property == "member" || property == "fast-member";
}

bool run_benchmarks()
{
	void bench_convert();
	void bench_call();
	void bench_class();
	void bench_property();

	constexpr std::pair<std::string_view, void (*)()> benchmarks[] = {
		{ "bench_convert", bench_convert },
		{ "bench_call", bench_call },
		{ "bench_class", bench_class },
		{ "bench_property", bench_property },
	};

	bool passed = true;
	for (auto const& [name, run] : benchmarks)
	{
		std::cout << "\n=== " << name << " ===\n";
		try
		{
			run();
		}
		catch (std::exception const& ex)
		{
			std::cerr << "  error: " << ex.what() << '\n';
			passed = false;
		}
	}
	return passed;
}

int main(int argc, char const* argv[])
try
{
	for (int i = 1; i < argc; ++i)
	{
		std::string_view const arg = argv[i];
		if (arg == "-h" || arg == "--help")
		{
			std::cout << "Usage: " << argv[0] << " [options]\n"
					  << "Options:\n"
					  << "  --help,-h      Print this message and exit\n"
					  << "  --version,-v   Print V8 and v8pp version\n"
					  << "  " << property_scale_usage << '\n'
					  << "                 Measure shared native property reads over a live population\n";
			return 0;
		}
		else if (arg == "-v" || arg == "--version")
		{
			std::cout << "V8 version " << v8::V8::GetVersion() << "\n";
			std::cout << "v8pp version " << v8pp::version() << "\n";
			return 0;
		}
	}

	bool const property_scale = argc > 1 && std::string_view(argv[1]) == "--property-scale";
	if (property_scale &&
		((argc != 5 && argc != 6) || (std::string_view(argv[2]) != "10000" && std::string_view(argv[2]) != "100000") ||
			(std::string_view(argv[3]) != "base" && std::string_view(argv[3]) != "derived" && std::string_view(argv[3]) != "mixed") ||
			(std::string_view(argv[4]) != "sequential" && std::string_view(argv[4]) != "shuffled") ||
			(argc == 6 && !is_scaled_property(argv[5]))))
	{
		std::cerr << "Use " << property_scale_usage << '\n';
		return 1;
	}

	v8pp::test::runtime runtime(argv[0]);
	std::cout << "V8 version " << v8::V8::GetVersion() << "\n";
	std::cout << "v8pp version " << v8pp::version() << "\n";
	std::cout << "Wrapper backend: " << (runtime.managed_platform() ? "managed" : "portable") << '\n';

	if (property_scale)
	{
		int const count = std::string_view(argv[2]) == "10000" ? 10'000 : 100'000;
		bench_property_scale(count, argv[3], argv[4], argc == 6 ? argv[5] : "value");
	}
	else if (!run_benchmarks())
	{
		return EXIT_FAILURE;
	}
	std::cout << "\ndone.\n";
	return EXIT_SUCCESS;
}
catch (std::exception const& ex)
{
	std::fputs(ex.what(), stderr);
	std::fputc('\n', stderr);
	return EXIT_FAILURE;
}
catch (...)
{
	std::fputs("Unexpected non-standard exception\n", stderr);
	return EXIT_FAILURE;
}
