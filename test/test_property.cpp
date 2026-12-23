#include "v8pp/property.hpp"
#include "v8pp/context.hpp"

#include "test.hpp"

namespace {

int get1()
{
	return 0;
}
int set1(int)
{
	return 0;
}

bool get2(v8::Isolate*)
{
	return false;
}
void set2(v8::Isolate*, int)
{
}

void get3(v8::Local<v8::String>, v8::PropertyCallbackInfo<v8::Value> const&)
{
}
void set3(v8::Local<v8::String>, v8::Local<v8::Value>, v8pp::detail::setter_callback_info const&)
{
}

struct X
{
	int get1() const { return 0; }
	int set1(int) { return 0; }

	bool get2(v8::Isolate*) { return false; }
	void set2(v8::Isolate*, int) {}

	void get3(v8::Local<v8::String>, v8::PropertyCallbackInfo<v8::Value> const&) {}
	void set3(v8::Local<v8::String>, v8::Local<v8::Value>, v8pp::detail::setter_callback_info const&) {}
};

// external accessors
int external_get1(const X&)
{
	return 0;
}
int external_set1(X&, int)
{
	return 0;
}

bool external_get2(const X&, v8::Isolate*)
{
	return false;
}
void external_set2(X&, v8::Isolate*, int)
{
}

void external_get3(const volatile X&, v8::Local<v8::String>, v8::PropertyCallbackInfo<v8::Value> const&)
{
}
void external_set3(volatile X&, v8::Local<v8::String>, v8::Local<v8::Value>, v8pp::detail::setter_callback_info const&)
{
}

using v8pp::detail::is_direct_getter;
using v8pp::detail::is_direct_setter;
using v8pp::detail::is_getter;
using v8pp::detail::is_isolate_getter;
using v8pp::detail::is_isolate_setter;
using v8pp::detail::is_setter;
using v8pp::detail::none;

// property metafunctions
static_assert(is_getter<decltype(&get1), 0>, "getter function");
static_assert(is_getter<decltype(&X::get1), 0>, "getter member function");
static_assert(is_getter<decltype(&external_get1), 1>, "getter external function");

static_assert(is_setter<decltype(&set1), 0>, "setter function");
static_assert(is_setter<decltype(&X::set1), 0>, "setter member function");
static_assert(is_setter<decltype(&external_set1), 1>, "setter external function");

static_assert(is_isolate_getter<decltype(&get2), 0>, "isolate getter function");
static_assert(is_isolate_getter<decltype(&X::get2), 0>, "isolate getter member function");
static_assert(is_isolate_getter<decltype(&external_get2), 1>, "isolate getter external function");

static_assert(is_isolate_setter<decltype(&set2), 0>, "isolate setter function");
static_assert(is_isolate_setter<decltype(&X::set2), 0>, "isolate setter member function");
static_assert(is_isolate_setter<decltype(&external_set2), 1>, "isolate setter external function");

static_assert(is_direct_getter<decltype(&get3), 0>, "direct getter function");
static_assert(is_direct_getter<decltype(&X::get3), 0>, "direct getter member function");
static_assert(is_direct_getter<decltype(&external_get3), 1>, "direct getter external function");

static_assert(is_direct_setter<decltype(&set3), 0>, "direct setter function");
static_assert(is_direct_setter<decltype(&X::set3), 0>, "direct setter member function");
static_assert(is_direct_setter<decltype(&external_set3), 1>, "direct setter external function");

template<typename Get, typename Set>
void test_property(Get&& get, Set&& set)
{
	v8pp::property<Get, Set, v8pp::detail::none, v8pp::detail::none> prop(get, set);
	check_eq("prop is_readonly", prop.is_readonly, false);
	check("prop getter", prop.getter == get);
	check("prop setter", prop.setter == set);
}

void test_readonly_setter()
{
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	using read_only = v8pp::property<decltype(&get1), none, none, none>;
	auto const getter = [](v8::Local<v8::Name>, v8::PropertyCallbackInfo<v8::Value> const& info)
	{
		info.GetReturnValue().Set(7);
	};
	auto const setter = &read_only::set<v8pp::raw_ptr_traits>;
	auto key = v8::Symbol::New(isolate);
	auto object = v8::ObjectTemplate::New(isolate);
	object->SetNativeDataProperty(key, getter, setter);
	object->SetNativeDataProperty(v8pp::to_v8_name(isolate, "fixed"), getter, setter);
	v8::Local<v8::Object> instance;
	check("read-only property fixture", object->NewInstance(isolate->GetCurrentContext()).ToLocal(&instance));
	context.value("target", instance).value("key", key);
	check("strict writes preserve the property name and the original symbol conversion error", run_script<bool>(context, R"(
		"use strict";
		let named = false, symbol = false;
		try { target.fixed = 1; } catch (e) { named = e === "read-only property fixed"; }
		try { target[key] = 2; } catch (e) { symbol = e instanceof TypeError; }
		named && symbol && target.fixed === 7 && target[key] === 7
	)"));
}

} // namespace

void test_property()
{
	test_property(get1, set1);
	test_property(get2, set2);
	test_property(get3, set3);
	test_property(external_get1, external_set1);
	test_property(external_get2, external_set2);
	test_property(external_get3, external_set3);
	test_readonly_setter();
}
