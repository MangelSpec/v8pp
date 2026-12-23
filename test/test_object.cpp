#include "v8pp/object.hpp"

#include "test.hpp"

#include <cmath>
#include <optional>
#include <string>

void test_object()
{
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();

	v8::HandleScope scope(isolate);

	v8::Local<v8::Object> obj = v8::Object::New(isolate);
	v8::Local<v8::Value> empty;
	check("options reject an empty value", !v8pp::set_option(isolate, obj, "missing", empty));
	check("data properties reject an empty value", !v8pp::set_option_data(isolate, obj, "missing", empty));
	check_ex<std::runtime_error>("constants reject an empty value", [&] { v8pp::set_const(isolate, obj, "missing", empty); });
	check("failed writes leave the property absent",
		!obj->HasOwnProperty(isolate->GetCurrentContext(), v8pp::to_v8_name(isolate, "missing")).FromMaybe(true));

	v8pp::set_option(isolate, obj, "a", 10);
	v8pp::set_option(isolate, obj, "b", true);
	v8pp::set_option(isolate, obj, "sub", v8::Object::New(isolate));
	v8pp::set_option(isolate, obj, "sub.x", "zzz");
	v8pp::set_const(isolate, obj, "pi", 3.1415926);

	int a;
	check("get obj.a", v8pp::get_option(isolate, obj, "a", a));
	check_eq("obj.a", a, 10);

	bool b;
	check("get obj.b", v8pp::get_option(isolate, obj, "b", b));
	check_eq("obj.b", b, true);

	std::string x;
	check("get obj.sub.x", v8pp::get_option(isolate, obj, "sub.x", x));
	check_eq("obj.sub.x", x, "zzz");

	double pi;
	check("get obj.pi", v8pp::get_option(isolate, obj, "pi", pi));
	check("obj.pi", std::fabs(pi - 3.1415926) < 1.0e-5);

	v8::Local<v8::Object> sub;
	check("get obj.sub", v8pp::get_option(isolate, obj, "sub", sub) && sub->IsObject());
	std::optional<std::string> saved;
	check("read an owning optional string", v8pp::get_option_fast(isolate, sub, "x", saved));
	check("replace the text", v8pp::set_option_fast(isolate, sub, "x", "replacement"));
	check(
		"another read preserves the previous result", v8pp::get_option_fast(isolate, sub, "x", x) && x == "replacement" && saved == "zzz");

	context.run_script("test = { test : function() { return 1; } }");
	obj = isolate->GetCurrentContext()->Global();
	v8::Local<v8::Function> fun;
	check("test.test", v8pp::get_option(isolate, obj, "test.test", fun) && fun->IsFunction());

	auto const original = context.run_script("const original = {}; original");
	auto const proxy = context.run_script("new Proxy({}, { defineProperty() { throw original; } })").As<v8::Object>();
	v8::TryCatch caught(isolate);
	v8pp::set_const(isolate, proxy, "pi", 3.14);
	check("set_const preserves a throwing proxy's exception", caught.HasCaught() && caught.Exception()->StrictEquals(original));
}
