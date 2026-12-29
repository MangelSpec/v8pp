# Wrapping C++ code

Start with an entered [`v8pp::context`](context.md) called `ctx`, its
`isolate` and an active `v8::HandleScope`. Include the headers for the
standard library types you use.
If your host already manages the V8 context, use the same templates and
publish the resulting functions or objects on your own global object.

## Wrapping C++ functions

Use `ctx.function` for a global function, `module::function` for a group
of related functions and `class_::function` for a method. The binding
[converts](convert.md) each JavaScript argument to its C++ parameter type
and the result back to JavaScript. A `void` function returns `undefined`.

```cpp
ctx.function("square", [](double x) { return x * x; });
```

```js
square(1.5); // 2.25
```

For direct V8 integration, [`<v8pp/function.hpp>`](../v8pp/function.hpp)
provides `wrap_function_template(isolate, callable)` for a
`v8::FunctionTemplate` and `wrap_function(isolate, name, callable)` for a
`v8::Function` in the current context. Use an empty name for an anonymous
function. Check for an empty result and [JavaScript exceptions](exceptions.md)
before using it. To call a JavaScript function from C++, see [`call_v8`](utilities.md#functions).

### Overloads and defaults

Pass `v8pp::defaults` after a single callable to supply trailing arguments.
Within an overload set, use `v8pp::with_defaults` to attach defaults to
one candidate. Omitted arguments and explicit `undefined` both use the
corresponding default.

```cpp
ctx.function("scale", [](double x, double factor) { return x * factor; }, v8pp::defaults(2.0));

ctx.function("combine",
    v8pp::with_defaults([](double x, double y) { return x + y; }, v8pp::defaults(10.0)),
    [](std::string const& text) { return text + text; });
```

```js
scale(6);              // 12
combine(5, undefined); // 15
combine(3, 4);         // 7
combine("ab");         // "abab"
```

At runtime v8pp tries candidates in registration order. Put narrower
matches first. For example, `int` and `double` can both accept a JavaScript
`Number`. A conversion mismatch can select a later candidate. An exception
from the chosen function or a JavaScript getter stops dispatch.

When the C++ name itself is overloaded, select a pointer at compile time
with `v8pp::overload<int(int)>(&compute)` for a free function or
`v8pp::overload<int (Calculator::*)(int)>(&Calculator::compute)` for a
member. See the [overload tests](../test/test_overload.cpp) for both
arity and type selection.

### Opting in to numeric fast calls

Use `wrap_fast_function` for a frequently called, non-reentrant free function.
It must be `noexcept`, take one or two `int32_t` or `uint32_t` arguments and
return one of those types. **The function must never enter V8**, including
indirectly through another callback, allocation on the JavaScript heap,
cleanup or a destructor. Use `context::function` for general callbacks.

```cpp
uint32_t next_index(uint32_t index, uint32_t step) noexcept
{
    return index + step;
}

void bind_next(v8pp::context& ctx)
{
    auto next = v8pp::wrap_fast_function<&next_index>(ctx.isolate(), "next");
    if (!next.IsEmpty())
    {
        ctx.value("next", next);
    }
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

### Modules

A [`v8pp::module`](../v8pp/module.hpp) holds a local `v8::ObjectTemplate`.
Build it and create the instance in the same handle scope. `ctx.module`
publishes an instance on the global object. Use `new_instance()` directly
when returning a module from a [plugin](plugins.md).

```cpp
void bind_audio(v8pp::context& ctx, double& gain)
{
    auto* isolate = ctx.isolate();
    v8pp::module channel(isolate);
    channel.var("gain", gain)
        .var("current", std::as_const(gain))
        .function("apply", [&gain](double sample) { return sample * gain; });

    v8pp::module audio(isolate);
    audio.submodule("channel", channel).const_("unity", 1.0);
    ctx.module("audio", audio);
}
```

Keep the caller's `gain` alive for as long as JavaScript can access
either the variable or the lambda that captures it.

```js
audio.channel.gain = audio.unity / 2;
audio.channel.current;     // 0.5
audio.channel.apply(0.8);  // 0.4
```

`std::as_const(gain)` exposes a live, read-only view. Strict-mode writes
throw a `TypeError`. For a pointer variable, const applies to the pointer.
The pointee can still change. A C-string pointer must refer to valid,
non-null, null-terminated storage whenever JavaScript reads it.

`var` borrows addressable storage. Do not bind a bit-field or a reference
produced by a conversion that creates temporary storage. For a bit-field,
use a getter such as `.property("mode", [&flags] { return flags.mode; })`
and keep `flags` alive. Const variables always expose reads only, including
proxy types with a const-qualified assignment operator. Use `property` with
an explicit setter to expose writes through such a proxy.

### Fields and properties

Use [`v8pp::class_<T>`](../v8pp/class.hpp) to register a native type on an
isolate. Set up its constructor, fields and methods before publishing it.
The [counter example](../README.md#a-live-field-and-a-snapshot) shows how
to expose a live member and its initial value together.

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
accessors. On those versions, `class_::property` rejects direct callbacks
that take `v8::PropertyCallbackInfo`. Use a typed getter and setter like
the [temperature conversion below](#inheritance). Earlier V8 versions use
native accessors for `var` and untagged `property` bindings, so their
descriptors can look different.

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

### Inheritance

Register the base type first and use the same pointer traits for both
classes. `inherit<Base>()` exposes the base bindings to the derived
wrapper. A property can translate between the two languages on every
read and write.

```cpp
struct Reading
{
    double value;
};

struct Thermometer : Reading
{
    explicit Thermometer(double start) : Reading{ start } {}
    double fahrenheit() const { return value * 1.8 + 32; }
    void set_fahrenheit(double f) { value = (f - 32) / 1.8; }
};

v8pp::class_<Reading> reading(isolate);
reading.var("celsius", &Reading::value);

v8pp::class_<Thermometer> thermometer(isolate);
thermometer.ctor<double>()
    .inherit<Reading>()
    .const_property("initial", &Reading::value)
    .property("fahrenheit", &Thermometer::fahrenheit, &Thermometer::set_fahrenheit);
v8pp::class_<Thermometer>::extend(isolate).const_("unit", "C");
thermometer.static_("absoluteZero", -273.15, true);
ctx.class_("Thermometer", thermometer);
```

```js
const t = new Thermometer(20);
t.fahrenheit;             // 68
t.fahrenheit = 32;
t.celsius;                // 0
t.initial;                // 20
t.unit;                   // "C"
Thermometer.absoluteZero; // -273.15
```

`extend` accesses the existing registration. Finish adding prototype
members before `static_` creates the JavaScript constructor. Its final
`true` makes the static property read-only. For overloaded constructors,
pass factories to `ctor` that return `T*` or `std::shared_ptr<T>` to match
the selected traits. Factories also accept [defaults](#overloads-and-defaults).

`v8pp::fast_fn` tags a function pointer at compile time. For example,
`v8pp::fast_fn<&Thermometer::fahrenheit>` can be a read-only getter.
These callbacks still validate the receiver and check for revocation.
The [numeric fast-call API](#opting-in-to-numeric-fast-calls) is separate.

### Fast integer methods and getters

Use `fast_method` or `fast_property` for a frequently read, live integer.
The member must take no arguments, be declared `const noexcept` on the
registered class and return `int32_t` or `uint32_t`. Both built-in pointer
traits are supported. Both dispatch paths return a JavaScript number directly,
bypassing custom result converters.

```cpp
struct Counter
{
    int32_t count = 0;
    int32_t read() const noexcept { return count; }
};

v8pp::class_<Counter> counter(ctx.isolate());
counter.ctor<>();
ctx.class_("Counter", counter);
counter.fast_method<&Counter::read>("read")
       .fast_property<&Counter::read>("value");
```

Finish template setup, including inheritance and ordinary properties, before
installing fast members. They go on the current context's prototype. Install
them in each context that needs them, before handing the constructor to scripts.
`c.read()` and the read-only getter `c.value` each call the C++ member once.

**The entire read must stay out of V8.** This includes indirect calls, cleanup
and destructors. Use an ordinary binding for a read that may run JavaScript,
allocate on the JS heap, throw or retire a wrapper. The same
[platform and registration constraints](#opting-in-to-numeric-fast-calls)
apply. Delegated receivers and pending native cleanup use checked dispatch.
Build v8pp, the host and plugins with the same V8 headers, including the
availability of `v8-fast-api-calls.h`. Prefer ordinary bindings when the host
disables JIT compilation.

[Managed wrappers](config.md#managed-wrappers) use V8's tagged registration
directly. The portable backend indexes the existing weak handles for the
class and its derivatives when it installs a fast adapter. An identity hash
selects candidates. The exact live wrapper determines the receiver. The
first native `find_object` for an indexed wrapper also caches a weak handle
in the native lookup table. This costs native memory and extra work when
wrapping objects or returning them to JavaScript. [Compare the first pass
and repeated reads](cpp-style.md#review-and-performance-checks) with
`v8pp_bench --member-scale` before opting in.

v8pp never caches the getter's result. If the wrapper holds an ID for an
independently owned resource, resolve or pin it under the host's lifetime
rules. When several fields should describe the same instant, an ordinary
method can resolve the ID once and return a copy, such as a `std::array`.

### Native object ownership

Register the class before wrapping an object. Choose the operation based
on who should release the native storage.

| With `v8pp::class_<T>` and the default raw pointer traits | Who owns the object |
| --- | --- |
| `reference_external(isolate, ptr)` | The host. Call `unreference_external(isolate, ptr)` before destroying a still-registered object. |
| `import_external(isolate, ptr)` | The host until wrapping succeeds, then the binding. Use an allocation compatible with the registered deleter. |
| `create_object(isolate, args...)` | The binding constructs the object and takes responsibility for it. |

For a raw pointer import, release the caller's owner only after obtaining
a nonempty wrapper. Publishing the wrapper on a global is a separate step.
This example uses the default `delete` deleter and the `Reading` registration
above.

```cpp
auto value = std::make_unique<Reading>(Reading{ 18.5 });
auto wrapper = v8pp::class_<Reading>::import_external(isolate, value.get());
if (!wrapper.IsEmpty())
{
    value.release();
    ctx.value("outdoor", wrapper);
}
```

For shared ownership use `v8pp::shared_class<T>`, an alias for
`v8pp::class_<T, v8pp::shared_ptr_traits>`. Pass a `std::shared_ptr<T>`.
The registration keeps a strong reference, including for `reference_external`.
Removing the wrapper releases the binding's reference. Other shared owners
can keep the object alive.

For raw and shared pointers, repeated `reference_external` calls for the same
object and class binding return the same live borrowed wrapper. If V8 has
collected it, the next call creates a new wrapper. Shared pointers must
share the same control block. An imported object cannot be borrowed this way.
Dropping one handle leaves other consumers' handles valid. Call
`unreference_external` once to invalidate the whole registration.

Use `find_object` to look up an existing wrapper without creating one.
Use `unwrap_object` to get the native pointer. Check for an empty handle
or null pointer respectively.
A `class_` instance borrows its registration. Stop using it after `destroy`
or isolate-wide [cleanup](context.md#disposing-a-borrowed-isolate).

### Borrowed members

Use `reference_internal` on a read-only property when the returned object
is part of its receiver. For example, a script can save a meter's reading
and drop its last direct reference to the meter.

```cpp
struct Meter
{
    Reading reading{};

    v8::Local<v8::Object> get_reading(v8::Isolate* isolate)
    {
        return v8pp::class_<Reading>::reference_external(isolate, &reading);
    }
};

v8pp::class_<Reading> reading(isolate);
v8pp::shared_class<Meter> meter(isolate);
meter.property("reading", &Meter::get_reading, v8pp::reference_internal);
```

The getter returns a live, borrowed raw-pointer wrapper. That wrapper keeps
the original receiver reachable and can have only one parent. Repeated reads
reuse it. Once neither wrapper is reachable, V8 can collect both. Removing
the parent registration explicitly also invalidates its member wrappers.

The member must stay at a stable address for the parent's lifetime. A
host that owns a raw parent must still unregister it before destroying it.
Calling the native getter directly bypasses the property policy.

### Auto-wrapping objects

Enable `auto_wrap_objects()` for a copyable class returned by value.
If there is no registered wrapper for the object, v8pp wraps a copy.
Use explicit registration when JavaScript must share a particular native
instance.

### Symbols and iteration

This factory returns a collection by value. The wrapper supplies
`Symbol.toStringTag`, `Symbol.toPrimitive` and `Symbol.iterator`.

```cpp
struct Samples
{
    std::vector<double> values;
    auto begin() const { return values.begin(); }
    auto end() const { return values.end(); }
};

v8pp::class_<Samples> samples(isolate);
samples.auto_wrap_objects()
    .to_string_tag("Samples")
    .to_primitive([](Samples const& s, std::string_view) { return s.values.size(); })
    .iterable(&Samples::begin, &Samples::end);
ctx.function("measure", [] { return Samples{ { 20.0, 21.0 } }; });
```

```js
const batch = measure();
Object.prototype.toString.call(batch); // "[object Samples]"
Number(batch);                         // 2
[...batch];                            // [20, 21]
```

The primitive conversion receives a hint (`"number"`, `"string"` or
`"default"`). Iteration also supports `for...of` and `Array.from`.
Keep the native iterators valid until iteration finishes. For a detached
array of converted elements, [map a range](convert.md#mapping-ranges)
instead.
