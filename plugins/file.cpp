#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>

#include <v8pp/class.hpp>
#include <v8pp/config.hpp>
#include <v8pp/convert.hpp>
#include <v8pp/module.hpp>

#include "initialize.hpp"

namespace file {

bool valid_path(std::filesystem::path const& path)
{
	return !path.native().contains(std::filesystem::path::value_type{});
}

bool rename_file(std::filesystem::path const& source, std::filesystem::path const& destination)
{
	if (!valid_path(source) || !valid_path(destination))
	{
		return false;
	}

#if defined(_WIN32)
	// Keep the CRT's failure on an existing destination while accepting Unicode.
	return ::_wrename(source.c_str(), destination.c_str()) == 0;
#else
	return std::rename(source.c_str(), destination.c_str()) == 0;
#endif
}

class file_base
{
public:
	bool is_open() const { return stream_.is_open(); }
	bool good() const { return stream_.good(); }
	bool eof() const { return stream_.eof(); }
	void close() { stream_.close(); }

protected:
	std::fstream stream_;
};

class file_writer final : public file_base
{
public:
	explicit file_writer(v8::FunctionCallbackInfo<v8::Value> const& args)
	{
		if (args.Length() == 1)
		{
			open(v8pp::from_v8<std::filesystem::path>(args.GetIsolate(), args[0]));
		}
	}

	bool open(std::filesystem::path const& path)
	{
		if (!valid_path(path))
		{
			return false;
		}
		stream_.open(path, std::ios_base::out);
		return stream_.good();
	}

	void print(v8::FunctionCallbackInfo<v8::Value> const& args)
	{
		auto* isolate = args.GetIsolate();
		v8::HandleScope scope(isolate);

		for (int i = 0; i < args.Length(); ++i)
		{
			auto const text = v8pp::from_v8<std::string>(isolate, args[i]);
			if (i > 0)
			{
				stream_ << ' ';
			}
			stream_.write(text.data(), static_cast<std::streamsize>(text.size()));
		}
	}

	void println(v8::FunctionCallbackInfo<v8::Value> const& args)
	{
		print(args);
		stream_ << std::endl;
	}
};

class file_reader final : public file_base
{
public:
	explicit file_reader(std::filesystem::path const& path) { open(path); }

	bool open(std::filesystem::path const& path)
	{
		if (!valid_path(path))
		{
			return false;
		}
		stream_.open(path, std::ios_base::in);
		return stream_.good();
	}

	v8::Local<v8::Value> getline(v8::Isolate* isolate)
	{
		if (!stream_.good())
		{
			return v8::Undefined(isolate);
		}

		std::string line;
		std::getline(stream_, line);
		return v8pp::to_v8(isolate, line);
	}
};

v8::Local<v8::Value> init(v8::Isolate* isolate)
{
	v8::EscapableHandleScope scope(isolate);

	// file_base binding, no .ctor() specified, object creation disallowed in JavaScript
	v8pp::class_<file_base> file_base_class(isolate);
	file_base_class.function("close", &file_base::close)
		.function("good", &file_base::good)
		.function("is_open", &file_base::is_open)
		.function("eof", &file_base::eof);

	v8pp::class_<file_writer> file_writer_class(isolate);
	file_writer_class.ctor<v8::FunctionCallbackInfo<v8::Value> const&>()
		.inherit<file_base>()
		.function("open", &file_writer::open)
		.function("print", &file_writer::print)
		.function("println", &file_writer::println);

	v8pp::class_<file_reader> file_reader_class(isolate);
	file_reader_class.ctor<std::filesystem::path>()
		.inherit<file_base>()
		.function("open", &file_reader::open)
		.function("getln", &file_reader::getline);

	v8pp::module m(isolate);
	m.function("rename", &rename_file);
	m.class_("writer", file_writer_class);
	m.class_("reader", file_reader_class);

	return scope.Escape(m.new_instance());
}

} // namespace file

V8PP_PLUGIN_INIT(v8::Isolate* isolate)
{
	return v8pp::example::initialize(isolate, &file::init);
}
