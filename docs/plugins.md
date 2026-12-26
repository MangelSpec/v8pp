# Native plugins

The default [`v8pp::context`](context.md) exposes `require(name)` to
JavaScript. It loads a native library, calls its initializer and returns the
exported value. For modules loaded by Node.js, see [Node.js addons](addons.md).

## Running the sample plugins

Use one shared V8 runtime for the host and plugins. Match their compiler,
standard library, runtime and [v8pp configuration](config.md). On Windows,
linking the static V8 monolith into both the host and a DLL creates separate
runtimes, so the build skips the plugin test in that configuration.

Follow the [shared V8 instructions](config.md#shared-v8) with
`BUILD_TESTING=ON` and `BUILD_SHARED_LIBS=ON`. For a Release build in
`out/release`, the test runner builds both sample plugins as dependencies.

```console
cmake --build out/release --config Release --target v8pp_test
ctest --test-dir out/release -C Release -R "^v8pp_js_test$" --no-tests=error --output-on-failure
```

The [test driver](../test/run_scripts.cmake) passes the plugin directory to
the runner and uses a temporary working directory for file operations.
The [console plugin](../plugins/console.cpp) exports a logging function.
The [file plugin](../plugins/file.cpp) exports native classes with inherited
methods.

## Exporting a value

Save this minimal plugin as `answer.cpp`. The
[`V8PP_PLUGIN_INIT` macro](../v8pp/config.hpp.in) exports the configured
symbol without name mangling. Its argument and return value use the C++ V8 ABI.

```cpp
#include <v8pp/config.hpp>
#include <v8pp/convert.hpp>

V8PP_PLUGIN_INIT(v8::Isolate* isolate)
{
    return v8pp::to_v8(isolate, 42);
}
```

In a CMake project that already calls `add_subdirectory(v8pp)`, give the
module the exact filename that the loader expects.

```cmake
add_library(answer MODULE answer.cpp)
target_link_libraries(answer PRIVATE v8pp)
set_target_properties(answer PROPERTIES PREFIX "" SUFFIX "${V8PP_PLUGIN_SUFFIX}")
```

Call `ctx.set_lib_path(directory)` with the UTF-8 directory containing the
built library. In that context, `require("answer")` evaluates to `42`. To
export functions and classes together, build a [`v8pp::module`](wrapping.md)
and return `module.new_instance()`. If initialization can throw, catch C++
exceptions in the plugin and preserve any pending JavaScript exception.
The samples share an [initialization helper](../plugins/initialize.hpp).

## Names, caching and lifetime

The loader prepends the configured directory and appends `V8PP_PLUGIN_SUFFIX`
when the name lacks it. It caches successful exports by the **exact argument**
to `require` in that context. Use one spelling consistently. For example,
`require("file")` and `require("./file")` can initialize the same library
twice and trigger a duplicate class registration. Moving a context
transfers its cache. Changing the plugin directory leaves cached entries
intact and has no effect on the filenames passed to `run()`.

Only expose `require` to scripts you trust to load native code. To leave
both `require` and `run` off the global object, set
`context::options::add_default_global_methods` to `false`.

A saved plugin function can outlive its loading context. `v8pp::cleanup`
revokes bindings across the isolate, but even a retired callback can still
refer to code in the library. Keep plugins loaded until the isolate and
its C++ heap have been disposed. An owning `v8pp::context` handles this.
For a host-owned isolate, follow the
[borrowed isolate teardown sequence](context.md#disposing-a-borrowed-isolate).
