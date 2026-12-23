# v8pp

Read the [C++23 engineering guide](docs/cpp-style.md) before changing or reviewing C++.
It records how this fork applies the Chopper guide and where an existing contract takes precedence.

## Bindings and consumers

- Preserve the installed `<v8pp/...>` paths, public templates, pointer traits, overload selection,
  exception identity and JavaScript descriptors. Check a caller as well as the declaration.
  Support embedders that supply their own `V8::V8` CMake target.
- Use public examples in source, tests, documentation and commit messages.
  Keep downstream project names and local paths private.
- Keep V8 version differences in `v8pp/v8_compat.hpp` where possible. Match the host's V8 ABI,
  runtime, generated `config.hpp` and isolate data slots in every module. Rebuild plugins with the host.
- Trace a native object from registration to collection, reset and isolate disposal.
  Verify both raw and shared ownership. Keep the receiver checks and the retirement checks
  around every call into user code, including conversions and getters.
- Keep allocation, independent locks, unnecessary handle scopes and shared owner copies out
  of repeated property reads. Measure the actual JavaScript call path when changing dispatch.
- Update the CMake and Visual Studio source lists together. Header-only builds include
  implementations from `.ipp` files and compile `v8pp/context.cpp` once if using `context`.

## Verification

Start with the [build instructions](README.md#building-and-testing). Use matching Release
builds for performance comparisons and the managed backend. Run the smallest relevant test
group first. For example, from a configured Ninja build at `out/release` on Windows:

```powershell
cmake --build out/release --target v8pp_test v8pp_header_checks
out/release/v8pp_test.exe --test test_class --test test_gc_stress
ctest --test-dir out/release --output-on-failure --no-tests=error
```

- Exercise an edited template in a real caller. Check compiled and header-only modes
  for shared implementation changes. Use shared V8 for dynamic-plugin tests on Windows.
- Format changed C++ with clang-format 19 and review the root clang-tidy profile's findings.
  See [review and performance checks](docs/cpp-style.md#review-and-performance-checks).
- Report the toolchain, V8 configuration, behavior exercised and gaps. Preserve unrelated work.
  Commit or publish only when requested. Use a short imperative subject without a trailing period.
