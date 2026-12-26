# v8pp

[![CMake builds and tests for C++23](https://github.com/MangelSpec/v8pp/actions/workflows/cmake.yml/badge.svg?branch=c%2B%2B23)](https://github.com/MangelSpec/v8pp/actions/workflows/cmake.yml?query=branch%3Ac%2B%2B23)

**C++23 bindings for [V8](https://v8.dev/).** Expose native functions and classes
to JavaScript, call scripts from C++, or build a Node.js addon. This fork of
[pmed/v8pp](https://github.com/pmed/v8pp) adds overloads, per-object snapshots
and checks that keep JavaScript from calling retired native bindings.

[Run your first script](docs/quickstart.md) · [Build and link](docs/config.md) ·
[Node.js addons](docs/addons.md) · [Upgrade to C++23](docs/index.md#upgrading-to-c23) ·
[All guides](docs/index.md)

## A live field and a snapshot

Suppose JavaScript needs both the current counter and its starting value.
Bind the same C++ member twice. `var` reads the live field and `const_property`
captures it once when v8pp creates the wrapper.

```cpp
#include <v8pp/class.hpp>
#include <v8pp/context.hpp>

struct Counter
{
    explicit Counter(unsigned start) : value(start) {}
    void add(unsigned amount) { value += amount; }
    unsigned value;
};

void bind_counter(v8pp::context& ctx)
{
    v8pp::class_<Counter> counter(ctx.isolate());
    counter.ctor<unsigned>()
        .var("value", &Counter::value)
        .const_property("initial", &Counter::value)
        .function("add", &Counter::add, v8pp::defaults(1u));
    ctx.class_("Counter", counter);
}
```

Call `bind_counter(ctx)` in an entered context with a live `v8::HandleScope`.
JavaScript can now construct and update a C++ object.

```js
const c = new Counter(40);
c.add();            // Uses the default amount of 1.
c.add(2);
c.value;            // 43
c.initial;          // 40, a read-only own property
Object.keys(c);     // ["initial"]
```

The [standalone example](docs/quickstart.md) shows where to initialize V8,
enter the context, run a script and check its result.

## What this fork adds

- **Function dispatch.** [Register overloads and defaults](docs/wrapping.md#overloads-and-defaults)
  under one JavaScript name. If an argument getter throws, the caller receives
  the [original JavaScript exception](docs/exceptions.md).
- **Native lifetimes.** [Borrow, transfer or share objects](docs/wrapping.md#native-object-ownership).
  Live methods and accessors check their receiver. Removing a binding also
  revokes saved callbacks, even if you register the same class again.
- **JavaScript protocols.** Make a native collection work with
  [`for...of` and spread](docs/wrapping.md#symbols-and-iteration), map
  [ranges to arrays](docs/convert.md#mapping-ranges) or return a
  [Promise](docs/utilities.md#promises).
- **Data conversion.** Pass [byte vectors and numeric spans](docs/convert.md#binary-data)
  as `ArrayBuffer` and typed arrays. The [conversion table](docs/convert.md#conversion-reference)
  also covers paths, time points, optionals and variants.
- **Repeated execution.** [Compile a script once](docs/context.md#reusing-a-script)
  or [share values between contexts](docs/context.md#sharing-state-between-contexts)
  on the same isolate.
- **Numeric calls.** Opt eligible integer [functions](docs/wrapping.md#opting-in-to-numeric-fast-calls)
  and [methods or getters](docs/wrapping.md#fast-integer-methods-and-getters) into V8 fast calls.
  `v8pp::fast_fn` uses checked callbacks. [Measure dispatch](docs/cpp-style.md#review-and-performance-checks)
  with your V8 build and workload.

## Building and testing

Use a C++23 compiler and standard library, CMake 3.20 or newer, and V8 headers
that match the runtime.

**Rebuild the library, host and plugins together when upgrading.** The C++23
update changes internal registry and context layouts. Match the generated
`v8pp/config.hpp`, isolate slots, V8 ABI and C++ runtime across modules.

For example, on Ubuntu with Ninja and `libv8-dev` built without pointer
compression, run these commands from the repository root.

```sh
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DV8_COMPRESS_POINTERS=OFF
cmake --build out/release
ctest --test-dir out/release --output-on-failure --no-tests=error
```

See the [shared V8 recipes for Windows, macOS and Linux](docs/config.md#shared-v8)
or the [Windows Release monolith recipe](docs/config.md#windows-monolith).
Windows plugin tests need shared V8.

### Using the library

Link `v8pp` after `add_subdirectory(v8pp)` or `v8pp::v8pp` after
`find_package(v8pp 3 CONFIG REQUIRED)`. An embedder can supply its own
`V8::V8` target. In [header-only mode](docs/config.md#header-only-mode),
compile `v8pp/context.cpp` once if you use `v8pp::context`.

See [CMake integration](docs/config.md#link-v8pp) for both paths and
[CMake options](docs/config.md#cmake-options) for ABI settings, isolate slots
and [managed wrappers](docs/config.md#managed-wrappers). For a host that
loads native modules with `require()`, see [plugins](docs/plugins.md).

## Contributing

Start with the [C++23 engineering guide](docs/cpp-style.md) for public API
contracts, [focused tests](docs/cpp-style.md#choosing-a-test-group) and
[benchmarks](docs/cpp-style.md#review-and-performance-checks). When reporting a problem
with a binding, include the smallest C++ registration and JavaScript call that
reproduce it, the expected result and the versions and build options printed
by [the test runner](docs/config.md#build-and-test).

## License and credits

Based on [Pavel Medvedev’s v8pp](https://github.com/pmed/v8pp).
See the [Boost Software License 1.0](LICENSE_1_0.txt) and the
[original notices](COPYING), including the [MIT license for vu8](LICENSE.vu8.txt).
