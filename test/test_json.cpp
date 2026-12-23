#include "v8pp/json.hpp"
#include "v8pp/context.hpp"
#include "v8pp/object.hpp"

#include "test.hpp"

void test_json()
{
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8::Local<v8::Value> v;
	std::string str;

	str = v8pp::json_str(isolate, v);
	v = v8pp::json_parse(isolate, str);
	check("empty string", str.empty());
	check("empty parse", v.IsEmpty());

	v = v8::Integer::New(isolate, 42);

	str = v8pp::json_str(isolate, v);
	v = v8pp::json_parse(isolate, "42");
	check_eq("int string", str, "42");
	check_eq("int parse", v->Int32Value(isolate->GetCurrentContext()).FromJust(), 42);

	v8::Local<v8::Object> obj = v8::Object::New(isolate);
	v8pp::set_option(isolate, obj, "x", 1);
	v8pp::set_option(isolate, obj, "y", 2.2);
	v8pp::set_option(isolate, obj, "z", "abc");

	str = v8pp::json_str(isolate, obj);
	v = v8pp::json_parse(isolate, str);
	check_eq("object string", str, R"({"x":1,"y":2.2,"z":"abc"})");
	check_eq("object parse", v8pp::json_str(isolate, v), str);

	v = v8pp::json_object(isolate, v.As<v8::Object>());
	check_eq("json object", v8pp::json_str(isolate, v), str);

	v8::Local<v8::Array> arr = v8::Array::New(isolate, 1);
	arr->Set(isolate->GetCurrentContext(), 0, obj).FromJust();

	str = v8pp::json_str(isolate, arr);
	v = v8pp::json_parse(isolate, str);
	check_eq("array string", str, R"([{"x":1,"y":2.2,"z":"abc"}])");
	check_eq("array parse", v8pp::json_str(isolate, v), str);

	v = v8pp::json_parse(isolate, "blah-blah");
	check("parse error", v->IsNativeError());

	{
		auto const error = context.run_script(R"(
			const failure = new Error("cannot read property");
			let laterReads = 0;
			const source = { get first() { throw failure; }, get second() { ++laterReads; return 2; } };
			failure
		)");
		auto const source = context.run_script("source").As<v8::Object>();
		{
			v8::TryCatch caught(isolate);
			v8pp::json_object(isolate, source);
			check("json_object preserves a throwing getter's exception", caught.HasCaught() && caught.Exception()->StrictEquals(error));
		}
		check_eq("json_object stops calling getters after an exception", run_script<int>(context, "laterReads"), 0);
	}

	// Phase 1a/1b crash safety: Stringify with circular reference should return empty, not crash
	{
		v8::TryCatch try_catch(isolate);
		v8::Local<v8::Object> circular = v8::Object::New(isolate);
		v8::Local<v8::Context> ctx = isolate->GetCurrentContext();
		circular->Set(ctx, v8pp::to_v8(isolate, "self"), circular).FromJust();
		str = v8pp::json_str(isolate, circular);
		check("json_str circular returns empty", str.empty());
	}

	// json_str with empty value returns empty string
	str = v8pp::json_str(isolate, v8::Local<v8::Value>());
	check("json_str empty value", str.empty());

	// json_object with empty property names (safety of GetPropertyNames path)
	{
		v8::Local<v8::Object> plain = v8::Object::New(isolate);
		v8::Local<v8::Value> result = v8pp::json_object(isolate, plain);
		check("json_object empty obj", !result.IsEmpty());
		check_eq("json_object empty obj str", v8pp::json_str(isolate, result), "{}");
	}
}
