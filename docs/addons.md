# Node.js addons

The [eight native examples](../examples) use this checkout, a C++23 toolchain with
exceptions, and Node's own V8 headers. Use a matching release of Node.js and
[node-gyp](https://github.com/nodejs/node-gyp). The examples have been exercised
with Node.js 24 on Linux.

Generate the header from the repository root, then build each example from its directory.

```console
cmake -DV8PP_HEADER_ONLY=ON -DV8PP_CONFIG_FILE=out/node/v8pp/config.hpp -P cmake/ConfigHeader.cmake
cd "examples/01 hello world"
node-gyp rebuild
node hello.js
node test.js
```

The first example prints `world`. Its test loads the addon in two successive workers.
The remaining examples use `node test.js` as their driver. When using a local Node SDK, pass the matching
`--nodedir` to node-gyp.

The shared [gyp settings](../examples/v8pp.gypi) select C++23 and exceptions.
Each example exports Node's versioned initializer so that a later worker can reuse a
loaded library. The [shared helper](../examples/addon.hpp) propagates JavaScript
exceptions and releases the example's bindings when the environment closes.
Each example assumes it owns its isolate's v8pp bindings.
Hosts with multiple addons sharing those bindings must coordinate cleanup across
all users of the isolate. See [Node's addon lifecycle](https://nodejs.org/docs/latest-v24.x/api/addons.html).
