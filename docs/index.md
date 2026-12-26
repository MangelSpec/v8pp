# v8pp documentation

Start with [a complete C++ host](quickstart.md) to run your first script.
If you already embed V8, [use your existing isolate](context.md#using-an-existing-isolate).
For code loaded by Node.js, use the [addon guide](addons.md) and Node's V8 headers.
Links to tests and build files refer to the
[C++23 source checkout](https://github.com/MangelSpec/v8pp/tree/c++23).

## Build and integrate

| Task | Guide |
| --- | --- |
| Build from source | [Shared V8](config.md#shared-v8) · [Windows monolith](config.md#windows-monolith) · [Visual Studio solution](config.md#visual-studio-solution) |
| Use v8pp in an application | [CMake targets](config.md#link-v8pp) · [Header-only mode](config.md#header-only-mode) · [Configuration defaults](config.md#cmake-options) · [Troubleshooting](config.md#troubleshooting) |
| Host JavaScript | [Context options](context.md#choosing-context-options) · [Compile once](context.md#reusing-a-script) · [Share state](context.md#sharing-state-between-contexts) |
| Load native code | [Embedded plugins](plugins.md) · [Node.js examples](addons.md#choosing-an-example) |

## Bind C++ and JavaScript

| Task | Guide |
| --- | --- |
| Expose an API | [Functions](wrapping.md#wrapping-c-functions) · [Overloads and defaults](wrapping.md#overloads-and-defaults) · [Modules](wrapping.md#modules) |
| Bind a class | [Fields and snapshots](wrapping.md#fields-and-properties) · [Inheritance](wrapping.md#inheritance) · [Iteration and symbols](wrapping.md#symbols-and-iteration) |
| Convert data | [Type reference](convert.md#conversion-reference) · [Strings](convert.md#strings) · [Ranges](convert.md#mapping-ranges) · [Binary data](convert.md#binary-data) · [Custom types](convert.md#user-defined-types) |
| Call back into JavaScript | [Object properties](utilities.md#objects) · [JSON](utilities.md#json) · [Functions](utilities.md#functions) · [Promises](utilities.md#promises) |
| Handle failures | [Throw from C++](exceptions.md#throwing-from-a-binding) · [Catch in the host](exceptions.md#catching-exceptions-in-the-host) |
| Manage lifetimes | [Object ownership](wrapping.md#native-object-ownership) · [Isolate teardown](context.md#disposing-a-borrowed-isolate) · [Plugin lifetime](plugins.md#names-caching-and-lifetime) |

## Upgrading to C++23

1. Rebuild the library, application and every native plugin together. The
   binding registry and context layouts have changed. Check the [V8 ABI and
   isolate slots](config.md#cmake-options) before loading a module.
2. On V8 12.9 and newer, use [typed class getters and setters](wrapping.md#fields-and-properties)
   in place of direct `PropertyCallbackInfo` callbacks.
3. Keep the owner of [converted text](convert.md#strings) alive, and check
   the [numeric conversion rules](convert.md#numbers-and-time) for precision
   and range limits.
4. Check how the host releases borrowed objects and retained callbacks.
   Re-registering a class leaves old callbacks revoked. A host disposing its
   own isolate must [release bindings while a context is live](context.md#disposing-a-borrowed-isolate).
5. [Choose a test group](cpp-style.md#choosing-a-test-group) and exercise a real
   JavaScript caller. For changes to hot paths, compare matching Release
   builds using the [benchmark guide](cpp-style.md#review-and-performance-checks).
   Check the [numeric fast-call requirements](wrapping.md#opting-in-to-numeric-fast-calls)
   before opting in.

## API reference

With Doxygen on `PATH`, enable documentation in an existing
[configured build](config.md) and run its `doxygen` target from the repository root.
Use Doxygen 1.9.8 or newer for links to individual guide sections.
Reconfigure after switching revisions to refresh links to the source on GitHub.

```console
cmake -S . -B out/release -DBUILD_DOCUMENTATION=ON
cmake --build out/release --target doxygen
```

Open `out/release/docs/doc/html/index.html` for the guides and searchable
API reference. The XML output is in `out/release/docs/doc/xml`. With
documentation enabled, a normal build also generates these files.
`cmake --install` installs the HTML under `CMAKE_INSTALL_DOCDIR` unless
`V8PP_SKIP_INSTALL` is set. If a parent project already defines a `doxygen`
target, build `v8pp_doxygen` instead.

For implementation conventions and compatibility decisions, see the
[C++23 engineering guide](cpp-style.md). [Return to the README](../README.md).
