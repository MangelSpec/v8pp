# C++23 in v8pp

This is the adoption audit for the [Chopper C++ guide](https://style.chopper.dev/cpp/),
revision 2026.10 and subsequent digest edits. Apply it to the library, plugins, tests,
benchmarks and native addon examples. The section numbers below refer to the
[rules digest](https://style.chopper.dev/cpp/rules.md).

## Build and public surface

| Sections | Adopted here | Project-specific decision |
| --- | --- | --- |
| 02, 19 | C++23, strict warnings, UTF-8, consistent build settings and warnings as errors in CI | Keep CMake, the Visual Studio solution and node-gyp. Match the V8 runtime, including the static CRT for the Windows monolith. |
| 03, 04, 07 | Self-contained headers, project-relative includes, scoped platform code and prefixed configuration macros | Keep the installed `v8pp/` tree and its `.hpp` and `.ipp` split. Public headers work without a PCH. Generate `v8pp/config.hpp` from one template. |
| 05, 06 | Clear names, braces on controlled statements, type-attached pointers and references, UTF-8 source | Preserve the public snake_case API, trailing underscores on private members, tabs and Allman braces. The root formatter uses a 140-column limit. |
| 08, 09, 10 | Explicit ownership, initialized fields, deliberate special members, small value arguments and explicit captures | Keep raw pointer traits, V8 handles, public output parameters, aggregate options and existing conversion operators. A native pointer can be borrowed or transferred. |
| 11, 17 | Translate errors at boundaries, preserve the first failure and check fallible operations | Keep throwing C++ conversions and the existing optional and boolean alternatives. Use the host's diagnostics. Avoid adding a logger, formatting dependency or exception policy to consumers. |
| 12, 13, 14 | Compile-time constants and dispatch, constrained templates, preallocated storage and measured hot paths | Preserve `convert<T>` and trait specialization points. Only promise `noexcept` where all selected operations support it. |
| 15, 16 | Serialize shared state, document thread affinity, isolate operating system calls and pair allocations with their deleters | Use V8's isolate lock. Keep the existing C++ plugin ABI and its unmangled entry point. Hosts and plugins must agree on compiler, CRT, V8 and v8pp configuration. |
| 18, 20, 21 | Focused regressions, real integration tests, comments on constraints, scoped reviews | Keep the separate CTest runner and named groups. Do not ship test fixtures or introduce another test framework. Check observable behavior before accepting formatting or performance changes. |

The starter project's application loop, graphics backends, long-lived worker pool, asset layout
and Premake scaffolding have no counterpart in this library.

## Binding and lifetime rules

- Compile public headers using only their target usage requirements. The CMake target propagates
  `cxx_std_23`, the V8 dependency, ABI definitions and accurate MSVC `__cplusplus`.
  Keep warning and RTTI settings private. Guard Windows macros and restore the caller's
  `min` and `max`. Keep native paths as `std::filesystem::path` at file operations.
  JavaScript filenames are UTF-8. V8's UTF-16 API and existing wide-string conversions
  require the corresponding character types.
- Use `const` for observations, `constexpr` for constants and `requires` for dependent API
  selection. Prefer ordinary functions where runtime polymorphism and templates add no value.
  Constrain new overloads without excluding user-defined converters. Forward a callable
  once into its owner. An lvalue registration must leave the caller's capture usable.
- A `v8::Local` must stay in a live handle scope. This also applies to handles inside
  tuples, variants and containers. Escape a single result or build the result in the
  caller's scope. Reset persistent handles on their owning isolate before disposal.
- Keep the owner of any view or pointer alive through its final use. Use `std::string`
  for text returned through `get_option`, `context_store::get` and nested conversions.
  A bare view or character pointer cannot own temporary converted text. A direct
  `auto text = v8pp::from_v8<std::string_view>(isolate, value)` keeps the conversion owner.
  Convert a callback's return value before its argument owners and any implicit conversion
  temporaries expire. See [string conversions](convert.md#strings).
- `reference_external` leaves ownership with the caller. A successful `import_external`
  transfers responsibility for the supplied object to the binding. Failed import keeps it
  with the caller. Dispose factory results on failed publication. Keep the original module's
  deleter and the plugin image alive until all callbacks and native objects are gone.
- Script entry points translate C++ failures to JavaScript. If a conversion, accessor or
  proxy already raised an exception, preserve that exception and skip later work. Use
  `ToLocal`, `FromMaybe` or an explicit check when failure is possible. Use checked extraction
  only when the operation is guaranteed to succeed. Mark results `[[nodiscard]]` when
  discarding them is always a bug. Fluent calls and deliberate probes may ignore results.
- Binding guards check explicit conversion results before invocation. Native parameter
  construction occurs inside the C++ call expression. If a copy/move constructor or implicit
  conversion raises a JavaScript exception and invocation must stop, it must also throw a
  C++ exception. `ThrowException` alone does not unwind C++; callback boundaries preserve
  the pending JavaScript exception during native unwinding.

## Isolates and cleanup

- Serialize operations on an isolate, including moves, resets and destruction. Use the host's
  isolate, handle and context scopes. Hosts that share an isolate across threads also need
  `v8::Locker`. Independent isolates must be able to make progress concurrently.
- The configured isolate slot owns the binding registry, active dispatches and deferred work.
  Keep process-wide state minimal. Explain any relaxed atomics. Avoid locks across user code.
  Worker failures must reach the test thread before teardown.
- A callback can trigger cleanup or rebind the same type. Authenticate its receiver before
  using a native pointer and recheck retirement after reentrant work. Keep the original
  wrapper before the first overload probe. A rejected probe or conversion can change
  a delegate's prototype or reuse a native address.
  A pending JavaScript exception stops overload probes and factory publication. Keep live callback data
  pinned through invocation. In a weak first pass reset the handle and retain the record for
  the second pass. Queue callback records without allocating in a destructor. Run user
  destructors outside GC with a live context.
- `cleanup` retires the current bindings on a reusable isolate. Contexts and stores share these
  bindings until the last owner goes away. A host disposing a borrowed isolate calls
  `dispose_bindings` in a live context, exits V8 scopes, disposes the isolate and only then
  releases the returned plugin images. The owning `context` handles that sequence itself.
  Wait for callbacks and native destructors to return and leave host V8 scopes before
  destroying or move-assigning over an owning context. Final disposal during native
  dispatch is rejected. An exception escaping either operation terminates the process.

## Choosing a test group

Start with a [test build](config.md#build-and-test). Select the groups that
exercise the changed behavior and check a caller that uses the public headers.
This example checks method dispatch and stale receivers.

```console
out/release/v8pp_test --version --test test_class --test test_overload
```

| What changed | Relevant groups |
| --- | --- |
| Arguments, results and exception identity | `test_convert`, `test_call_from_v8`, `test_call_v8`, `test_throw_ex` |
| Functions, overloads and numeric fast calls | `test_function`, `test_overload`, `test_fast_api` |
| Modules, fields and property descriptors | `test_module`, `test_property`, `test_object`, `test_class` |
| Raw and shared wrappers, reentrant cleanup | `test_ptr_traits`, `test_class`, `test_gc_stress`, `test_adversarial` |
| Contexts, stores and isolate access | `test_context`, `test_context_store`, `test_thread_safety` |
| Symbols, iteration and promises | `test_symbol`, `test_promise` |
| JSON, type information and utility helpers | `test_json`, `test_type_info`, `test_utility` |

For changes to shared implementation headers, exercise compiled and
[header-only builds](config.md#header-only-mode). For module loading, run
the [plugin scripts](plugins.md#running-the-sample-plugins) with shared V8.

## Review and performance checks

Format with the repository's [clang-format configuration](../.clang-format) and use the
[clang-tidy profile](../.clang-tidy) on a translation unit that instantiates the
changed code. For a configured Ninja Release build with tests enabled,
run the following from the repository root.

```console
cmake -S . -B out/release -DBUILD_BENCHMARKS=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
clang-format-19 --dry-run --Werror v8pp/class.hpp test/test_class.cpp
clang-tidy -p out/release test/test_class.cpp
cmake --build out/release --target v8pp_header_checks v8pp_test v8pp_bench
ctest --test-dir out/release --output-on-failure --no-tests=error
out/release/v8pp_bench --numeric-calls
out/release/v8pp_bench --property-scale 10000 mixed shuffled fast-member
out/release/v8pp_bench --binding-scale 10000 mixed shuffled value shared getter
out/release/v8pp_bench --member-scale 10000 mixed shuffled lookup shared optimized getter
```

Use a current clang-tidy. Check its compile arguments before interpreting diagnostics.
If clang-tidy parses an MSVC compilation database in an older language mode,
pass `--extra-arg=/std:c++latest` and check that it recognizes C++23 syntax.
Keep any necessary exception local to a single diagnostic and explain the invariant.
The standalone header targets build without a PCH or unity build. Windows also checks
the include order with and without pre-existing Windows macros.

For wrapper or conversion changes, compare to an unmodified build on the same machine
with the same compiler, V8, CRT, optimization and wrapper settings. Alternate the order,
warm up the code, compare repeated medians and verify checksums. Cover ordinary and fast
registrations, inherited receivers, child wrappers and both population sizes. Inspect
dispatch counters separately with `V8PP_ENABLE_DISPATCH_DIAGNOSTICS=ON`. Investigate
repeatable slowdowns before accepting a change. Keep counters off for timings.

Use `--numeric-calls` to compare an ordinary callback, `fast_fn` and
[`wrap_fast_function`](wrapping.md#opting-in-to-numeric-fast-calls).
The benchmark rotates the call order and verifies the native invocation
count and checksum. A diagnostic build reports checked and optimized
entries separately. A successful call alone cannot tell you which path V8 used.

Use `--member-scale` to compare `ordinary`, `tagged` (`fast_fn`) and
`optimized` ([fast integer members](wrapping.md#fast-integer-methods-and-getters)).
Choose `method` or `getter`, raw or shared ownership, and a direct `value` or
an ID-based `lookup`. The latter removes every seventeenth record after the
first pass. Check both the cold and warmed results across registrations.
Each timed read must invoke the native member exactly once, including misses.

Use `--binding-scale` to compare `var`, `getter`, `fast` and `snapshot` on the same
population. Choose `value` or `label` and `raw` or `shared`. The CSV separates the first
pass from warmed reads. `wrap_ms` includes native construction and filling the JavaScript
array. `heap_delta_bytes` measures the change in live V8 heap size after collection and
excludes native storage. To estimate when a snapshot pays for itself, divide the extra
wrapping time per object by the time saved per read, using the same units. Check that
[snapshot semantics](wrapping.md#fields-and-properties) suit the property before switching.
