# Node.js addons

Use the [addon examples](../examples/) when Node.js owns the isolate and
loads your C++ code with `require()`. For a standalone V8 host that loads
native modules, follow [Native plugins](plugins.md).

## Building an addon

Start at the repository root with CMake, Node.js, [node-gyp](https://github.com/nodejs/node-gyp)
and a C++23 toolchain with exceptions enabled. The examples use Node's V8
headers and the header-only build of v8pp. You can skip the standalone V8 SDK.

```console
cmake -DV8PP_HEADER_ONLY=ON -DV8PP_CONFIG_FILE=out/node/v8pp/config.hpp -P cmake/ConfigHeader.cmake
cd "examples/01 hello world"
node-gyp rebuild
node hello.js
node test.js
```

`node hello.js` prints `world`. The test runs that script in two successive
workers and exits silently on success. The second worker loads the addon
after the first environment has closed.

Generate the header once for the checkout. The shared [gyp settings](../examples/v8pp.gypi)
look for `v8pp/config.hpp` under `out/node`. For each other example, run
`node-gyp rebuild` and `node test.js` from its own directory. If you have a
local Node SDK, pass `--nodedir` to point node-gyp at the matching SDK root.
Rebuild after changing Node versions. The examples have been exercised with
Node.js 24 on Linux.

## Choosing an example

| Example | What to look for |
| --- | --- |
| [01 Hello world](../examples/01%20hello%20world/hello.cc) | Expose `hello()` on the exports object. |
| [02 Arguments](../examples/02%20arguments/addon.cc) | Convert two JavaScript numbers to C++ arguments and return their sum. |
| [03 Callbacks](../examples/03%20callbacks/addon.cc) | Call a JavaScript function and preserve the original exception if it throws. |
| [04 Object factory](../examples/04%20object%20factory/addon.cc) | Return a plain object with a `msg` property. |
| [05 Function factory](../examples/05%20function%20factory/addon.cc) | Return a native function that JavaScript can call later. |
| [06 Wrapped objects](../examples/06%20wrapped%20objects/addon.cc) | Construct a C++ object with `new addon.MyObject(10)`. |
| [07 Wrapped object factory](../examples/07%20wrapped%20objects%20factory/addon.cc) | Create a wrapper in C++ with `class_<T>::create_object`. |
| [08 Passing wrapped objects](../examples/08%20passing%20wrapped%20objects/addon.cc) | Pass two wrapped objects to a function taking C++ references. |

## Environment lifetime

Each example exports Node's versioned initializer so another worker can
initialize a library that is already loaded. The [shared helper](../examples/addon.hpp)
gets the isolate from the supplied context, preserves [JavaScript exceptions](exceptions.md)
and registers an environment cleanup hook.

The examples load no native plugins and assume exclusive use of the isolate's
v8pp bindings. The hook calls `v8pp::dispose_bindings`, which affects the entire
isolate. If several addons share bindings, coordinate their
[teardown](context.md#disposing-a-borrowed-isolate) so the last user releases
them. Node owns isolate disposal. See [Node's addon lifecycle](https://nodejs.org/docs/latest-v24.x/api/addons.html).
