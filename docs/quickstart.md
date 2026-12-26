# Run your first script

Build a small C++ program that calls `scale(21)` in JavaScript and prints
`42`. C++ supplies the function and its default multiplier. If you already
run V8 in your application, skip the process startup code and see
[using an existing isolate](context.md#using-an-existing-isolate). For Node.js, start with
[the addon examples](addons.md).

## Create the host

Use a C++23 toolchain, CMake 3.20 or newer, Ninja and a [matching V8 SDK](config.md).
In an empty application directory, get the C++23 branch of this fork.

```sh
git clone --branch c++23 https://github.com/MangelSpec/v8pp.git v8pp
```

Save the following as `CMakeLists.txt` at the application root, beside
the `v8pp` directory. Put `main.cpp` next to that new file.

```cmake
cmake_minimum_required(VERSION 3.20)
project(hello LANGUAGES CXX)

add_subdirectory(v8pp)
add_executable(hello main.cpp)
target_link_libraries(hello PRIVATE v8pp)

if(V8PP_HEADER_ONLY)
    target_sources(hello PRIVATE v8pp/v8pp/context.cpp)
endif()
```

The `v8pp` target provides the generated configuration, include paths,
language level and V8 dependency. The extra source is needed only for a
[header-only host that uses `context`](config.md#header-only-mode).

## Write main.cpp

This example uses a V8 build with built-in startup data. If your SDK ships
a separate snapshot or ICU data file, initialize it as required by that SDK
before starting V8.

```cpp
#include <exception>
#include <iostream>

#include <libplatform/libplatform.h>
#include <v8pp/context.hpp>
#include <v8pp/convert.hpp>

int run()
{
    v8pp::context ctx(v8pp::context::options{ .add_default_global_methods = false });
    auto* isolate = ctx.isolate();
    v8::HandleScope handles(isolate);
    v8::TryCatch errors(isolate);

    ctx.function("scale", [](double x, double factor) { return x * factor; }, v8pp::defaults(2.0));
    auto result = ctx.run_script("scale(21)", "example.js");
    if (result.IsEmpty() || errors.HasCaught())
    {
        if (errors.HasCaught())
        {
            v8::String::Utf8Value message(isolate, errors.Exception());
            std::cerr << (*message ? *message : "JavaScript exception") << '\n';
        }
        return 1;
    }

    std::cout << v8pp::from_v8<double>(isolate, result) << '\n';
    return 0;
}

int main()
{
    auto platform = v8::platform::NewDefaultPlatform();
    v8::V8::InitializePlatform(platform.get());
    v8::V8::Initialize();

    int status = 1;
    try
    {
        status = run();
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n';
    }

    v8::V8::Dispose();
    v8::V8::DisposePlatform();
    return status;
}
```

`main` owns the process-wide platform. `run` creates a context that owns
and enters its isolate. The handle scope ends before the context is destroyed,
and all of that happens before `main` shuts down V8. Setting
`add_default_global_methods` to `false` leaves the native `require` and
file-based `run` helpers off this script's global object.

## Build and run

Run one of the following recipes from the directory containing `main.cpp`.
Use the [ABI settings](config.md#cmake-options) of your own V8 build if
they differ. Add `-DV8PP_HEADER_ONLY=ON` at configure time to try the other
library mode.

### Ubuntu with libv8-dev

```sh
cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DV8_COMPRESS_POINTERS=OFF
cmake --build out --target hello
./out/hello
```

### Windows with a Release monolith

Use an x64 developer PowerShell with `V8_ROOT` pointing to the V8 checkout
described in the [monolith recipe](config.md#windows-monolith). The host
and the static library both use the static MSVC runtime.

```powershell
cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DBUILD_SHARED_LIBS=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded `
  "-DCUSTOM_V8_INCLUDE_PATH_ABS=$env:V8_ROOT/include" `
  "-DCUSTOM_V8_LIB_PATH_ABS=$env:V8_ROOT/out/x64.release/obj/v8_monolith.lib"
cmake --build out --target hello
./out/hello.exe
```

## Check the result

The program should print `42`. Change the script to `scale(21, 3)` and
rebuild to get `63`. Try `throw new Error('test')` to see the exception
reported on standard error and a nonzero exit status.

To try the [counter example](../README.md#a-live-field-and-a-snapshot),
place its C++ code above `run`, replace `ctx.function(...)` with
`bind_counter(ctx);` and use `"const c = new Counter(40); c.add(3); c.value"`
as the script. The program now prints `43`. Change the last expression to
`c.initial` to read the snapshot, `40`.
