# Utilities

These examples use an entered [`v8pp::context`](context.md) named `ctx`,
its `isolate` and an active `v8::HandleScope`. The helpers use the same
[value conversions](convert.md) as bound functions.

## Objects

[`<v8pp/object.hpp>`](../v8pp/object.hpp) reads and writes properties by
name. A dot normally separates path components. The `_fast` variants take
the entire name literally, including any dots.

```cpp
auto settings = v8::Object::New(isolate);
if (!v8pp::set_option_data(isolate, settings, "ui", v8::Object::New(isolate))
    || !v8pp::set_option(isolate, settings, "ui.theme", "dark")
    || !v8pp::set_option_fast(isolate, settings, "ui.theme", "light"))
{
    throw std::runtime_error("Could not write settings");
}

std::string nested, literal;
if (!v8pp::get_option(isolate, settings, "ui.theme", nested)
    || !v8pp::get_option_fast(isolate, settings, "ui.theme", literal))
{
    throw std::runtime_error("Could not read settings");
}
// settings.ui.theme is "dark" and settings["ui.theme"] is "light".
```

| Operation | Behavior |
| --- | --- |
| `get_option` | Reads the property and assigns the converted value to the output argument. A missing or `undefined` property returns `false` and leaves the output unchanged. |
| `set_option` | Uses V8's `Set` for ordinary assignment. This can call a setter. |
| `set_option_data` | Uses `CreateDataProperty` to define an own data property. |
| `set_const` | Defines a read-only, non-configurable own property with a literal name. Returns `void`. |

A write can add a new leaf property. Each intermediate object in a path
must already exist. If traversal fails, `get_option`, `set_option` and
`set_option_data` return `false`. To disable traversal, pass `false` as the
last argument or use `get_option_fast`, `set_option_fast` or
`set_option_data_fast`.

Initialize the output to a default before an optional read. For text, use
an [owning string](convert.md#strings), including inside containers.
A present property of the wrong type can throw during conversion. Getters,
setters and proxy traps can also throw JavaScript exceptions, so check
[`v8::TryCatch`](exceptions.md#catching-exceptions-in-the-host) before
treating a failed read as missing.

## JSON

[`<v8pp/json.hpp>`](../v8pp/json.hpp) wraps V8's JSON parser and serializer.
`json_parse` returns an empty handle for an empty input. **Malformed JSON
returns the caught error as a value.** Check both cases before accessing
the result.

```cpp
auto value = v8pp::json_parse(isolate, R"({"count":3})");
if (value.IsEmpty() || value->IsNativeError())
{
    throw std::runtime_error("Expected valid JSON");
}
auto text = v8pp::json_str(isolate, value); // {"count":3}
```

`json_str` returns an empty string for an empty handle or a failed
serialization. A circular reference, for example, leaves a JavaScript
exception for the caller.

Use `json_object(isolate, object)` to read enumerable properties into a
new object. Nested objects become JSON strings. Functions are skipped
unless you pass `true` as the third argument to include their source text.
If a getter throws, the helper stops and can return a partial object.
Check for exceptions before using it.

## Functions

[`v8pp::call_v8`](../v8pp/call_v8.hpp) takes a function, its JavaScript
`this` argument and any number of C++ arguments. It converts each argument
with `to_v8` and returns a local handle to the result. For explicit type
errors, include [`<v8pp/throw_ex.hpp>`](../v8pp/throw_ex.hpp).

```cpp
ctx.function("applyToPair", [](v8::Isolate* isolate, v8::Local<v8::Value> fn) -> v8::Local<v8::Value>
{
    if (!fn->IsFunction())
    {
        v8pp::throw_type_error(isolate, "expected a function");
        return {};
    }
    return v8pp::call_v8(isolate, fn.As<v8::Function>(), v8::Undefined(isolate), 20, 22);
});
```

```js
applyToPair((a, b) => a + b); // 42
```

If JavaScript throws, `call_v8` returns an empty handle. The binding
above returns immediately so the [original exception](exceptions.md)
reaches the caller. For a method call, pass the owning object as the
receiver. Use `v8::Undefined(isolate)` for a JavaScript `undefined`
argument. An empty argument handle raises a C++ exception.

## Promises

[`v8pp::promise<T>`](../v8pp/promise.hpp) owns a V8 promise resolver. A
bound function can return this move-only wrapper directly. JavaScript
receives its `Promise`.

```cpp
ctx.function("answer", [](v8::Isolate* isolate)
{
    v8pp::promise<int> result(isolate);
    result.resolve(42);
    return result;
});
```

Use `get_promise()` for the underlying JavaScript promise. For completion
without a value, `v8pp::promise<void>::resolve()` fulfills it with
`undefined`. Calling `reject("message")` creates a JavaScript `Error`.
Pass a nonempty `v8::Local<v8::Value>` to reject with an existing value.

The host schedules any background work and controls when V8 runs the
microtask checkpoints for `.then()` and `.catch()`. Resolve, reject and
destroy the wrapper on the isolate's thread before disposing the isolate.
