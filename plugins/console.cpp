#include <iostream>
#include <string>

#include <v8pp/config.hpp>
#include <v8pp/convert.hpp>
#include <v8pp/module.hpp>

#include "initialize.hpp"

namespace console {

void log(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	auto* isolate = args.GetIsolate();
	v8::HandleScope handle_scope(isolate);

	for (int i = 0; i < args.Length(); ++i)
	{
		auto const text = v8pp::from_v8<std::string>(isolate, args[i]);
		if (i > 0)
		{
			std::cout << ' ';
		}
		std::cout.write(text.data(), static_cast<std::streamsize>(text.size()));
	}
	std::cout << std::endl;
}

v8::Local<v8::Value> init(v8::Isolate* isolate)
{
	v8pp::module m(isolate);
	m.function("log", log);
	return m.new_instance();
}

} // namespace console

V8PP_PLUGIN_INIT(v8::Isolate* isolate)
{
	return v8pp::example::initialize(isolate, &console::init);
}
