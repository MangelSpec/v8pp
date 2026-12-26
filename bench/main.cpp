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

void bench_property_scale(v8pp::bench::property_case const& test);
void bench_numeric_calls();

constexpr char property_scale_usage[] = "--property-scale <10000|100000> <base|derived|mixed> <sequential|shuffled> "
										"[value|label|child|child-label|fast-value|member|fast-member]";

constexpr char binding_scale_usage[] = "--binding-scale <10000|100000> <base|derived|mixed> <sequential|shuffled> "
									   "<value|label> <raw|shared> <var|getter|fast|snapshot>";

constexpr char member_scale_usage[] = "--member-scale <10000|100000> <base|derived|mixed> <sequential|shuffled> "
									  "<value|lookup> <raw|shared> <ordinary|tagged|optimized> <method|getter>";

bool valid_scale_arguments(int argc, char const* argv[])
{
	std::string_view const option = argv[1];
	if ((option == "--property-scale" && argc != 5 && argc != 6) || (option == "--binding-scale" && argc != 8) ||
		(option == "--member-scale" && argc != 9))
	{
		return false;
	}
	std::string_view const count = argv[2];
	std::string_view const receiver = argv[3];
	std::string_view const order = argv[4];
	if ((count != "10000" && count != "100000") || (receiver != "base" && receiver != "derived" && receiver != "mixed") ||
		(order != "sequential" && order != "shuffled"))
	{
		return false;
	}
	std::string_view const property = argc >= 6 ? argv[5] : "value";
	if (option != "--property-scale")
	{
		std::string_view const ownership = argv[6];
		std::string_view const binding = argv[7];
		if (ownership != "raw" && ownership != "shared")
		{
			return false;
		}
		if (option == "--member-scale")
		{
			std::string_view const access = argv[8];
			return (property == "value" || property == "lookup") &&
				(binding == "ordinary" || binding == "tagged" || binding == "optimized") && (access == "method" || access == "getter");
		}
		return (property == "value" || property == "label") &&
			(binding == "var" || binding == "getter" || binding == "fast" || binding == "snapshot");
	}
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
					  << "  --numeric-calls  Compare ordinary, fast_fn and optimized integer calls\n"
					  << "  " << property_scale_usage << '\n'
					  << "                 Measure shared native property reads over a live population\n"
					  << "  " << binding_scale_usage << '\n'
					  << "                 Compare live fields, getters and snapshots including wrapping cost\n"
					  << "  " << member_scale_usage << '\n'
					  << "                 Compare member dispatch for direct reads and ID lookups\n";
			return 0;
		}
		else if (arg == "-v" || arg == "--version")
		{
			std::cout << "V8 version " << v8::V8::GetVersion() << "\n";
			std::cout << "v8pp version " << v8pp::version() << "\n";
			return 0;
		}
	}

	std::string_view const option = argc > 1 ? argv[1] : "";
	if (option == "--numeric-calls" && argc != 2)
	{
		std::cerr << "Use --numeric-calls without additional arguments\n";
		return EXIT_FAILURE;
	}
	bool const member_scale = option == "--member-scale";
	bool const binding_scale = option == "--binding-scale";
	bool const scaled = member_scale || binding_scale || option == "--property-scale";
	if (scaled && !valid_scale_arguments(argc, argv))
	{
		std::cerr << "Use " << (member_scale ? member_scale_usage : binding_scale ? binding_scale_usage : property_scale_usage) << '\n';
		return EXIT_FAILURE;
	}

	v8pp::test::runtime runtime(argv[0]);
	std::cout << "V8 version " << v8::V8::GetVersion() << "\n";
	std::cout << "v8pp version " << v8pp::version() << "\n";
	std::cout << "Wrapper backend: " << (runtime.managed_platform() ? "managed" : "portable") << '\n';

	if (option == "--numeric-calls")
	{
		bench_numeric_calls();
	}
	else if (scaled)
	{
		int const count = std::string_view(argv[2]) == "10000" ? 10'000 : 100'000;
		bench_property_scale({ count, argv[3], argv[4], argc >= 6 ? argv[5] : "value", argc >= 8 ? argv[6] : "shared",
			argc >= 8 ? argv[7] : "", member_scale ? argv[8] : "" });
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
