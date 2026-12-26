[![Build status](https://github.com/MangelSpec/v8pp/actions/workflows/cmake.yml/badge.svg)](https://github.com/MangelSpec/v8pp/actions/workflows/cmake.yml)

# v8pp

v8pp exposes C++ classes and functions to JavaScript in [V8](https://v8.dev/).
This fork of [pmed/v8pp](https://github.com/pmed/v8pp) extends native object
dispatch, lifetime checks, type conversions and bindings.

Use a C++23 compiler and standard library, CMake 3.20 or newer and a matching
V8 SDK. The library builds in compiled and header-only modes. Rebuild consumers
and plugins with the same headers, generated configuration, V8 ABI and runtime.
The C++23 update changes internal registry and context layouts.

See the [C++23 engineering guide and adoption audit](docs/cpp-style.md) for
project conventions, compatibility decisions and performance checks.

## What this fork adds

**Performance**
- Integer-based type IDs for O(1) type comparison (replaces string comparison)
- `unordered_map` class registry for O(1) class lookup (replaces linear scan)
- `SideEffectType` hints on function bindings for TurboFan optimization
- Internalized V8 strings for frequently-used property names
- `V8PP_PRETTIFY_TYPENAMES` toggle to skip string processing in production
- Iterative subobject traversal in `object.hpp` (replaces recursion)
- Fast aliases (`get_option_fast`, `set_option_fast`) that skip dot-path parsing

**Crash safety**
- Null checks on all `unwrap_object` results in property/member accessors
- Prototype chain depth limit (16) in `unwrap_object` prevents infinite loops
- Receiver authentication against a live native registration before accessing the C++ object
- Per-isolate lookup for saved `require()` and `run()` callbacks across context moves and destruction
- `try_from_v8<T>` returns an empty optional on a type mismatch. Nested or custom conversions may throw.
- Preservation of JavaScript exceptions raised by property traps and argument conversion
- Revocation of retained constructors, accessors and functions when their class or binding generation is removed

**New binding features**
- Multiple callables per binding and `v8pp::overload<Signature>` to select a C++ overload
- Default parameters with `v8pp::defaults()`
- `v8pp::fast_fn` registrations currently use checked callbacks for both
  member and receiver-free bindings
- [`v8pp::wrap_fast_function`](docs/wrapping.md#opting-in-to-numeric-fast-calls) opts non-reentrant integer functions into optimized V8 calls
- `const_property` — evaluated once at wrap time, stored as read-only own property
- `v8pp::promise<T>` — synchronous wrapper around `v8::Promise::Resolver`
- Symbol protocol support (`Symbol.toStringTag`, `Symbol.toPrimitive`, `Symbol.iterator`)
- Iterator protocol (`class_<T>::iterable(begin, end)` for `for...of` support)
- `context_store` — cross-context key-value persistence on the same isolate

**Expanded type conversions**
- `int64_t` and `uint64_t` accept `BigInt` inputs and return JavaScript `Number`
- `std::span<T>` → TypedArrays (`Uint8Array`, `Float32Array`, etc.)
- `std::vector<uint8_t>` ↔ `ArrayBuffer`
- `std::set`/`std::unordered_set` ↔ `Array`
- `std::pair<K,V>` ↔ two-element `Array`
- `std::filesystem::path` ↔ `String`
- `std::chrono::duration`/`time_point` ↔ `Number` (milliseconds)
- `std::monostate` in `std::variant` for `null`/`undefined`

**V8 API compatibility**
- V8 12.9+: typed property bindings use `SetAccessorProperty` for JavaScript accessor descriptors
- Native memory tracking with `ExternalMemoryAccounter` where the V8 SDK supplies it
- Fixed constructor object identity (`wrap_this` uses `args.This()` instead of creating a second object)
- All bindings registered on `js_function_template` (fixes inheritance and `super` calls)

## Building and testing

Match pointer compression and sandbox settings to the V8 binary. Use shared V8 for
Windows plugin tests. Linking a static monolith into both a DLL and its host would
create separate V8 runtimes.

### Windows with a Release monolith

From a Visual Studio x64 developer PowerShell with `V8_ROOT` pointing to the V8 checkout:

```powershell
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=ON -DBUILD_BENCHMARKS=ON `
  "-DCUSTOM_V8_INCLUDE_PATH_ABS=$env:V8_ROOT/include" `
  "-DCUSTOM_V8_LIB_PATH_ABS=$env:V8_ROOT/out/x64.release/obj/v8_monolith.lib"
cmake --build out/release
ctest --test-dir out/release --output-on-failure
```

### Shared V8 packages

| Environment | Dependency | Additional configure options |
| --- | --- | --- |
| Visual Studio 2022 x64 | `nuget install v8-v143-x64 -Version 13.0.245.25 -OutputDirectory build` | `-DV8_ENABLE_SANDBOX=ON` |
| Ubuntu 24.04 | `libv8-dev` | `-DV8_COMPRESS_POINTERS=OFF` |
| macOS | Homebrew `v8` | Match the installed formula's V8 ABI |

Add the platform options to the first command:

```console
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The checked-in Visual Studio solution uses its own pinned NuGet packages.
Restore those packages before building. It uses CMake to generate the same
configuration header under its architecture-specific output directory.

### Using the library

A parent project may provide `V8::V8` before `add_subdirectory(v8pp)` and link
`v8pp`. For an installation, make the matching `V8::V8` target or V8 package
available, call `find_package(v8pp 3 CONFIG REQUIRED)` and link `v8pp::v8pp`.
The target exports C++23, the V8 ABI definitions and MSVC `/Zc:__cplusplus`.
Compiler warning and RTTI options stay private to v8pp targets.

Header-only users of `v8pp::context` must compile `v8pp/context.cpp` once.
It is included under the installed include directory in header-only mode.

### CMake options

| Option | Default | Description |
|--------|---------|-------------|
| `BUILD_SHARED_LIBS` | ON | Build as shared library |
| `BUILD_TESTING` | OFF | Build tests and check each public header independently |
| `BUILD_BENCHMARKS` | OFF | Build `v8pp_bench` |
| `V8PP_HEADER_ONLY` | 0 | Header-only library mode |
| `V8PP_ISOLATE_DATA_SLOT` | 0 | Isolate data slot for v8pp shared data |
| `V8PP_PRETTIFY_TYPENAMES` | 1 | Prettier type names (disable for max performance) |
| `V8PP_ENABLE_MANAGED_WRAPPERS` | OFF | Enable opt-in CppHeap registrations for the supported Windows x64 V8 build |
| `V8PP_ENABLE_DISPATCH_DIAGNOSTICS` | OFF | Collect counters for native binding dispatch |
| `V8_COMPRESS_POINTERS` | ON | V8 compressed pointers ABI |
| `V8_ENABLE_SANDBOX` | OFF | V8 sandboxing |

The portable wrapper backend is the default. Managed wrappers require MSVC
on Windows x64 and the pinned V8 12.9.202.28 Release monolith with pointer
compression enabled and the sandbox disabled. After the platform owner
initializes cppgc, pass that platform in
`v8pp::context::options::managed_wrapper_platform` when creating a new
isolate. Borrowed isolates retain the wrapper backend selected by their host.

## Binding example

After the host initializes V8, create a context and a handle scope.
Use a module to publish functions and a class template together.

```c++
#include <v8pp/class.hpp>
#include <v8pp/context.hpp>
#include <v8pp/module.hpp>
#include <stdexcept>

struct Counter
{
    explicit Counter(int initial) : value(initial) {}
    int increment(int amount) { return value += amount; }
    int value;
};

void run_example()
{
    v8pp::context ctx;
    auto* isolate = ctx.isolate();
    v8::HandleScope scope(isolate);

    v8pp::class_<Counter> counter(isolate);
    counter.ctor<int>().var("value", &Counter::value).function("increment", &Counter::increment);

    v8pp::module api(isolate);
    api.class_("Counter", counter).function("twice", [](int i) { return 2 * i; });
    ctx.module("api", api);

    v8::TryCatch caught(isolate);
    auto result = ctx.run_script("const c = new api.Counter(40); c.increment(api.twice(1))");
    if (result.IsEmpty() || caught.HasCaught())
    {
        throw std::runtime_error("Counter example failed");
    }
}
```

## Function overloading and defaults

Pass multiple callables to `function`. Use `with_defaults` for one entry
in an overload set, or pass `defaults` directly for a single callable.

```c++
v8pp::module m(isolate);
m.function("combine",
    v8pp::with_defaults([](int a, int b) { return a + b; }, v8pp::defaults(10)),
    [](std::string const& s) { return s + s; });
m.function("scale", [](int x, int factor) { return x * factor; }, v8pp::defaults(2));
```

## Symbol protocols and iterators

```c++
v8pp::class_<MyClass> my_class(isolate);
my_class
    .ctor<int>()
    .to_string_tag("MyClass")                      // Symbol.toStringTag
    .to_primitive(&MyClass::value_of)               // Symbol.toPrimitive
    .iterable(&MyClass::begin, &MyClass::end);      // Symbol.iterator → for...of
```

## Promise support

```c++
v8pp::promise<int> p(isolate);
v8::Local<v8::Promise> js_promise = p.get_promise();  // return this to JS

// later, from C++:
p.resolve(42);
// or: p.reject("something went wrong");
```

## Type conversion table

| C++ Type | V8 / JS Type |
|----------|-------------|
| `bool`, integral, floating-point | `Boolean`, `Number` |
| `int64_t`, `uint64_t` | Reads `Number` or `BigInt`. Returns `Number`, which can lose integer precision beyond 2⁵³. |
| `std::string`, `std::string_view`, `char const*` | `String` |
| `enum` / `enum class` | `Number` |
| `std::vector`, `std::list`, `std::deque`, etc. | `Array` |
| `std::set`, `std::unordered_set` | `Array` |
| `std::map`, `std::unordered_map` | `Object` |
| `std::array<T,N>` | `Array` |
| `std::tuple<Ts...>` | `Array` |
| `std::pair<K,V>` | `[key, value]` |
| `std::optional<T>` | `T` or `undefined` |
| `std::variant<Ts...>` | Alternative selected by the JavaScript value kind |
| `std::shared_ptr<T>` | Wrapped object |
| `std::vector<uint8_t>` | `ArrayBuffer` |
| `std::span<T>` | TypedArray (`Uint8Array`, `Float32Array`, etc.) |
| `std::filesystem::path` | `String` |
| `std::chrono::duration` | `Number` (milliseconds) |
| `std::chrono::time_point` | `Number` (epoch ms) |
| `v8::Local<T>`, `v8::Global<T>` | Pass-through |
| Any `class_<T>`-bound class | Wrapped object |
| `v8pp::promise<T>` | `Promise` |

## Class binding

```c++
v8pp::class_<MyClass> my_class(isolate);
my_class
    .ctor<int, std::string>()
    .function("method", &MyClass::method)
    .property("prop", &MyClass::get_prop, &MyClass::set_prop)
    .const_property("id", &MyClass::id)     // evaluated once, read-only
    .var("field", &MyClass::field)
    .const_("MAX", 100);
```

## Node.js addons and plugins

See the [Node.js build instructions](docs/addons.md) and [addon examples](examples/).
The embedded `v8pp::context` also provides `require()` for native plugins.
The [console plugin](plugins/console.cpp) uses `V8PP_PLUGIN_INIT` to export its
initialization function. See [plugin lifetime and configuration](docs/plugins.md).

## External C++ objects

- `class_<T>::reference_external(isolate, ptr)` borrows the object. Call
  `unreference_external` before destroying it while its wrapper is registered.
- `class_<T>::import_external(isolate, ptr)` transfers responsibility on successful
  registration. The caller retains responsibility if import fails.
- `class_<T>::create_object(isolate, args...)` constructs an object for the binding.

See [compile-time configuration](docs/config.md) for slot ownership and plugin settings.

## License

[Boost Software License 1.0](LICENSE_1_0.txt)

## Upstream

[pmed/v8pp](https://github.com/pmed/v8pp) — original project by [pmed](https://github.com/pmed)

## Alternatives

* [nbind](https://github.com/charto/nbind)
* [vu8](https://github.com/tsa/vu8)
* [v8-juice](http://code.google.com/p/v8-juice/)
