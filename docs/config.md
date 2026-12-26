# Building and configuring v8pp

Use a C++23 compiler and standard library, C++ exceptions, CMake 3.20 or newer,
and headers and libraries from the same V8 build. If your application already
provides `V8::V8`, go to [Link v8pp](#link-v8pp). For Node.js, follow the
[addon guide](addons.md) to use Node's V8 headers.

The C++23 update changes the registry and context layouts. Rebuild the host,
v8pp and [plugins](plugins.md) together. Match the architecture, compiler,
standard library, runtime and V8 ABI across all of them.

## Shared V8

Choose one Ninja configuration below, then [build and test](#build-and-test).
Run commands from the repository root. Start a fresh build directory when
changing SDKs. The examples follow the [CI configurations](../.github/workflows/cmake.yml).
Check pointer compression and sandbox settings against your V8 binary.

**Ubuntu** with `libv8-dev`

```sh
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DV8_COMPRESS_POINTERS=OFF
```

**macOS** with Homebrew `v8`

```sh
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DCMAKE_PREFIX_PATH="$(brew --prefix v8)"
```

**Windows** in a Visual Studio 2022 x64 developer PowerShell

```powershell
nuget install v8-v143-x64 -Version 13.0.245.25 -OutputDirectory out/release
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DV8_ENABLE_SANDBOX=ON
```

On Windows the [V8 finder](../cmake/FindV8.cmake) looks in the build directory
first and copies the matching runtime DLLs from the NuGet redistributable.

## Windows monolith

In an x64 developer PowerShell, set `V8_ROOT` to a V8 checkout with the
Release monolith built under `out/x64.release`. This example uses pointer
compression, no sandbox and the static MSVC runtime.

```powershell
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=ON `
  "-DCUSTOM_V8_INCLUDE_PATH_ABS=$env:V8_ROOT/include" `
  "-DCUSTOM_V8_LIB_PATH_ABS=$env:V8_ROOT/out/x64.release/obj/v8_monolith.lib"
```

Keep `BUILD_SHARED_LIBS=OFF` for this configuration. Linking the monolith
into both the executable and a DLL creates separate V8 runtimes. CMake skips
runtime tests for that combination. Use [shared V8](#shared-v8) to test
dynamic plugins on Windows.

## Build and test

```console
cmake --build out/release
out/release/v8pp_test --version --test test_context --test test_class
ctest --test-dir out/release --output-on-failure --no-tests=error
```

The build includes `v8pp_header_checks`, which compiles each public header
independently. The second command reports the V8 and v8pp versions, build
options and wrapper backend, then runs two [named groups](../test/main.cpp).
Repeat `--test` for each [group you want](cpp-style.md#choosing-a-test-group).
Running `v8pp_test --version` alone also runs the full set of groups.
CTest runs all configured tests,
including JavaScript plugin tests when the plugin targets are available.

### Visual Studio solution

The checked-in [solution](../v8pp.sln) uses its own [pinned NuGet packages](../v8pp/packages.config).
Restore them from the repository root with the v143 toolset and CMake on `PATH`.

```powershell
nuget restore v8pp.sln
msbuild v8pp.sln /p:Configuration=Release /p:Platform=x64
bin/x64/Release/test.exe --version --test test_context
```

MSBuild runs [ConfigHeader.cmake](../cmake/ConfigHeader.cmake) to write
`bin/x64/Release/generated/v8pp/config.hpp` for this configuration.

## Link v8pp

These examples assume an existing executable target named `host`. The v8pp
target propagates C++23, include paths, V8 linkage, ABI definitions and MSVC
`/Zc:__cplusplus`. Warning and RTTI settings stay private to the library.
Match the host's runtime to V8. For the Release monolith above, set
`CMAKE_MSVC_RUNTIME_LIBRARY` to `MultiThreaded` (`/MT`) before creating
targets and configure with `-DBUILD_SHARED_LIBS=OFF`.

### From a checkout

Place the checkout in a subdirectory named `v8pp`. Define your SDK's
`V8::V8` target first if you have one. It takes precedence over custom
library paths and package discovery. Set the [ABI options](#cmake-options)
to match it before adding the subdirectory.

```cmake
add_subdirectory(v8pp)
target_link_libraries(host PRIVATE v8pp)
```

Without an existing `V8::V8`, the [build](../v8pp/CMakeLists.txt) uses
the [custom SDK paths](#windows-monolith) if supplied. Otherwise it looks
for a V8 configuration package under vcpkg or uses the bundled V8 finder.

### From an installation

Install the configured build into a local prefix.

```console
cmake --install out/release --prefix out/install
```

Add the absolute path to `out/install` to the host's `CMAKE_PREFIX_PATH`.
Provide a matching `V8::V8` target before calling `find_package`. If it is
absent, the installed package calls `find_dependency(V8)` to find it.
The installation does not bundle V8 or retain the original SDK paths.

```cmake
find_package(v8pp 3 CONFIG REQUIRED)
target_link_libraries(host PRIVATE v8pp::v8pp)
```

### Header-only mode

Configure v8pp with `-DV8PP_HEADER_ONLY=ON`. Keep the same link command
so the host gets the generated header, inline implementations and V8 dependency.
If you use [`v8pp::context`](context.md), compile `context.cpp` once in the
host. For the checkout above, use the source in the subdirectory.

```cmake
target_sources(host PRIVATE v8pp/v8pp/context.cpp)
```

For a header-only installation, use the copy under the installed include directory.

```cmake
get_target_property(v8pp_include_dir v8pp::v8pp INTERFACE_INCLUDE_DIRECTORIES)
target_sources(host PRIVATE "${v8pp_include_dir}/v8pp/context.cpp")
```

## CMake options

Pass `-DNAME=VALUE` at configure time. CMake generates `v8pp/config.hpp`
from [config.hpp.in](../v8pp/config.hpp.in). Use the same generated
configuration in every module. Reserve the selected isolate slots exclusively
for v8pp and choose indices within the SDK's slot count.

| Option | Default | Effect |
| --- | --- | --- |
| `BUILD_SHARED_LIBS` | `ON` | Build compiled v8pp as a shared library and enable sample plugins when testing. |
| `BUILD_TESTING` | `OFF` | Build the test runner and standalone header checks. |
| `BUILD_BENCHMARKS` | `OFF` | Build [`v8pp_bench`](cpp-style.md#review-and-performance-checks). |
| `BUILD_DOCUMENTATION` | `OFF` | Build the [guides and API reference](index.md#api-reference) with Doxygen. |
| `V8_COMPRESS_POINTERS` | `ON` | Define `V8_COMPRESS_POINTERS` and `V8_31BIT_SMIS_ON_64BIT_ARCH`. |
| `V8_ENABLE_SANDBOX` | `OFF` | Define `V8_ENABLE_SANDBOX` for a sandbox-enabled SDK. |
| `V8PP_HEADER_ONLY` | `OFF` | Use an interface target and inline implementations. |
| `V8PP_SKIP_INSTALL` | Unset | Set to `ON` if the parent project handles library and documentation installation. |
| `V8PP_ISOLATE_DATA_SLOT` | `0` | Reserve the binding registry slot on each isolate. |
| `V8PP_ENABLE_MANAGED_WRAPPERS` | `OFF` | Compile support for [managed wrappers](#managed-wrappers). |
| `V8PP_MANAGED_WRAPPERS_DATA_SLOT` | `1` | Reserve a distinct slot on managed isolates. |
| `V8PP_PRETTIFY_TYPENAMES` | `ON` | Shorten type names in diagnostics without changing type identity. |
| `V8PP_ENABLE_DISPATCH_DIAGNOSTICS` | `OFF` | Count dispatch operations per thread. Leave off for timings. |
| `V8PP_PLUGIN_INIT_PROC_NAME` | `v8pp_module_init` | Name the exported [plugin entry point](plugins.md). |
| `V8PP_PLUGIN_SUFFIX` | `CMAKE_SHARED_MODULE_SUFFIX` | Set the filename suffix for `require()`. |

## Managed wrappers

The portable backend is the default. To enable the optional CppHeap backend,
add `-DV8PP_ENABLE_MANAGED_WRAPPERS=ON` to the [Windows monolith](#windows-monolith)
configuration. It requires compiled v8pp, MSVC x64 and the pinned V8
**12.9.202.28** Release build. Keep `v8_monolith.ninja` next to the library.
CMake checks its GN definitions for the required V8 and cppgc ABI.

The [platform owner](../test/v8_runtime.hpp) calls `cppgc::InitializeProcess()`
after V8 initialization and `cppgc::ShutdownProcess()` after the last managed
isolate is destroyed, before disposing V8. Pass the platform pointer in
`v8pp::context::options::managed_wrapper_platform` when creating a new isolate.
A borrowed isolate keeps the backend selected by its host. Check the selection
with `v8pp::context::has_managed_wrappers(isolate)`.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| CMake cannot find V8 | Supply the host's `V8::V8` target before `add_subdirectory` or follow the [SDK discovery instructions](#shared-v8). A v8pp installation still needs a V8 dependency. |
| The compiler cannot find `v8pp/config.hpp` | Link the [CMake target](#link-v8pp) so both the source and build include paths are present. For Node.js, [generate the header](addons.md#building-an-addon) before invoking node-gyp. |
| The linker cannot find `v8pp::context` methods | In [header-only mode](#header-only-mode), add `context.cpp` once. In compiled mode, link the library that matches the generated configuration. |
| The Windows linker reports mismatched runtime libraries | Check the host, plugins, library and SDK for a mix of `/MT` and `/MD` or of Debug and Release binaries. Use a fresh build directory after switching SDKs. |
| CTest cannot find `v8pp_js_test` | Enable `BUILD_TESTING` and `BUILD_SHARED_LIBS`. For [Windows plugins](plugins.md#running-the-sample-plugins), use shared V8. |
