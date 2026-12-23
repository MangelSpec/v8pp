#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "v8_runtime.hpp"
#include "v8pp/version.hpp"

v8::Platform* managed_test_platform()
{
	return v8pp::test::runtime::managed_platform();
}

v8pp::context make_test_context()
{
	return v8pp::test::runtime::make_context();
}

bool run_tests(std::vector<std::string_view> const& selected)
{
	void test_type_info();
	void test_utility();
	void test_context();
	void test_context_store();
	void test_convert();
	void test_throw_ex();
	void test_call_v8();
	void test_call_from_v8();
	void test_function();
	void test_ptr_traits();
	void test_module();
	void test_class();
	void test_property();
	void test_object();
	void test_json();
	void test_overload();
	void test_fast_api();
	void test_symbol();
	void test_promise();
	void test_gc_stress();
	void test_adversarial();
	void test_thread_safety();

	struct test_group
	{
		std::string_view name;
		void (*run)();
	};
	constexpr test_group tests[] = {
		{ "test_type_info", test_type_info },
		{ "test_utility", test_utility },
		{ "test_context", test_context },
		{ "test_context_store", test_context_store },
		{ "test_convert", test_convert },
		{ "test_throw_ex", test_throw_ex },
		{ "test_function", test_function },
		{ "test_ptr_traits", test_ptr_traits },
		{ "test_call_v8", test_call_v8 },
		{ "test_call_from_v8", test_call_from_v8 },
		{ "test_module", test_module },
		{ "test_class", test_class },
		{ "test_property", test_property },
		{ "test_object", test_object },
		{ "test_json", test_json },
		{ "test_overload", test_overload },
		{ "test_fast_api", test_fast_api },
		{ "test_symbol", test_symbol },
		{ "test_promise", test_promise },
		{ "test_gc_stress", test_gc_stress },
		{ "test_adversarial", test_adversarial },
		{ "test_thread_safety", test_thread_safety },
	};

	for (auto name : selected)
	{
		if (std::ranges::find(tests, name, &test_group::name) == std::end(tests))
		{
			std::cerr << "Unknown test group: " << name << '\n';
			return false;
		}
	}
	for (auto const& [name, run] : tests)
	{
		if (!selected.empty() && std::ranges::find(selected, name) == selected.end())
		{
			continue;
		}
		std::cout << name;
		try
		{
			run();
			std::cout << " ok";
		}
		catch (std::exception const& ex)
		{
			std::cerr << " error: " << ex.what() << '\n';
			return false;
		}
		std::cout << std::endl;
	}
	return true;
}

int main(int argc, char const* argv[])
try
{
	// V8 frames may terminate instead of unwinding callback exceptions to the test runner.
	std::set_terminate(
		[]()
		{
			if (std::exception_ptr e = std::current_exception())
			{
				try
				{
					std::rethrow_exception(e);
				}
				catch (std::exception const& ex)
				{
					std::cerr << "\nterminate: uncaught " << ex.what() << std::endl;
				}
				catch (...)
				{
					std::cerr << "\nterminate: uncaught non-std exception" << std::endl;
				}
			}
			std::abort();
		});

	std::vector<std::string> scripts;
	std::vector<std::string_view> selected_tests;
	std::string lib_path;
	bool do_tests = false;

	for (int i = 1; i < argc; ++i)
	{
		std::string_view const arg = argv[i];
		if (arg == "-h" || arg == "--help")
		{
			std::cout << "Usage: " << argv[0] << " [arguments] [script]\n"
					  << "Arguments:\n"
					  << "  --help,-h           Print this message and exit\n"
					  << "  --version,-v        Print V8 version\n"
					  << "  --lib-path <dir>    Set <dir> for plugins library path\n"
					  << "  --run-tests         Run library tests\n"
					  << "  --test <name>       Run one named test group (repeatable)\n";
			return EXIT_SUCCESS;
		}
		else if (arg == "-v" || arg == "--version")
		{
			std::cout << "V8 version " << v8::V8::GetVersion() << std::endl;
			std::cout << "v8pp version " << v8pp::version() << " (major=" << v8pp::version_major() << " minor=" << v8pp::version_minor()
					  << " patch=" << v8pp::version_patch() << ")\n";
			std::cout << "v8pp build options " << v8pp::build_options() << std::endl;
		}
		else if (arg == "--lib-path")
		{
			++i;
			if (i == argc)
			{
				std::cerr << "--lib-path requires a directory\n";
				return EXIT_FAILURE;
			}
			lib_path = argv[i];
		}
		else if (arg == "--run-tests")
		{
			do_tests = true;
		}
		else if (arg == "--test")
		{
			if (++i == argc)
			{
				std::cerr << "--test requires a test group name\n";
				return EXIT_FAILURE;
			}
			selected_tests.emplace_back(argv[i]);
			do_tests = true;
		}
		else
		{
			scripts.emplace_back(arg);
		}
	}

	v8pp::test::runtime runtime(argv[0]);
	std::cout << "Wrapper backend: " << (managed_test_platform() ? "managed" : "portable") << '\n';
	if ((do_tests || scripts.empty()) && !run_tests(selected_tests))
	{
		return EXIT_FAILURE;
	}
	if (!scripts.empty())
	{
		auto context = make_test_context();
		if (!lib_path.empty())
		{
			context.set_lib_path(lib_path);
		}
		for (std::string const& script : scripts)
		{
			auto* isolate = context.isolate();
			v8::HandleScope scope(isolate);
			v8::TryCatch caught(isolate);
			if (context.run_file(script).IsEmpty() || caught.HasCaught())
			{
				std::cerr << script << ": ";
				if (auto message = caught.Message(); !message.IsEmpty())
				{
					v8::String::Utf8Value text(isolate, message->Get());
					std::cerr << (*text ? *text : "JavaScript exception") << '\n';
				}
				else
				{
					std::cerr << "script execution failed\n";
				}
				return EXIT_FAILURE;
			}
		}
	}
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
