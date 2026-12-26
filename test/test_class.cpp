#include "v8pp/class.hpp"
#include "v8pp/json.hpp"
#include "v8pp/module.hpp"
#include "v8pp/object.hpp"
#include "v8pp/property.hpp"

#include "test.hpp"

#include <type_traits>

namespace {

struct class_constant
{
	void (*on_convert)(v8::Isolate*);
};

} // namespace

template<>
struct v8pp::convert<class_constant>
{
	static v8::Local<v8::Value> to_v8(v8::Isolate* isolate, class_constant value)
	{
		value.on_convert(isolate);
		return v8pp::to_v8(isolate, 42);
	}
};

struct Xbase
{
	char c = 'X';
	int var = 1;
	mutable int getter_calls = 0;
	int setter_calls = 0;

	int get() const
	{
		++getter_calls;
		return var;
	}
	void set(int v)
	{
		++setter_calls;
		var = v;
	}

	int prop() const { return var; }
	void prop(int v) { var = v; }

	int fun1(int x) { return var + x; }
	float fun2(float x) const { return var + x; }

	std::string fun3(std::string const& x) volatile { return x + std::to_string(var); }

	std::vector<std::string> fun4(std::vector<std::string> x) const volatile
	{
		x.push_back(std::to_string(var));
		return x;
	}

	static int static_fun(int x) { return x; }

	v8::Local<v8::Value> to_json(v8::Isolate* isolate, v8::Local<v8::Value> key) const
	{
		v8::EscapableHandleScope scope(isolate);
		v8::Local<v8::Object> result = v8::Object::New(isolate);
		v8pp::set_const(isolate, result, "key", key);
		v8pp::set_const(isolate, result, "var", var);
		return scope.Escape(result);
	}
};

struct X : Xbase
{
};

template<typename Traits, typename X_ptr = typename v8pp::class_<X, Traits>::object_pointer_type>
static X_ptr create_X(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	if (args.Length() == 2)
	{
		throw std::runtime_error("C++ exception");
	}
	int const value = args.Length() == 1 ? v8pp::from_v8<int>(args.GetIsolate(), args[0]) : 1;
	X_ptr x = Traits::template create<X>();
	x->var = value;
	if (args.Length() == 3)
	{
		// Return an owned result with a pending exception to exercise factory rollback.
		v8pp::throw_ex(args.GetIsolate(), "JS exception");
	}
	return x;
}

int external_get1(X const volatile& x)
{
	return x.var;
}

int external_get2(X const& x, v8::Isolate*)
{
	return x.var;
}

void external_get3(X const& x, v8::Local<v8::Name>, const v8::PropertyCallbackInfo<v8::Value>& info)
{
	info.GetReturnValue().Set(v8pp::to_v8(info.GetIsolate(), x.var));
}

void external_set1(X volatile& x, int value)
{
	x.var = value;
}

void external_set2(X& x, v8::Isolate*, int value)
{
	x.var = value;
}

void external_set3(X& x, v8::Local<v8::Name>, v8::Local<v8::Value> value, v8::PropertyCallbackInfo<void> const& info)
{
	x.var = v8pp::from_v8<int>(info.GetIsolate(), value);
}

struct Y : X
{
	inline static int instance_count = 0;

	explicit Y(int x)
	{
		var = x;
		++instance_count;
	}
	Y(Y const&) = delete;
	Y& operator=(Y const&) = delete;
	~Y() { --instance_count; }

	int useX(X& x) { return var + x.var; }

	template<typename Traits, typename X_ptr = typename v8pp::class_<X, Traits>::object_pointer_type>
	int useX_ptr(X_ptr const& x)
	{
		return var + x->var;
	}
};

struct Z
{
};

template<typename Traits>
static int extern_fun(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	int x = args[0]->Int32Value(args.GetIsolate()->GetCurrentContext()).FromJust();
	auto self = v8pp::class_<X, Traits>::unwrap_object(args.GetIsolate(), args.This());
	if (self)
	{
		x += self->var;
	}
	return x;
}

#if V8_MAJOR_VERSION < 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION < 9)
// Direct PropertyCallbackInfo getters require the legacy SetAccessor path.
template<typename Traits>
void get_rprop_direct(v8::Local<v8::Name>, v8::PropertyCallbackInfo<v8::Value> const& info)
{
	auto self = v8pp::class_<X, Traits>::unwrap_object(info.GetIsolate(), v8pp::detail::property_receiver(info));
	info.GetReturnValue().Set(v8pp::to_v8(info.GetIsolate(), self->var));
}
#endif

template<typename Traits>
void test_class_()
{
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	using x_prop_get = int (X::*)() const;
	using x_prop_set = void (X::*)(int);

	int extra_ctor_context = 1;
	auto const X_ctor = [extra_ctor_context](v8::FunctionCallbackInfo<v8::Value> const& args)
	{
		(void)extra_ctor_context;
		return create_X<Traits>(args);
	};

	Z extra_dtor_context;
	auto const X_dtor = [extra_dtor_context](v8::Isolate*, typename Traits::template object_pointer_type<X> const& obj)
	{
		(void)extra_dtor_context;
		Traits::destroy(obj);
	};

	v8pp::class_<X, Traits> X_class(isolate, X_dtor);
	X_class.ctor(&create_X<Traits>)
		.template ctor<v8::FunctionCallbackInfo<v8::Value> const&>(X_ctor)
		.const_("konst", 99)
		.var("var", &X::var)
		.property("rprop", &X::get)
		.property("wprop", &X::get, &X::set)
		.property("wprop2", static_cast<x_prop_get>(&X::prop), static_cast<x_prop_set>(&X::prop))
		.property(
			"prop", [](X const& x) mutable { return x.var; }, [](X& x, int n) { x.var = n; })
		.property(
			"prop2", [](X const& x) { return x.var; }, [](X& x, int n) mutable { x.var = n; })
		.property("rprop_external1", &external_get1)
		.property("rprop_external2", &external_get2)
		.property("wprop_external1", &external_get1, &external_set1)
		.property("wprop_external2", &external_get2, &external_set2)
#if V8_MAJOR_VERSION < 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION < 9)
		// Direct PropertyCallbackInfo getters/setters require SetAccessor,
		// which was removed in V8 12.9 (crbug.com/336325111)
		.property("rprop_direct", &get_rprop_direct<Traits>)
		.property("rprop_external3", &external_get3)
		.property("wprop_external3", &external_get3, &external_set3)
#endif
		.function("fun1", &X::fun1)
		.function("fun2", &X::fun2)
		.function("fun3", &X::fun3)
		.function("fun4", &X::fun4)
		.function("static_fun", &X::static_fun)
		.function("static_lambda", [](int x) { return x + 3; })
		.function("extern_fun", &extern_fun<Traits>)
		.function("toJSON", &X::to_json)
		// static_ materializes the constructor, so finish the template first.
		.static_("my_static_var", 1)
		.static_("my_static_const_var", 42, true);

	static_assert(std::is_move_constructible_v<decltype(X_class)>);
	static_assert(!std::is_move_assignable_v<decltype(X_class)>);
	static_assert(!std::is_copy_assignable_v<decltype(X_class)>);
	static_assert(!std::is_copy_constructible_v<decltype(X_class)>);

	v8pp::class_<Y, Traits> Y_class(isolate);
	Y_class.template inherit<X>().template ctor<int>().function("useX", &Y::useX).function("useX_ptr", &Y::useX_ptr<Traits>);

	auto Y_class_find = v8pp::class_<Y, Traits>::extend(isolate);
	Y_class_find.function("toJSON",
		[](const v8::FunctionCallbackInfo<v8::Value>& args)
		{
			bool const with_functions = true;
			args.GetReturnValue().Set(v8pp::json_object(args.GetIsolate(), args.This(), with_functions));
		});

	check_ex<std::runtime_error>("already wrapped class X", [isolate]() { v8pp::class_<X, Traits> X_class(isolate); });
	check_ex<std::runtime_error>("already inherited class X", [&Y_class]() { Y_class.template inherit<X>(); });
	check_ex<std::runtime_error>("unwrapped class Z", [isolate]() { v8pp::class_<Z, Traits>::find_object(isolate, nullptr); });

	context.class_("X", X_class).class_("Y", Y_class);

	check_eq("C++ exception from X ctor",
		run_script<std::string>(context, "ret = ''; try { new X(1, 2); } catch(err) { ret = err.message; } ret"), "C++ exception");
	{
		v8::TryCatch try_catch(context.isolate());
		check("Unhandled C++ exception from X ctor", context.run_script("x = new X(1, 2); x").IsEmpty());
	}
	check_eq("V8 exception from X ctor",
		run_script<std::string>(context, "ret = ''; try { new X(1, 2, 3); } catch(err) { ret = err.message; } ret"), "JS exception");
	{
		v8::TryCatch try_catch(context.isolate());
		check("Unhandled V8 exception from X ctor", context.run_script("x = new X(1, 2, 3); x").IsEmpty());
	}

	check_eq("X object", run_script<int>(context, "x = new X(); x.var += x.konst"), 100);
	check_eq("X::rprop", run_script<int>(context, "x = new X(); x.rprop"), 1);
	check_eq("X::wprop", run_script<int>(context, "x = new X(); ++x.wprop"), 2);
	check_eq("X::wprop2", run_script<int>(context, "x = new X(); ++x.wprop2"), 2);
	check_eq("X::prop", run_script<int>(context, "x = new X(); x.prop += 2"), 3);
	check_eq("X::prop2", run_script<int>(context, "x = new X(); x.prop2 += 3"), 4);
	check_eq("X::rprop_external1", run_script<int>(context, "x = new X(); x.rprop_external1"), 1);
	check_eq("X::rprop_external2", run_script<int>(context, "x = new X(); x.rprop_external2"), 1);
	check_eq("X::wprop_external1", run_script<int>(context, "x = new X(); ++x.wprop_external1; x.wprop_external1"), 2);
	check_eq("X::wprop_external2", run_script<int>(context, "x = new X(); ++x.wprop_external2; x.wprop_external2"), 2);
#if V8_MAJOR_VERSION < 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION < 9)
	check_eq("X::rprop_direct", run_script<int>(context, "x = new X(); x.rprop_direct"), 1);
	check_eq("X::rprop_external3", run_script<int>(context, "x = new X(); x.rprop_external3"), 1);
	check_eq("X::wprop_external3", run_script<int>(context, "x = new X(); ++x.wprop_external3; x.wprop_external3"), 2);
#endif
	check_eq("X::fun1(1)", run_script<int>(context, "x = new X(); x.fun1(1)"), 2);
	check_eq("X::fun2(2)", run_script<float>(context, "x = new X(); x.fun2(2)"), 3);
	check_eq("X::fun3(str)", run_script<std::string>(context, "x = new X(); x.fun3('str')"), "str1");
	check_eq("X::fun4([foo, bar])", run_script<std::vector<std::string>>(context, "x = new X(); x.fun4(['foo', 'bar'])"),
		std::vector<std::string>{ { "foo", "bar", "1" } });
	check_eq("X::static_fun(1)", run_script<int>(context, "X.static_fun(1)"), 1);
	check_eq("X::static_lambda(1)", run_script<int>(context, "X.static_lambda(1)"), 4);
	check_eq("X::extern_fun(5)", run_script<int>(context, "x = new X(); x.extern_fun(5)"), 6);
	check_eq("X::extern_fun(6)", run_script<int>(context, "X.extern_fun(6)"), 6);
	check_eq("X::my_static_const_var", run_script<int>(context, "X.my_static_const_var"), 42);
	check_eq("X::my_static_const_var after assign", run_script<int>(context, "X.my_static_const_var = 123; X.my_static_const_var"), 42);
	check_eq("X::my_static_var", run_script<int>(context, "X.my_static_var"), 1);
	check_eq("X::my_static_var after assign", run_script<int>(context, "X.my_static_var = 123; X.my_static_var"), 123);

	check_ex<std::runtime_error>(
		"call method with invalid instance", [&context]() { run_script<int>(context, "x = new X(); f = x.fun1; f(1)"); });

	// Crash safety: method call on plain object via .call() should throw JS error, not crash
	check_eq("method call on plain object via .call()",
		run_script<std::string>(context, "try { x = new X(); x.fun1.call({}, 1); 'no error'; } catch(e) { 'caught'; }"), "caught");

#if V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)
	check("X prototype has native getter and setter descriptors", run_script<bool>(context, R"(
		x = new X(7);
		var readDescriptor = Object.getOwnPropertyDescriptor(X.prototype, 'rprop');
		var writeDescriptor = Object.getOwnPropertyDescriptor(X.prototype, 'wprop');
		!!readDescriptor && typeof readDescriptor.get === 'function' &&
		!!writeDescriptor && typeof writeDescriptor.set === 'function';
	)"));
	auto counted_x = v8pp::class_<X, Traits>::unwrap_object(isolate, context.run_script("x"));
	check("X descriptor control has a registered receiver", bool(counted_x));
	check_eq("descriptor lookup does not call the getter", counted_x->getter_calls, 0);
	check_eq("prototype getter called on a genuine X", run_script<int>(context, "readDescriptor.get.call(x)"), 7);
	check("prototype setter called on a genuine X", run_script<bool>(context, "writeDescriptor.set.call(x, 9) === undefined"));
	check_eq("prototype setter writes to the native X", counted_x->var, 9);
	check_eq("prototype getter dispatch count", counted_x->getter_calls, 1);
	check_eq("prototype setter dispatch count", counted_x->setter_calls, 1);

	check_eq("property read on non-wrapped object",
		run_script<std::string>(context, "try { readDescriptor.get.call({}); 'no error'; } catch(e) { 'caught'; }"), "caught");

	check_eq("property write on non-wrapped object",
		run_script<std::string>(context, "try { writeDescriptor.set.call({}, 42); 'no error'; } catch(e) { 'caught'; }"), "caught");
#endif

	// Crash safety: deep prototype chain beyond depth limit should not hang
	check_eq("deep prototype chain beyond depth limit",
		run_script<std::string>(context,
			"var obj = {};"
			"for (var i = 0; i < 20; i++) { obj = Object.create(obj); }"
			"try { var x = new X(); x.fun1.call(obj, 1); 'no error'; } catch(e) { 'caught'; }"),
		"caught");

	// Crash safety: normal direct unwrap (fast path) still works
	check_eq("direct unwrap fast path", run_script<int>(context, "x = new X(3); x.fun1(1)"), 4);

	// Crash safety: inheritance chain unwrap still works
	check_eq("inheritance unwrap", run_script<int>(context, "y = new Y(5); y.fun1(10)"), 15);

	check_eq("JSON.stringify(X)", run_script<std::string>(context, "JSON.stringify({'obj': new X(10), 'arr': [new X(11), new X(12)] })"),
		R"({"obj":{"key":"obj","var":10},"arr":[{"key":"0","var":11},{"key":"1","var":12}]})");

	// Use order-independent comparison since V8 property enumeration order
	// on prototype templates varies across V8 versions
	check_eq("JSON.stringify(Y)",
		run_script<bool>(context,
			R"(
			(function() {
				var s = JSON.stringify({'obj': new Y(10), 'arr': [new Y(11), new Y(12)]});
				var r = JSON.parse(s);
				var props = ['rprop','wprop','wprop2','prop','prop2',
					'rprop_external1','rprop_external2',
					'wprop_external1','wprop_external2')"
#if V8_MAJOR_VERSION < 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION < 9)
			R"(,'rprop_direct','rprop_external3','wprop_external3')"
#endif
			R"(];
				var fns = ['fun1','fun2','fun3','fun4','static_fun','static_lambda',
					'extern_fun','useX','useX_ptr','toJSON'];
				function check(o, v) {
					if (o['var'] !== v || o.konst !== 99) return false;
					for (var i = 0; i < props.length; i++)
						if (o[props[i]] !== v) return false;
					for (var i = 0; i < fns.length; i++)
						if (typeof o[fns[i]] !== 'string' || o[fns[i]].indexOf('native code') < 0) return false;
					return Object.keys(o).length === (2 + props.length + fns.length);
				}
				return check(r.obj, 10) && check(r.arr[0], 11) && check(r.arr[1], 12)
					&& r.arr.length === 2;
			})()
		)"),
		true);

	check_eq("Y object", run_script<int>(context, "y = new Y(-100); y.konst + y.var"), -1);

	auto y1 = Traits::template create<Y>(-1);

	v8::Local<v8::Object> y1_obj = v8pp::class_<Y, Traits>::reference_external(context.isolate(), y1);
	check("y1", v8pp::from_v8<decltype(y1)>(isolate, y1_obj) == y1);
	check("y1_obj", v8pp::to_v8(isolate, y1) == y1_obj);

	auto y2 = Traits::template create<Y>(-2);
	v8::Local<v8::Object> y2_obj = v8pp::class_<Y, Traits>::import_external(context.isolate(), y2);
	check("y2", v8pp::from_v8<decltype(y2)>(isolate, y2_obj) == y2);
	check("y2_obj", v8pp::to_v8(isolate, y2) == y2_obj);

	v8::Local<v8::Object> y3_obj = v8pp::class_<Y, Traits>::create_object(context.isolate(), -3);
	auto y3 = v8pp::class_<Y, Traits>::unwrap_object(isolate, y3_obj);
	check("y3", v8pp::from_v8<decltype(y3)>(isolate, y3_obj) == y3);
	check("y3_obj", v8pp::to_v8(isolate, y3) == y3_obj);
	check_eq("y3.var", y3->var, -3);

	run_script<int>(context, "x = new X; for (i = 0; i < 10; ++i) { y = new Y(i); y.useX(x); y.useX_ptr(x); }");
	check_eq("Y count", Y::instance_count, 14 + 4); // 14 + y + y1 + y2 + y3 (14 includes extra Y from unwrap test)
	run_script<int>(context, "y = null; 0");

	v8pp::class_<Y, Traits>::unreference_external(isolate, y1);
	check("unref y1", !v8pp::from_v8<decltype(y1)>(isolate, y1_obj));
	check("unref y1_obj", v8pp::to_v8(isolate, y1).IsEmpty());
	y1_obj.Clear();
	check("y1 remains unreferenced", v8pp::to_v8(isolate, y1).IsEmpty());

	v8pp::class_<Y, Traits>::destroy_object(isolate, y2);
	check("unref y2", !v8pp::from_v8<decltype(y2)>(isolate, y2_obj));
	check("unref y2_obj", v8pp::to_v8(isolate, y2).IsEmpty());
	y2_obj.Clear();

	v8pp::class_<Y, Traits>::destroy_object(isolate, y3);
	check("unref y3", !v8pp::from_v8<decltype(y3)>(isolate, y3_obj));
	check("unref y3_obj", v8pp::to_v8(isolate, y3).IsEmpty());
	y3_obj.Clear();

	context.isolate()->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
	v8pp::detail::drain_native_destructions(isolate);

	bool constexpr use_shared_ptr = std::same_as<Traits, v8pp::shared_ptr_traits>;

	check_eq("Y count after GC", Y::instance_count,
		1 + 2 * use_shared_ptr); // y1 + (y2 + y3 when use_shared_ptr)

	y1_obj = v8pp::class_<Y, Traits>::reference_external(context.isolate(), y1);

	check_eq("Y count before class_<Y>::destroy", Y::instance_count,
		1 + 2 * use_shared_ptr); // y1 + (y2 + y3 when use_shared_ptr)
	v8pp::class_<Y, Traits>::destroy(isolate);
	check_eq("Y count after class_<Y>::destroy", Y::instance_count,
		1 + 2 * use_shared_ptr); // y1 + (y2 + y3 when use_shared_ptr)
	Traits::destroy(y1);
}

template<typename Traits>
void test_multiple_inheritance()
{
	struct A
	{
		char a = 'A';
		int x;
		A() : x(1) {}
		int f() { return x; }
		void set_f(int v) { x = v; }

		int z() const { return x; }
	};

	struct B
	{
		char b = 'B';
		int const id = 17;
		int x;
		B() : x(2) {}
		int g() { return x; }
		void set_g(int v) { x = v; }

		int z() const { return x; }
	};

	struct C
		: A
		, B
	{
		int x;
		C() : x(3) {}
		int h() { return x; }
		void set_h(int v) { x = v; }

		int z() const { return x; }
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<B, Traits> B_class(isolate);
	B_class.var("xB", &B::x)
		.var("idB", &B::id, v8::SideEffectType::kHasNoSideEffect)
		.function("zB", &B::z)
		.function("g", &B::g)
		.const_property("initialB", &B::x);

	v8pp::class_<C, Traits> C_class(isolate);
	C_class.template inherit<B>()
		.template ctor<>()
		.var("xA", &A::x)
		.var("xC", &C::x)

		.function("zA", &A::z)
		.function("zC", &C::z)

		.function("f", &A::f)
		.function("h", &C::h)

		.property("rF", &C::f)
		.property("rG", &C::g)
		.property("rH", &C::h)

		.property("F", &C::f, &C::set_f)
		.property("G", &C::g, &C::set_g)
		.property("H", &C::h, &C::set_h);

	context.class_("C", C_class);
	check_eq("get attributes", run_script<int>(context, "c = new C(); c.xA + c.xB + c.xC"), 1 + 2 + 3);
	check_eq("set attributes", run_script<int>(context, "c = new C(); c.xA = 10; c.xB = 20; c.xC = 30; c.xA + c.xB + c.xC"), 10 + 20 + 30);

	check_eq("functions", run_script<int>(context, "c = new C(); c.f() + c.g() + c.h()"), 1 + 2 + 3);
	check_eq("z functions", run_script<int>(context, "c = new C(); c.zA() + c.zB() + c.zC()"), 1 + 2 + 3);

	check_eq("rproperties", run_script<int>(context, "c = new C(); c.rF + c.rG + c.rH"), 1 + 2 + 3);
	check_eq("rwproperties", run_script<int>(context, "c = new C(); c.F = 100; c.G = 200; c.H = 300; c.F + c.G + c.H"), 100 + 200 + 300);

	struct D : C
	{
	};
	using Binding = v8pp::class_<D, Traits>;
	Binding D_class(isolate);
	D_class.template inherit<C>();
	auto const wrapper = Binding::create_object(isolate);
	context.value("d", wrapper);
	check("indirect base adjustment for constants, fields and methods",
		run_script<bool>(context, "d.xB = 42; d.initialB === 2 && d.g() === 42 && d.xA === 1 && d.xC === 3"));
	check("an inherited const field rejects strict writes while the mutable field stays live", run_script<bool>(context, R"(
		"use strict";
		(() => {
			if (d.idB !== 17 || Object.prototype.hasOwnProperty.call(d, "idB")) return false;
			try { d.idB = 9; } catch (e) {
				return e instanceof TypeError && d.idB === 17 && d.xB === 42 &&
					!Object.prototype.hasOwnProperty.call(d, "idB");
			}
			return false;
		})()
	)"));
#if V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)
	check("the const field is an enumerable, non-configurable getter without a setter", run_script<bool>(context, R"(
		(() => {
			for (let p = Object.getPrototypeOf(d); p; p = Object.getPrototypeOf(p)) {
				const desc = Object.getOwnPropertyDescriptor(p, "idB");
				if (desc) return typeof desc.get === "function" && desc.set === undefined && desc.enumerable && !desc.configurable;
			}
			return false;
		})()
	)"));
#endif
	auto derived = Binding::unwrap_object(isolate, wrapper);
	auto base = v8pp::class_<B, Traits>::unwrap_object(isolate, wrapper);
	check("unwrapping preserves the adjusted base address", derived && base && &*base == static_cast<B*>(&*derived));
	Binding::destroy_object(isolate, derived);
	check("retiring a derived wrapper invalidates inherited receivers", !v8pp::class_<B, Traits>::unwrap_object(isolate, wrapper));
	check("a const field still needs a live receiver, while a snapshot survives", run_script<bool>(context, R"(
		(() => { try { void d.idB; } catch (e) { return e instanceof Error && d.initialB === 2; } return false; })()
	)"));
	if constexpr (std::same_as<Traits, v8pp::shared_ptr_traits>)
	{
		std::weak_ptr<D> const lifetime = derived;
		derived.reset();
		check("the base alias keeps the derived object alive", !lifetime.expired() && base->x == 42);
		base.reset();
		check("releasing the last base alias releases the derived owner", lifetime.expired());
	}
}

template<typename Traits>
void test_const_instance_in_module()
{
	struct X
	{
		int f(int x) { return x; }
		static typename Traits::template object_pointer_type<X> xconst()
		{
			static auto const xconst_ = Traits::template create<X>();
			return xconst_;
		}
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<X, Traits> X_class(isolate);
	X_class.function("f", &X::f);

	v8pp::module api(isolate);
	api.class_("X", X_class);
	api.property("xconst", &X::xconst);

	X_class.reference_external(isolate, X::xconst());

	context.module("api", api);
	check_eq("xconst.f()", run_script<int>(context, "api.xconst.f(1)"), 1);
}

template<typename Traits>
void test_auto_wrap_objects()
{
	struct X
	{
		int x;
		explicit X(int x) : x(x) {}
		int get_x() const { return x; }
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<X, Traits> X_class(isolate);
	X_class.template ctor<int>().auto_wrap_objects(true).property("x", &X::get_x);

	auto f = [](int x)
	{
		return X(x);
	};

	context.class_("X", X_class);
	context.function<decltype(f), Traits>("f", std::move(f));
	check_eq("return X object", run_script<int>(context, "obj = f(123); obj.x"), 123);
}

template<typename Traits>
void test_ctor_factory_defaults()
{
	struct Widget
	{
		int width;
		int height;
		std::string label;

		Widget(int w, int h, std::string l) : width(w), height(h), label(std::move(l)) {}
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	// Factory function that returns the right pointer type
	auto make_widget = [](int w, int h, std::string label) -> typename Traits::template object_pointer_type<Widget>
	{
		return Traits::template create<Widget>(w, h, std::move(label));
	};

	v8pp::class_<Widget, Traits> widget_class(isolate);
	widget_class.ctor(make_widget, v8pp::defaults(100, 200, std::string("untitled")))
		.var("width", &Widget::width)
		.var("height", &Widget::height)
		.var("label", &Widget::label);

	context.class_("Widget", widget_class);

	// All defaults
	check_eq("ctor factory+defaults: 0 args width", run_script<int>(context, "w = new Widget(); w.width"), 100);
	check_eq("ctor factory+defaults: 0 args height", run_script<int>(context, "w.height"), 200);
	check_eq("ctor factory+defaults: 0 args label", run_script<std::string>(context, "w.label"), "untitled");

	// Partial defaults
	check_eq("ctor factory+defaults: 1 arg", run_script<int>(context, "w = new Widget(50); w.width"), 50);
	check_eq("ctor factory+defaults: 1 arg height default", run_script<int>(context, "w.height"), 200);

	// Two args
	check_eq("ctor factory+defaults: 2 args", run_script<int>(context, "w = new Widget(10, 20); w.width + w.height"), 30);
	check_eq("ctor factory+defaults: 2 args label default", run_script<std::string>(context, "w.label"), "untitled");

	// All args
	check_eq("ctor factory+defaults: all args", run_script<std::string>(context, "w = new Widget(1, 2, 'hello'); w.label"), "hello");
}

template<typename Traits>
void test_ctor_multi_dispatch()
{
	struct Shape
	{
		int kind; // 0 = default, 1 = from radius, 2 = from w,h
		int a, b;

		Shape() : kind(0), a(0), b(0) {}
		Shape(int radius) : kind(1), a(radius), b(radius) {}
		Shape(int w, int h) : kind(2), a(w), b(h) {}
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	auto make_default = []() -> typename Traits::template object_pointer_type<Shape>
	{
		return Traits::template create<Shape>();
	};

	auto make_circle = [](int radius) -> typename Traits::template object_pointer_type<Shape>
	{
		return Traits::template create<Shape>(radius);
	};

	auto make_rect = [](int w, int h) -> typename Traits::template object_pointer_type<Shape>
	{
		return Traits::template create<Shape>(w, h);
	};

	v8pp::class_<Shape, Traits> shape_class(isolate);
	shape_class.ctor(make_default, make_circle, make_rect).var("kind", &Shape::kind).var("a", &Shape::a).var("b", &Shape::b);

	context.class_("Shape", shape_class);

	// 0 args → make_default
	check_eq("ctor multi-dispatch: 0 args", run_script<int>(context, "s = new Shape(); s.kind"), 0);

	// 1 arg → make_circle
	check_eq("ctor multi-dispatch: 1 arg kind", run_script<int>(context, "s = new Shape(5); s.kind"), 1);
	check_eq("ctor multi-dispatch: 1 arg radius", run_script<int>(context, "s.a"), 5);

	// 2 args → make_rect
	check_eq("ctor multi-dispatch: 2 args kind", run_script<int>(context, "s = new Shape(10, 20); s.kind"), 2);
	check_eq("ctor multi-dispatch: 2 args w+h", run_script<int>(context, "s.a + s.b"), 30);

	// No match → error
	check_eq("ctor multi-dispatch: no match",
		run_script<std::string>(context, "try { new Shape(1,2,3); 'no error'; } catch(e) { 'caught'; }"), "caught");
}

template<typename Traits>
void test_ctor_multi_dispatch_with_defaults()
{
	struct Config
	{
		int mode;
		std::string name;

		Config() : mode(0), name("default") {}
		Config(int m, std::string n) : mode(m), name(std::move(n)) {}
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	auto make_default = []() -> typename Traits::template object_pointer_type<Config>
	{
		return Traits::template create<Config>();
	};

	auto make_full = [](int m, std::string n) -> typename Traits::template object_pointer_type<Config>
	{
		return Traits::template create<Config>(m, std::move(n));
	};

	v8pp::class_<Config, Traits> config_class(isolate);
	config_class.ctor(make_default, v8pp::with_defaults(make_full, v8pp::defaults(42, std::string("auto"))))
		.var("mode", &Config::mode)
		.var("name", &Config::name);

	context.class_("Config", config_class);

	// 0 args → make_default (exact match wins over make_full with all defaults)
	check_eq("ctor multi+defaults: 0 args", run_script<int>(context, "c = new Config(); c.mode"), 0);

	// 1 arg → make_full with 1 default
	check_eq("ctor multi+defaults: 1 arg mode", run_script<int>(context, "c = new Config(7); c.mode"), 7);
	check_eq("ctor multi+defaults: 1 arg name default", run_script<std::string>(context, "c.name"), "auto");

	// 2 args → make_full with no defaults
	check_eq("ctor multi+defaults: 2 args", run_script<std::string>(context, "c = new Config(99, 'custom'); c.name"), "custom");
}

template<typename Traits>
void test_failed_ctor_factory()
{
	struct Item
	{
		int value;
		explicit Item(int value) : value(value) {}
	};

	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	using item_class = v8pp::class_<Item, Traits>;

	auto factory = [](v8::FunctionCallbackInfo<v8::Value> const& args) -> typename item_class::object_pointer_type
	{
		if (!args.Length())
		{
			return {};
		}
		if (args[0]->IsObject())
		{
			args.GetIsolate()->ThrowException(args[0]);
			return {};
		}
		return Traits::template create<Item>(v8pp::from_v8<int>(args.GetIsolate(), args[0]));
	};

	item_class binding(isolate);
	binding.ctor(factory).var("value", &Item::value);
	context.class_("Item", binding);

	check("null constructor fails consistently", run_script<bool>(context, R"(
		(() => {
			for (let i = 0; i < 3; ++i) {
				try { new Item(); return false; }
				catch (error) { if (error.message !== 'wrapped nullptr') return false; }
			}
			return true;
		})()
	)"));
	check("failed constructor does not register nullptr",
		item_class::find_object(isolate, typename item_class::object_const_pointer_type{}).IsEmpty());
	check("repeated constructor failure preserves exception identity", run_script<bool>(context, R"(
		(() => {
			const original = { message: 'original constructor failure' };
			for (let i = 0; i < 3; ++i) {
				try { new Item(original); return false; }
				catch (error) { if (error !== original) return false; }
			}
			return true;
		})()
	)"));
	check("throwing constructor does not register nullptr",
		item_class::find_object(isolate, typename item_class::object_const_pointer_type{}).IsEmpty());
	check_eq("valid construction after failed factories", run_script<int>(context, "new Item(42).value"), 42);
}

template<typename Traits>
void test_dispatch_regressions()
{
	struct Item
	{
		int value;
		explicit Item(int value) : value(value) {}
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	using Pointer = typename Traits::template object_pointer_type<Item>;
	v8pp::class_<Item, Traits> binding(isolate);
	binding.ctor([count = 0](int) mutable -> Pointer { return Traits::template create<Item>(++count); }, v8pp::defaults(0))
		.var("value", &Item::value);
	context.class_("DispatchItem", binding);
	check_eq("typed factory retains mutable state", run_script<int>(context, "new DispatchItem(); new DispatchItem().value"), 2);

	binding.ctor(v8pp::with_defaults([count = 0](int value) mutable -> Pointer { return Traits::template create<Item>(value + ++count); },
					 v8pp::defaults(10)),
		[](int, int) -> Pointer { return Traits::template create<Item>(-1); });
	check_eq("constructor overload uses explicit undefined default", run_script<int>(context, "new DispatchItem(undefined).value"), 11);
	check_eq("constructor overload retains mutable state", run_script<int>(context, "new DispatchItem().value"), 12);

	int fallback_calls = 0;
	binding.ctor(
		[](int value) -> Pointer
		{
			if (value == 1)
			{
				throw std::runtime_error("selected constructor failure");
			}
			return Traits::template create<Item>(value);
		},
		[&fallback_calls](double) -> Pointer
		{
			++fallback_calls;
			return Traits::template create<Item>(-1);
		});
	check_eq("selected constructor failure propagates",
		run_script<std::string>(context, "try { new DispatchItem(1); 'missing'; } catch (e) { e.message; }"),
		"selected constructor failure");
	check_eq("constructor body failure prevents fallback", fallback_calls, 0);
	check_eq("the same constructor still accepts valid input", run_script<int>(context, "new DispatchItem(42).value"), 42);

	binding.ctor([](std::string const&) -> Pointer { return Traits::template create<Item>(1); }, v8pp::defaults());
	check("typed constructor preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { new DispatchItem({ toString() { throw original; } }); }
		catch (e) { return e === original; } return false; })()
	)"));
	binding.ctor([](std::string const&) -> Pointer { return Traits::template create<Item>(1); },
		[&fallback_calls](v8::Local<v8::Value>) -> Pointer
		{
			++fallback_calls;
			return Traits::template create<Item>(2);
		});
	check("overloaded constructor preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { new DispatchItem({ toString() { throw original; } }); }
		catch (e) { return e === original; } return false; })()
	)"));
	check_eq("constructor conversion exception prevents fallback", fallback_calls, 0);
}

void test_static_isolate_property()
{
	struct Item
	{
		std::string text;
	};
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	int value = 0;
	v8pp::class_<Item> binding(isolate);
	binding.ctor<>()
		.property(
			"value", [&value](v8::Isolate*) { return value; }, [&value](v8::Isolate*, int next) { value = next; })
		.var("text", &Item::text)
		.property("converted", []() { return std::string{}; }, [](std::string const&) {});
	context.class_("StaticPropertyItem", binding);
	check_eq("static isolate-aware property setter converts its value",
		run_script<int>(
			context, "var staticPropertyItem = new StaticPropertyItem(); staticPropertyItem.value = 42; staticPropertyItem.value"),
		42);
	check("class member setter preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { staticPropertyItem.text = { toString() { throw original; } }; }
		catch (e) { return e === original; } return false; })()
	)"));
	check("class property setter preserves original conversion exception", run_script<bool>(context, R"(
		(() => { const original = {}; try { staticPropertyItem.converted = { toString() { throw original; } }; }
		catch (e) { return e === original; } return false; })()
	)"));
}

template<typename Traits>
void test_retired_receiver()
{
	struct Item
	{
		int reads = 0;
		int get() { return ++reads; }
	};
	using Binding = v8pp::class_<Item, Traits>;
	using Pointer = typename Traits::template object_pointer_type<Item>;

	auto native = std::make_shared<Item>();
	Pointer ptr;
	if constexpr (std::same_as<Traits, v8pp::raw_ptr_traits>)
	{
		ptr = native.get();
	}
	else
	{
		ptr = native;
	}
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	Binding first(isolate);
	first.function("get", &Item::get);
	context.value("old", Binding::reference_external(isolate, ptr));
	check_eq("host-created receiver reaches the native getter", run_script<int>(context, "old.get()"), 1);
	Binding::unreference_external(isolate, ptr);
	context.value("live", Binding::reference_external(isolate, ptr));
	check("native address reuse does not reactivate the old wrapper", run_script<bool>(context, R"(
		function rejectsOld() {
			Object.setPrototypeOf(old, live);
			try { live.get.call(old); } catch (error) { return error instanceof Error; }
			return false;
		}
		rejectsOld()
	)"));
	check_eq("retired wrapper cannot dispatch through a live prototype", native->reads, 1);
	check_eq("fresh registration accepts a plain delegate", run_script<int>(context, "Object.create(live).get()"), 2);

	v8pp::cleanup(isolate);
	Binding second(isolate);
	second.function("get", &Item::get);
	context.value("live", Binding::reference_external(isolate, ptr));
	check("retained wrapper still stops delegation after reset", run_script<bool>(context, "rejectsOld()"));
	check_eq("old wrapper cannot dispatch in a fresh binding generation", native->reads, 2);
	check_eq("fresh generation still dispatches on a genuine wrapper", run_script<int>(context, "live.get()"), 3);
}

template<typename Traits>
void test_receiver_retired_during_conversion()
{
	struct Item
	{
		std::string text = "original";
		std::string const& get() const { return text; }
		void set(std::string const& value) { text = value; }
	};
	using Binding = v8pp::class_<Item, Traits>;
	auto owner = std::make_shared<Item>();
	typename Binding::object_pointer_type ptr;
	if constexpr (std::same_as<Traits, v8pp::raw_ptr_traits>)
	{
		ptr = owner.get();
	}
	else
	{
		ptr = owner;
	}
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate);
	binding.var("field", &Item::text)
		.property("property", &Item::get, &Item::set)
		.function("set", &Item::set)
		.function("defaulted", &Item::set, v8pp::defaults("default"))
		.function("overloaded", &Item::set, [](int) {})
		.to_primitive([](Item const& item, std::string_view) { return item.text; });
	context.value("item", Binding::reference_external(isolate, ptr));
	context.function("replace",
		[isolate, ptr]
		{
			Binding::unreference_external(isolate, ptr);
			return Binding::reference_external(isolate, ptr);
		});
	check("conversion must not resume on a retired receiver, even after address reuse", run_script<bool>(context, R"(
		[
			(obj, input) => obj.field = input,
			(obj, input) => obj.property = input,
			(obj, input) => obj.set(input),
			(obj, input) => obj.defaulted(input),
			(obj, input) => obj.overloaded(input),
			(obj, input) => obj[Symbol.toPrimitive](input)
		].every((invoke, index) => {
			const target = index < 2 ? item : Object.create(item);
			const input = { toString() {
				item = replace();
				if (index >= 2) Object.setPrototypeOf(target, item);
				return "changed";
			} };
			try { invoke(target, input); } catch (e) {
				return e instanceof Error && item.field === "original";
			}
			return false;
		})
	)"));
	check_eq("no retired setter reached the borrowed object", owner->text, "original");
	Binding::unreference_external(isolate, ptr);
}

template<typename Traits>
void test_reentrant_native_destruction()
{
	struct Item
	{
		std::function<int()> on_retire;
		int retire() { return on_retire(); }
		int get() const { return 7; }
	};
	using Binding = v8pp::class_<Item, Traits>;
	using Pointer = typename Traits::template object_pointer_type<Item>;

	int destructions = 0;
	bool destructor_saw_retired = false;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate,
		[&](v8::Isolate*, Pointer const& ptr)
		{
			++destructions;
			destructor_saw_retired = run_script<bool>(context, R"(
				(() => { try { item.get(); } catch (error) { return error instanceof Error; } return false; })()
			)");
			Traits::destroy(ptr);
		});
	binding.function("retire", &Item::retire).function("get", &Item::get);
	auto item = Traits::template create<Item>();
	item->on_retire = [&]
	{
		Binding::destroy_object(isolate, item);
		return destructions;
	};
	context.value("item", Binding::import_external(isolate, item));
	check_eq("retirement waits for the active method", run_script<int>(context, "item.retire()"), 0);
	check_eq("retired object's native destructor runs once", destructions, 1);
	check("native destructor can reenter JS after retirement", destructor_saw_retired);
}

template<typename Traits>
void test_retired_constructor_arguments()
{
	struct Item
	{
		explicit Item(std::string const&) {}
	};
	using Binding = v8pp::class_<Item, Traits>;
	int releases = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	context.function("retireConstructor", [isolate] { Binding::destroy(isolate); });
	auto verify = [&](auto configure)
	{
		Binding binding(isolate,
			[&releases](v8::Isolate*, typename Binding::object_pointer_type const& ptr)
			{
				++releases;
				Traits::destroy(ptr);
			});
		configure(binding);
		context.class_("Item", binding);
		check("constructor retired by argument conversion throws", run_script<bool>(context, R"(
			(() => {
				try { new Item({ toString() { retireConstructor(); return "converted"; } }); }
				catch (error) { return error instanceof Error && error.message.includes("retired"); }
				return false;
			})()
		)"));
		check_eq("retired constructor never creates an object", releases, 0);
	};
	auto create = [](std::string const& value)
	{
		return Traits::template create<Item>(value);
	};
	verify([](Binding& binding) { binding.template ctor<std::string>(); });
	verify([](Binding& binding) { binding.template ctor<std::string>(v8pp::defaults("default")); });
	verify([create](Binding& binding) { binding.ctor(create, v8pp::defaults("default")); });
	verify([create](Binding& binding) { binding.ctor(create, [] { return Traits::template create<Item>("fallback"); }); });
}

template<typename Traits>
void test_factory_retirement()
{
	struct Item
	{
	};
	using Binding = v8pp::class_<Item, Traits>;
	using Pointer = typename Traits::template object_pointer_type<Item>;

	int destructions = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	for (bool already_registered : { false, true })
	{
		Binding binding(isolate,
			[&](v8::Isolate*, Pointer const& ptr)
			{
				++destructions;
				Traits::destroy(ptr);
			});
		binding.ctor(
			[&](v8::FunctionCallbackInfo<v8::Value> const&)
			{
				auto item = Traits::template create<Item>();
				if (already_registered)
				{
					Binding::import_external(isolate, item);
				}
				Binding::destroy(isolate);
				return item;
			});
		context.class_("RetiredFactory", binding);
		check("factory for a retired class fails with a JS error", run_script<bool>(context, R"(
			(() => { try { new RetiredFactory(); } catch (error) { return error instanceof Error; } return false; })()
		)"));
		check_eq("the retired factory releases its native result once", destructions, already_registered ? 2 : 1);
	}
}

template<typename Traits>
void test_failed_host_wrapper_setup()
{
	struct Item
	{
		explicit Item(int& instances) : instances(instances) { ++instances; }
		Item(Item const& other) : Item(other.instances) {}
		Item& operator=(Item const&) = delete;
		Item(Item&&) = delete;
		Item& operator=(Item&&) = delete;
		~Item() { --instances; }
		int constant() const { throw std::runtime_error("constant unavailable"); }
		int& instances;
	};
	using Binding = v8pp::class_<Item, Traits>;
	using Pointer = typename Traits::template object_pointer_type<Item>;

	int instances = 0;
	int releases = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate,
		[&](v8::Isolate*, Pointer const& ptr)
		{
			++releases;
			Traits::destroy(ptr);
		});
	binding.const_property("constant", &Item::constant).auto_wrap_objects();
	check_ex<std::runtime_error>("failed wrapping of a new host object", [&] { Binding::create_object(isolate, instances); });
	check_eq("host creation rollback releases the native object", instances, 0);
	check_eq("host creation rollback calls its destructor once", releases, 1);

	Item source(instances);
	check_ex<std::runtime_error>("failed wrapping of an automatic clone", [&] { Binding::find_object(isolate, source); });
	check_eq("automatic wrapping rollback releases the clone", instances, 1);
	check_eq("automatic wrapping rollback calls its destructor once", releases, 2);

	auto imported = Traits::template create<Item>(instances);
	check_ex<std::runtime_error>("failed import does not transfer ownership", [&] { Binding::import_external(isolate, imported); });
	check_eq("failed import left the caller's native object alive", instances, 2);
	check_eq("failed import did not run the binding destructor", releases, 2);
	Traits::destroy(imported);
}

template<typename Traits>
void test_host_creation_pending_exception()
{
	struct Item
	{
		Item(v8::Isolate* isolate, v8::Local<v8::Value> error) : isolate(isolate), error(error) {}
		Item(Item const& source) : Item(source.isolate, source.error) { isolate->ThrowException(error); }
		~Item() = default;
		Item& operator=(Item const&) = delete;
		Item(Item&&) = delete;
		Item& operator=(Item&&) = delete;
		v8::Isolate* isolate;
		v8::Local<v8::Value> error;
	};
	using Binding = v8pp::class_<Item, Traits>;
	int releases = 0;
	int publications = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Item source(isolate, v8::Object::New(isolate));
	Binding binding(isolate,
		[&releases](v8::Isolate*, typename Binding::object_pointer_type const& item)
		{
			++releases;
			Traits::destroy(item);
		});
	binding.auto_wrap_objects().const_property("constant", [&publications](Item&) { return ++publications; });
	for (bool clone : { false, true })
	{
		v8::TryCatch caught(isolate);
		auto result = clone ? Binding::find_object(isolate, source) : Binding::create_object(isolate, source);
		check("a failing host constructor returns no wrapper", result.IsEmpty());
		check("a failing host constructor preserves the pending exception", caught.HasCaught() && caught.Exception() == source.error);
	}
	check_eq("host construction and cloning each release the failed result once", releases, 2);
	check_eq("no property runs after a failed host constructor", publications, 0);
}

template<typename Traits>
void test_factory_pending_js_exception()
{
	struct Item
	{
		explicit Item(int& publications) : publications(publications) {}
		int& publications;
		int constant() { return ++publications; }
	};
	using Binding = v8pp::class_<Item, Traits>;
	using Pointer = typename Traits::template object_pointer_type<Item>;

	int releases = 0;
	int publications = 0;
	int fallbacks = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	auto original = v8::Object::New(isolate);
	context.value("factoryError", original);
	Binding binding(isolate,
		[&](v8::Isolate*, Pointer const& ptr)
		{
			++releases;
			Traits::destroy(ptr);
		});
	binding.const_property("setup", &Item::constant);
	auto throw_after_create = [&]
	{
		auto ptr = Traits::template create<Item>(publications);
		isolate->ThrowException(original);
		return ptr;
	};
	binding.ctor([&](v8::FunctionCallbackInfo<v8::Value> const&) { return throw_after_create(); });
	context.class_("PendingFactory", binding);

	auto const verify_error_identity = [&]
	{
		check("failed factory preserves the original JS exception", run_script<bool>(context, R"(
			(() => { try { new PendingFactory(); } catch (error) { return error === factoryError; } return false; })()
		)"));
	};
	verify_error_identity();
	check_eq("ordinary factory releases an unpublished native result", releases, 1);

	binding.ctor(throw_after_create,
		[&](v8::Local<v8::Value>)
		{
			++fallbacks;
			return Traits::template create<Item>(publications);
		});
	verify_error_identity();
	check_eq("overloaded factory releases an unpublished native result", releases, 2);
	check_eq("factory with a pending exception never starts wrapper publication", publications, 0);
	check_eq("factory with a pending exception does not try a fallback", fallbacks, 0);

	binding.ctor([&publications](v8::FunctionCallbackInfo<v8::Value> const&) { return Traits::template create<Item>(publications); });
	binding.const_property("failure",
		[isolate, original](Item&)
		{
			isolate->ThrowException(original);
			return 42;
		});
	verify_error_identity();
	check_eq("a throwing constant getter rolls back publication once", releases, 3);
}

void test_explicit_retirement_error()
{
	struct Item
	{
		int get() const { return 4; }
	};
	using Binding = v8pp::class_<Item>;
	int releases = 0;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding binding(isolate,
		[&](v8::Isolate*, Item* const& ptr)
		{
			++releases;
			delete ptr;
			throw std::runtime_error("native release failed");
		});
	binding.function("get", &Item::get);
	auto* first = new Item;
	context.value("retiredItem", Binding::import_external(isolate, first));
	check_ex<std::runtime_error>(
		"explicit object retirement reports its destructor failure", [&] { Binding::destroy_object(isolate, first); });
	check("explicit retirement stays effective after reporting failure", run_script<bool>(context, R"(
		(() => { try { retiredItem.get(); } catch (error) { return error instanceof Error; } return false; })()
	)"));
	Binding::create_object(isolate);
	check_ex<std::runtime_error>("explicit bulk retirement reports its destructor failure", [&] { Binding::destroy_objects(isolate); });
	Binding::destroy_objects(isolate);
	check_eq("explicitly retired native objects are released once", releases, 2);
}

void test_final_disposal()
{
	struct Item
	{
		int get() const { return 7; }
	};
	struct LateBinding
	{
	};
	int destructions = 0;
	bool rejected_class = false;
	bool rejected_function = false;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8pp::class_<Item> binding(isolate,
		[&](v8::Isolate*, Item* const& ptr)
		{
			++destructions;
			delete ptr;
			try
			{
				v8pp::class_<LateBinding> late(isolate);
			}
			catch (std::runtime_error const&)
			{
				rejected_class = true;
			}
			try
			{
				context.function("functionDuringDisposal", [] { return 1; });
			}
			catch (std::runtime_error const&)
			{
				rejected_function = true;
			}
		});
	binding.function("get", &Item::get);
	context.value("finalItem", v8pp::class_<Item>::create_object(isolate));
	context.function("attemptDispose", [isolate] { v8pp::dispose_bindings(isolate); });
	check("active dispatch rejects final disposal", run_script<bool>(context, R"(
		(() => { try { attemptDispose(); } catch (error) { return error instanceof Error; } return false; })()
	)"));
	check_eq("rejected final disposal preserves existing bindings", run_script<int>(context, "finalItem.get()"), 7);
	check_eq("rejected final disposal preserves existing native objects", destructions, 0);

	v8pp::dispose_bindings(isolate);
	check("native destructor cannot register a class during final disposal", rejected_class);
	check("native destructor cannot register a callable during final disposal", rejected_function);
	check_eq("final disposal runs the destructor once", destructions, 1);
	v8pp::dispose_bindings(isolate);
	check_eq("repeated final disposal leaves the destructor count unchanged", destructions, 1);
}

void test_class_constant_retirement()
{
	struct Item
	{
	};
	using Binding = v8pp::class_<Item>;
	auto context = make_test_context();
	auto* isolate = context.isolate();
	v8::HandleScope scope(isolate);
	Binding prototype(isolate);
	check_ex<std::runtime_error>(
		"a constant cannot be installed on a retired prototype", [&] { prototype.const_("answer", class_constant{ &Binding::destroy }); });
	Binding constructor(isolate);
	context.class_("Item", constructor);
	check_ex<std::runtime_error>("a static property cannot be installed on a retired constructor",
		[&] { constructor.static_("answer", class_constant{ &Binding::destroy }); });
	check("failed static conversion leaves the constructor unchanged", run_script<bool>(context, "!('answer' in Item)"));
}

void test_class()
{
	test_dispatch_regressions<v8pp::raw_ptr_traits>();
	test_dispatch_regressions<v8pp::shared_ptr_traits>();
	test_static_isolate_property();
	test_class_constant_retirement();
	test_class_<v8pp::raw_ptr_traits>();
	check_eq("raw instance count after host teardown", Y::instance_count, 0);
	test_class_<v8pp::shared_ptr_traits>();
	check_eq("shared instance count after host teardown", Y::instance_count, 0);
	test_retired_receiver<v8pp::raw_ptr_traits>();
	test_retired_receiver<v8pp::shared_ptr_traits>();
	test_receiver_retired_during_conversion<v8pp::raw_ptr_traits>();
	test_receiver_retired_during_conversion<v8pp::shared_ptr_traits>();
	test_reentrant_native_destruction<v8pp::raw_ptr_traits>();
	test_reentrant_native_destruction<v8pp::shared_ptr_traits>();
	test_retired_constructor_arguments<v8pp::raw_ptr_traits>();
	test_retired_constructor_arguments<v8pp::shared_ptr_traits>();
	test_factory_retirement<v8pp::raw_ptr_traits>();
	test_factory_retirement<v8pp::shared_ptr_traits>();
	test_failed_host_wrapper_setup<v8pp::raw_ptr_traits>();
	test_failed_host_wrapper_setup<v8pp::shared_ptr_traits>();
	test_host_creation_pending_exception<v8pp::raw_ptr_traits>();
	test_host_creation_pending_exception<v8pp::shared_ptr_traits>();
	test_factory_pending_js_exception<v8pp::raw_ptr_traits>();
	test_factory_pending_js_exception<v8pp::shared_ptr_traits>();
	test_explicit_retirement_error();
	test_final_disposal();

	test_multiple_inheritance<v8pp::raw_ptr_traits>();
	test_multiple_inheritance<v8pp::shared_ptr_traits>();

	test_const_instance_in_module<v8pp::raw_ptr_traits>();
	test_const_instance_in_module<v8pp::shared_ptr_traits>();

	test_auto_wrap_objects<v8pp::raw_ptr_traits>();
	test_auto_wrap_objects<v8pp::shared_ptr_traits>();

	test_ctor_factory_defaults<v8pp::raw_ptr_traits>();
	test_ctor_factory_defaults<v8pp::shared_ptr_traits>();

	test_ctor_multi_dispatch<v8pp::raw_ptr_traits>();
	test_ctor_multi_dispatch<v8pp::shared_ptr_traits>();

	test_ctor_multi_dispatch_with_defaults<v8pp::raw_ptr_traits>();
	test_ctor_multi_dispatch_with_defaults<v8pp::shared_ptr_traits>();

	test_failed_ctor_factory<v8pp::raw_ptr_traits>();
	test_failed_ctor_factory<v8pp::shared_ptr_traits>();
}
