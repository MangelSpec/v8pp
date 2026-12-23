# Compile-time configuration

CMake generates `v8pp/config.hpp` from [config.hpp.in](../v8pp/config.hpp.in).
Set options at configure time. Use the same settings for the library, plugins
and host. See [the build options](../README.md#cmake-options).

- `V8PP_ISOLATE_DATA_SLOT` reserves an isolate data slot for v8pp. Other code
  must leave it available. Managed wrappers reserve a separate slot specified
  by `V8PP_MANAGED_WRAPPERS_DATA_SLOT`.
- `V8PP_PLUGIN_INIT_PROC_NAME` selects the exported plugin initialization symbol.
  `V8PP_PLUGIN_SUFFIX` supplies the filename suffix for `require()`.
  Use `V8PP_PLUGIN_INIT(v8::Isolate* isolate)` to define the entry point.
- `V8PP_HEADER_ONLY` defaults to off. When enabled, compile `v8pp/context.cpp`
  once in any host that uses `v8pp::context`.
- `V8PP_PRETTIFY_TYPENAMES` controls the spelling of type names in diagnostics.
  Type identity uses a separate per-type address.
- `V8PP_ENABLE_DISPATCH_DIAGNOSTICS` adds per-thread dispatch counters.
  Leave it off when timing production code.

The [addon examples](addons.md) and Visual Studio solution can also generate
the header with [ConfigHeader.cmake](../cmake/ConfigHeader.cmake) in script mode.
