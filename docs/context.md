# Embedding V8 with `v8pp::context`

[`v8pp::context`](../v8pp/context.hpp) creates a JavaScript global environment,
publishes bindings and runs scripts. The [standalone example](quickstart.md)
shows how the host initializes V8 and keeps its platform alive through
isolate disposal.

## Running a script

By default, `v8pp::context` creates and enters an isolate and a context.
The host provides a handle scope for local values. This example enters the
context explicitly and leaves the file and plugin loaders off.

```cpp
#include <stdexcept>
#include <v8pp/context.hpp>
#include <v8pp/convert.hpp>

int answer()
{
    v8pp::context ctx(v8pp::context::options{
        .add_default_global_methods = false,
        .enter_context = false
    });
    auto* isolate = ctx.isolate();
    v8::HandleScope handles(isolate);
    v8::Context::Scope current(ctx.impl());
    v8::TryCatch caught(isolate);

    auto result = ctx.run_script("6 * 7", "answer.js");
    if (result.IsEmpty() || caught.HasCaught())
    {
        throw std::runtime_error("answer.js failed");
    }
    return v8pp::from_v8<int>(isolate, result);
}
```

`answer()` returns `42`. The conversion happens while the local handle is
valid. To [report script errors](exceptions.md#catching-exceptions-in-the-host),
inspect `caught.Exception()` and `caught.Message()` while the catch scope
is alive and `HasCaught()` is true.

The optional filename on in-memory scripts identifies the source in
diagnostics. `run_file` accepts a UTF-8 filename and throws a C++ exception
if the file cannot be opened.

## Using an existing isolate

Enter the host's isolate with `v8::Isolate::Scope`, then construct
`v8pp::context ctx(isolate)` to create and enter a **new** V8 context on it.
If you want to bind into a V8 context the host already created, enter that
context and use the [binding APIs](wrapping.md) directly.

`run_script`, `compile_script` and `run_file` use the isolate's **current**
context. When switching between contexts, enter the intended one with
`v8::Context::Scope` before binding or running code. Destroy automatically
entered contexts in reverse order and [dispose of the isolate](#disposing-a-borrowed-isolate)
only after all borrowers are gone.

## Choosing context options

| `v8pp::context::options` member | Behavior |
| --- | --- |
| `isolate` | Leave null to create an owned isolate. To borrow one, enter it first and keep it alive until every borrower is gone. |
| `allocator` | For a new isolate, supply an array buffer allocator that outlives it or leave null for an owned default allocator. |
| `global` | Supply an object template from the same isolate or leave empty for a new template. |
| `add_default_global_methods` | Defaults to `true`. JavaScript can call `run(filename)` to execute a file and [`require(name)`](plugins.md) to load native code. Enable these only for trusted scripts. |
| `enter_context` | Defaults to `true`. Set to `false` to control entry with a `v8::Context::Scope`. |
| `managed_wrapper_platform` | Opt into [managed wrappers](config.md#managed-wrappers) for a new isolate. A borrowed isolate keeps its host's backend. |

Use `ctx.value`, `ctx.function`, `ctx.class_` or `ctx.module` to publish a
binding on the global object. A global setter can throw. Check the surrounding
`v8::TryCatch` before executing more JavaScript.

## Reusing a script

Compile once when only the data changes. With `ctx` current, each run below
sees the previous value of `count`. The inner scope releases temporary handles
after each run while the compiled script stays in the outer scope.

```cpp
v8::HandleScope handles(ctx.isolate());
v8::TryCatch errors(ctx.isolate());
auto script = ctx.compile_script("++globalThis.count", "counter.js");
if (!script.IsEmpty())
{
    ctx.value("count", v8pp::to_v8(ctx.isolate(), 0));
    for (int i = 0; i < 10 && !errors.HasCaught(); ++i)
    {
        v8::HandleScope run(ctx.isolate());
        v8::Local<v8::Value> value;
        if (!script->Run(ctx.impl()).ToLocal(&value))
        {
            break;
        }
    }
}
```

Check `errors.HasCaught()` after the loop for compilation or execution errors.
To reuse the script across handle scopes, keep it in a `v8::Global<v8::Script>`
and reset it before isolate disposal. Run it in the same context. Repeated
top-level `let` or `const` declarations can fail on the second run.

## Sharing state between contexts

Use a [`v8pp::context_store`](../v8pp/context_store.hpp) when replacing a
script environment on the same isolate. The store retains references to
live values, including native functions and wrapped objects. Create it
before destroying the source context. This example assumes the host has
entered the isolate and provided a handle scope and a `v8::TryCatch`.

```cpp
v8pp::context_store store(isolate);
{
    v8pp::context source(isolate);
    if (source.run_script("globalThis.state = { count: 41 }").IsEmpty() ||
        store.save_from(source.impl(), { "state" }) != 1)
    {
        throw std::runtime_error("Could not save state");
    }
}
v8pp::context target(isolate);
if (store.restore_to(target.impl(), { "state" }) != 1)
{
    throw std::runtime_error("Could not restore state");
}
```

In `target`, `++state.count` now evaluates to `42`. Save properties of the
global object, such as `globalThis.state`. A top-level `let` binding is
absent from that object. The batch operations skip missing or undefined
values and return the number copied. A throwing accessor stops the batch
and propagates the exception. Earlier writes remain in place.

Use `set` and `get` for individual values or dotted paths. For independent
copies of JSON-compatible data, use `set_json` and `get_json` and check their
boolean results. See the [context store tests](../test/test_context_store.cpp)
for both approaches.

## Disposing a borrowed isolate

Serialize access, moves and destruction on each isolate. Use `v8::Locker`
when threads share an isolate. Reset host persistent handles to native values
before destroying the last context or store. On a host-owned isolate, the
last context or store calls `v8pp::cleanup`, which retires the bindings and
allows rebinding.

An **owning** context also handles final disposal. Destroy its borrowers
first, wait for native callbacks and destructors to return, and exit host
V8 scopes before destroying or move-assigning over the owner.

For a **host-owned** isolate, the host performs final disposal. This example
assumes a single-threaded host with a remaining `v8::Global<v8::Context>`
named `host` and no borrowers. Include [`<v8pp/class.hpp>`](../v8pp/class.hpp)
for `dispose_bindings`, `<memory>` and `<vector>` for the plugin handles.

```cpp
std::vector<std::shared_ptr<void>> plugins;
{
    v8::Isolate::Scope entered(isolate);
    v8::HandleScope handles(isolate);
    v8::Context::Scope current(host.Get(isolate));
    plugins = v8pp::dispose_bindings(isolate);
    host.Reset();
}
isolate->Dispose();
plugins.clear();
```

Call `dispose_bindings` only after dispatch and native destruction have
finished. Keep its returned [plugin handles](plugins.md) until the isolate
and its C++ heap are gone. If you called `context::create_isolate()`
without supplying an allocator, you own the newly allocated default.
Save `isolate->GetArrayBufferAllocator()` before disposal and release it
afterwards. A supplied allocator remains with its original owner.

