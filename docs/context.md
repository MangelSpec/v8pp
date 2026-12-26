# Context

File [`v8pp/context.hpp`](../v8pp/context.hpp) contains `v8pp::context` class
that simplifies V8 embedding and maintains custom [plugins](plugins.md)
registry. The `v8pp::context` usage is optional.

Constructor of `v8pp::context` has following optional arguments:
  * `v8::Isolate* isolate = nullptr`: create a new one if `nullptr` with a `v8pp::context::create_isolate()` helper function
  * `v8::ArrayBuffer::Allocator* allocator = nullptr`: use V8's default allocator if `nullptr`
  * `add_default_global_methods = true`: add these functions to the `global` JavaScript object: 
    * `require(filename)` - load a plugin module from `filename`
    * `run(filename)` - run a JavaScript code from `file`
  * `enter_context = true`: enter the created context
  * `v8::Local<v8::ObjectTemplate> global = <empty>`: use a custom global template if not empty


Context class also supports binding of C++ classes and functions into the
global object similar to [`v8pp::module`](wrapping.md#v8pp::module)

## Reusing a script

Use `run_script` for one execution. If the source stays the same, call
`compile_script` once and run the returned script in the same V8 context.
Each run sees current globals and native state. Compilation and execution
can both fail. A `v8::TryCatch` lets the caller inspect the original exception.

```cpp
v8::HandleScope handles(ctx.isolate());
v8::Context::Scope current(ctx.impl());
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

Keep the script in the outer handle scope. To reuse it across scopes, store it
in a `v8::Global<v8::Script>` and reset that handle before isolate disposal.
Top-level `let` and `const` declarations can fail on a second run because the
first run already declared them.

