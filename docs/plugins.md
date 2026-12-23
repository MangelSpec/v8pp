# Plugins

An embedded [context](context.md) can load a native module with `require(name)`.
Use `context::set_lib_path` to supply a UTF-8 search directory.
The loader appends the [configured suffix](config.md) if needed and caches the
returned value by name for that context. Moving a context transfers its cache.

A plugin exports an unmangled initialization symbol returning a C++ V8 handle.
Build the host and plugins against a single shared V8 runtime with matching
C++ ABI and v8pp configuration. Catch native exceptions inside plugin entry
points and report them through V8. See the [console](../plugins/console.cpp)
and [file](../plugins/file.cpp) examples.

```c++
#include <v8pp/convert.hpp>

V8PP_PLUGIN_INIT(v8::Isolate* isolate)
{
    return v8pp::to_v8(isolate, 42);
}
```

A script that calls `require("plugin")` receives `42` from this example.

A callback can survive the context that loaded the plugin. `v8pp::cleanup`
revokes bindings across the isolate. Keep plugin images loaded until the isolate
and its C++ heap have been disposed. An owning `v8pp::context` does this automatically.
For borrowed isolates, retain the result of `v8pp::dispose_bindings` through disposal.
