# Wrapping C++ code

V8 library uses `v8::ObjectTemplate` to bind C++ objects into JavaScript
and `v8::FunctionTemplate` to call C++ functions from JavaScript.

## Wrapping C++ functions

To create a new `v8::FunctionTemplate` for an arbitrary C++ function `func`
use `v8pp::wrap_function_template(isolate, func)`.

When a function generated from such a function template is being invoked in
JavaScript, all function arguments will be converted from `v8::Value`s to
corresponding C++ values. Then the C++ function `func` will be called and its
return type would be converted back to `v8::Value`. For the C++ function
that returns `void` a `v8::Undefined` will be returned.

The binding translates a C++ exception into a JavaScript error. If JavaScript
has already thrown during the call, the original exception propagates instead.

Use `v8pp::wrap_function(isolate, name, func)` to create a `v8::Function`.
Pass an empty `std::string_view` for an anonymous function.

```c++
// C++ code
auto f = [](int x) { return x * 2; };

v8::Isolate* isolate = v8::Isolate::GetCurrent();

auto v8_fun = v8pp::wrap_function(isolate, "f", f);
if (!v8pp::set_option(isolate, isolate->GetCurrentContext()->Global(), "v8_fun", v8_fun))
{
	throw std::runtime_error("Could not publish v8_fun");
}
```

```js
// JavaScript code
var r = v8_fun(2); // 4
```

### Opting in to numeric fast calls

Use `wrap_fast_function` for a frequently called, non-reentrant free function.
It must be `noexcept`, take one or two `int32_t` or `uint32_t` arguments and
return one of those types. **The function must never enter V8**, including
indirectly through another callback, allocation on the JavaScript heap,
cleanup or a destructor. Use `context::function` for general callbacks.

```c++
uint32_t next_index(uint32_t index, uint32_t step) noexcept
{
    return index + step;
}

// In the entered context and a live handle scope
auto next = v8pp::wrap_fast_function<&next_index>(ctx.isolate(), "next");
if (!next.IsEmpty())
{
    ctx.value("next", next);
}
```

Registration runs a fixed JavaScript factory in the current context when
the optimized entry is available. Register where JavaScript execution is
allowed and provide the host's usual microtasks scope for `kScoped` isolates.
Registration leaves queued Promise jobs for the host's next checkpoint.
V8 creation failures return an empty handle. Cleanup from an embedder hook
during registration throws `std::runtime_error` before publication.

The resulting function cannot be used with `new`. Its JavaScript adapter
checks arity and types before optimized calls. A revoked callback and
pending native cleanup use checked dispatch. The integer result keeps the
adapter's internal retry signal distinct from every valid return value.

Both entries accept JavaScript numbers and use V8's 32-bit integer conversion.
They bypass `convert<T>` specializations for arguments and results. Use
`wrap_function` or `context::function` when you need custom conversions.

The optimized entry requires native x64, V8 12.9 or later with
`v8-fast-api-calls.h` and indirect handles. Older SDKs and contexts that
disable string code generation keep the checked path. V8 decides when to
optimize. For cold calls or a JIT-disabled isolate the adapter may cost more
than an ordinary binding. Compare warmed calls with
`v8pp_bench --numeric-calls`. Use a separate diagnostic build to check which
entry V8 actually selected.

## Wrapping C++ objects

### v8pp::module

Class `v8pp::module` in a [`v8pp/module.hpp`](../v8pp/module.hpp) header file
is a thin wrapper that constructs a `v8::ObjectTemplate`. This class also has
a constructor to re-use an existing `v8::ObjectTemplate` instance.

The `v8pp::module` class contains functions that allows binding to V8 for other
`v8pp::modules`, C++ functions, lambdas, global variables, and classes wrapped
with `v8pp::class_` template.

The bindings return a reference to the `v8pp::module` for chaining. Keep `x`
alive for as long as JavaScript can access the variable and the lambda capturing it.
Use `module.var("current", std::as_const(x))` to expose a read-only view of `x`.
JavaScript sees later C++ changes, and strict-mode writes throw a `TypeError`.
For pointer variables, const applies to the pointer itself. The pointee can
still change. A C-string pointer must keep pointing to valid, non-null,
null-terminated storage whenever JavaScript reads it.

`var` borrows addressable storage. Do not bind a bit-field or a reference
produced by a conversion that creates temporary storage. For a bit-field,
use a getter such as `.property("mode", [&flags] { return flags.mode; })`
and keep `flags` alive. Const variables always expose reads only, including
proxy types with a const-qualified assignment operator. Use `property` with
an explicit setter to expose writes through such a proxy.

```c++
// C++ code
v8::Isolate* isolate = v8::Isolate::GetCurrent();

int x = 1;
auto fun = [](float a, float b) { return a + b; };

v8pp::module module(isolate), submodule(isolate);

submodule
	.var("x", x)            // bind C++ variable x
	.function("f", fun)     // bind C++ function
	.function("g", [&x](int y) { return x + y; })
	;

module
	.submodule("sub", submodule) // bind submodule
	.const_("PI", 3.1415926);    // bind constant

if (!v8pp::set_option(isolate, isolate->GetCurrentContext()->Global(), "module", module.new_instance()))
{
	throw std::runtime_error("Could not publish module");
}
```

```js
// JavaScript after bindings above

module.sub.x += 2; // x becomes 3 in C++
var y = module.sub.f(module.sub.x, module.PI); // call C++ function fun(3, 3.1415926)
var z = module.sub.g(1); // call C++ anonymous lambda, returns x+1
```


### v8pp::class_

A class template in [`v8pp/class.hpp`](../v8pp/class.hpp) is used to register
a wrapped C++ class in `v8pp` and to bind the class members into V8.

Use `function(name, callable)` for a member function, static function, free
function or lambda. Choose how to expose a value based on when it can change.

| Binding | When v8pp reads the value | Where JavaScript finds it |
| --- | --- | --- |
| `class_::var(name, &T::field)` | On every read. Mutable fields also accept writes. | Class prototype |
| `class_::property(name, getter [, setter])` | On every read, even when there is no setter. Supply a setter to update C++ state. | Class prototype |
| `class_::const_property(name, field_or_getter)` | Once per new wrapper. | Own data property on the instance |
| `class_::const_(name, value)` | At registration. | Class prototype |
| `module::var(name, variable)` | On every read. Mutable variables also accept writes. | Own property on each module instance |
| `module::const_(name, value)` | At registration. | Own property on each module instance |

A `const` data member bound with `class_::var` has no setter. Strict-mode
assignment throws a `TypeError`, including on a derived instance. V8 12.9
and newer expose ordinary class fields and typed properties as JavaScript
accessors. Earlier versions use native accessors for `var` and untagged
`property` bindings, so their descriptors can look different.

A snapshot from `const_property` is enumerable, read-only and non-configurable.
It appears in `Object.keys(instance)`. An object stored as the value can still
change. Aliases of the same wrapper share the snapshot. Wrapping the native
object again after retirement takes a fresh snapshot.

Within each class, snapshots are evaluated in registration order. Registering
the same name twice keeps the first getter. A getter that registers another
snapshot on its class adds it to subsequent wrappers.

Live member access requires a valid native receiver. For an object borrowed
with `reference_external`, call `unreference_external` before destroying it.
A retained wrapper still holds its snapshots after retirement.
`class_<T>::destroy(isolate)` revokes that registration's callbacks, and
`v8pp::cleanup(isolate)` revokes callbacks across the isolate. Registering
the class again does not reactivate old callbacks.

`v8pp::fast_fn` tags a function pointer at compile time. For example, a
property can use `v8pp::fast_fn<&Y::fun>` as its getter. Even when the
signature is Fast API compatible, v8pp currently uses checked callbacks
to validate receivers and enforce revocation.

```c++
// C++ code
struct X
{
	bool b;
	int c;
	X(bool value) : b(value), c(0) {}
};

struct Y : X
{
	Y(int v, bool u) : X(u), var(v) {}
	int var;
	int fun() const { return var * 2;}
	int get() const { return var; }
	void set(int x) { var = x; } 
};

static void ext_fun(v8::FunctionCallbackInfo<v8::Value> const& args)
{
	Y* self = v8pp::class_<Y>::unwrap_object(args.GetIsolate(), args.This());
	if (self) args.GetReturnValue().Set(self->b);
	else args.GetReturnValue().Set(args[0]);
}

// bind class X
v8pp::class_<X> X_class(isolate);
X_class
	// specify X constructor signature
	.ctor<bool>()
	// bind class member variable
	.var("b", &X::b)
	// set a constant on the prototype
	.const_("str", "abc");

// Extend the prototype before static_ creates the JavaScript constructor.
v8pp::class_<X>::extend(isolate).var("c", &X::c);
X_class
	// set static property
	.static_("A", 1)
	// set static const property
	.static_("B", 42, true)
	;

// Bind class Y
v8pp::class_<Y> Y_class(isolate);
Y_class
	// specify Y constructor signature
	.ctor<int, bool>()
	// inherit bindings from base class
	.inherit<X>()
	// expose the current value and a snapshot of the same field
	.var("current", &Y::var)
	.const_property("initial", &Y::var)
	// bind member functions
	.function("get", &Y::get)
	.function("set", &Y::set)
	// bind read-only property
	.property("prop", &Y::fun)
	// bind read-write property
	.property("wprop", &Y::get, &Y::set)
	// bind a static function
	.function("ext_fun", &ext_fun)
	;

// Register both classes before publishing the module instance.
v8pp::module module(isolate);
module.class_("X", X_class);
module.class_("Y", Y_class);
if (!v8pp::set_option(isolate, isolate->GetCurrentContext()->Global(), "module", module.new_instance()))
{
	throw std::runtime_error("Could not publish classes");
}
```

```javascript
// Use bindings in JavaScript 
var x = new module.X(true);
assert(x.b == true);
assert(x.c === 0);
assert(x.str == "abc");
// static property
assert(x.A === undefined);
assert(module.X.A === 1);
module.X.A = 2;
assert(module.X.A === 2);
// static const property
assert(x.B === undefined);
assert(module.X.B === 42);
module.X.B = 123;
assert(module.X.B === 42);

var y = new module.Y(10, false);
assert(y.b == false);
assert(y.get() == 10);
assert(y.current === 10 && y.initial === 10);
assert(y.prop == 20);
y.set(11);
assert(y.get() == 11);
assert(y.wprop == 11);
y.wprop = 12;
assert(y.get() == 12);
assert(y.current === 12 && y.initial === 10);
assert(Object.keys(y).includes("initial"));
assert(y.ext_fun() == y.b);
assert(module.Y.ext_fun(100) == 100);
```

### Auto-wrapping objects

A wrapped object would be created automatically if `class_<T>.auto_wrap_objects(bool auto_wrap = true)`
has been called for the class binding. This feature allows immediately to use
in JavaScript an object that was created in C++ code:

```c++
// C++ code
struct X
{
	int x;
	explicit X(int x) : x(x) {}
};

v8pp::class_<X> X_class(isolate);
X_class
	.ctor<int>()
	.auto_wrap_objects(true)
	.var("x", &X::x)
	;

context.class_("X", X_class);
context.function("makeX", [](int x) { return X(x); });
```

```javascript
// JavaScript after bindings above
obj = makeX(123);
assert(obj.x == 123);
```
