# Exceptions

A v8pp [binding](wrapping.md) translates a C++ exception into a JavaScript
error. A host [running a script](context.md) uses `v8::TryCatch` to decide
what to do with a JavaScript exception. The registration examples use an
entered `v8pp::context` named `ctx` and a live handle scope.

## Throwing from a binding

Throw a standard C++ exception to stop native work. JavaScript receives an
`Error` with the exception's `what()` message. For an exception outside the
`std::exception` hierarchy, v8pp reports `Unknown native exception`.

```cpp
ctx.function("requireName", [](std::string const& name)
{
    if (name.empty())
    {
        throw std::invalid_argument("name is required");
    }
    return name;
});
```

If JavaScript has already thrown, the original exception takes precedence.
For example, [string conversion](convert.md#strings) can call `toString`
before the native function runs. The caller can catch the exact object
that `toString` threw.

```js
const failure = new Error("name unavailable");
try {
    requireName({ toString() { throw failure; } });
} catch (error) {
    error === failure; // true
}
```

## Choosing a JavaScript error type

Use [`<v8pp/throw_ex.hpp>`](../v8pp/throw_ex.hpp) for a specific JavaScript
error. These helpers call `isolate->ThrowException`. C++ execution continues,
so return immediately after reporting the error.

```cpp
ctx.function("checkCount", [](v8::Isolate* isolate, int count)
{
    if (count < 0)
    {
        v8pp::throw_range_error(isolate, "count must be non-negative");
        return;
    }
});
```

The helpers in `v8pp` are `throw_error`, `throw_range_error`,
`throw_reference_error`, `throw_syntax_error` and `throw_type_error`.
You can also pass the constructor directly with
`v8pp::throw_ex(isolate, message, v8::Exception::RangeError)`.
The default constructor is `v8::Exception::Error`. The optional last
argument supplies exception options when `v8pp::exception_ctor_with_options`
is true.

## Catching exceptions in the host

Place `v8::TryCatch` around the operation that may run JavaScript. Check
it before using the result. A failed script can return an empty handle.
A script that evaluates to `undefined` succeeds with a real value.

```cpp
void run_checked(v8pp::context& ctx, std::string_view source)
{
    auto* isolate = ctx.isolate();
    v8::HandleScope scope(isolate);
    v8::TryCatch caught(isolate);
    auto result = ctx.run_script(source);
    if (caught.HasCaught())
    {
        auto message = caught.Message();
        if (!message.IsEmpty())
        {
            std::string text = v8pp::from_v8<std::string>(isolate, message->Get());
            throw std::runtime_error(text);
        }
        throw std::runtime_error("JavaScript exception without a message");
    }
    if (result.IsEmpty())
    {
        throw std::runtime_error("Script did not return a handle");
    }
}
```

This host converts the failure to a C++ diagnostic. Inside a bound callback,
let v8pp propagate the original JavaScript exception. If you install your
own `v8::TryCatch` inside the callback, use `caught.ReThrow()` and return
immediately to pass that exception back to JavaScript. See also
[calling JavaScript functions](utilities.md#functions).
