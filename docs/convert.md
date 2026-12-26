# Data conversion

Use `v8pp::to_v8` to create a JavaScript value and `v8pp::from_v8<T>` to
read one. [`<v8pp/convert.hpp>`](../v8pp/convert.hpp) supplies the same
converters used by [bound functions and properties](wrapping.md). The examples
assume an entered [context](context.md) and a live `v8::HandleScope` on
`isolate`. Include the standard headers for the C++ types you use.

```cpp
auto number = v8pp::to_v8(isolate, 42);
auto text = v8pp::to_v8(isolate, "42");

int count = v8pp::from_v8<int>(isolate, number);         // 42
auto parsed = v8pp::try_from_v8<int>(isolate, text);     // std::nullopt
int fallback = v8pp::from_v8<int>(isolate, text, -1);    // -1
```

Choose how to handle a mismatch.

- `from_v8<T>` uses the converter's failure policy. For example, reading a
  string as an integer throws `v8pp::invalid_argument`. Reading an unrelated
  object as a wrapped pointer returns a null pointer.
- `try_from_v8<T>` returns an empty optional for a type mismatch. Nested
  conversions can still throw. For example, an array can have the wrong
  length for `std::array<T, N>` or contain an invalid element.
- `from_v8<T>(isolate, value, fallback)` uses the fallback only when
  `convert<T>::is_valid` fails. A value that passes this initial check can
  still fail conversion.

Getters, proxies and string coercion can run JavaScript. Check for a
[pending exception](exceptions.md) before treating a failed conversion as
an absent value.

## Conversion reference

| C++ type | JavaScript representation |
| --- | --- |
| `bool` | Boolean |
| Integers, floating-point types, enums | [Number](#numbers-and-time). A 64-bit integer also accepts BigInt input. |
| `std::chrono::duration`, `std::chrono::time_point` | [Milliseconds](#numbers-and-time) as a Number |
| Strings, string views, character pointers, `std::filesystem::path` | [String](#strings) |
| `std::optional<T>`, `std::variant<Ts...>` | [Optional value or selected alternative](#optional-values-and-variants) |
| `std::vector<T>`, `std::deque<T>`, `std::list<T>` | [Array](#arrays-and-objects), with a special case for byte vectors |
| `std::set<T>`, `std::unordered_set<T>` | Array in container iteration order |
| `std::array<T, N>`, `std::tuple<Ts...>`, `std::pair<K, V>` | Array of exactly the corresponding length |
| `std::map`, `std::unordered_map` | Object with a property for each key |
| `std::vector<uint8_t>` | [ArrayBuffer](#binary-data). Also accepts an ArrayBufferView. |
| `std::span<T>` of supported numeric types | [TypedArray](#binary-data), C++ to JavaScript only |
| `T*`, `T&`, `std::shared_ptr<T>` for a registered class | [Wrapped object](#wrapped-c-objects) |
| `v8::Local<T>` | Existing handle. Check the JavaScript type before casting. |
| `v8pp::promise<T>` | [Promise](utilities.md#promises), C++ to JavaScript only |

## Numbers and time

Boolean and numeric converters require the corresponding JavaScript type.
For integers up to 32 bits, conversion follows V8's signed or unsigned
32-bit rules, then narrows to the requested type. Fractional values can
truncate and oversized values can wrap. Enums use their underlying type.

The 64-bit integer converters accept an in-range Number or a losslessly
convertible BigInt. They always produce a Number. JavaScript cannot
represent every integer beyond ±2⁵³, so a large identifier may lose
precision on the way back to JavaScript.

Integral durations truncate fractional ticks toward zero. Time points round
input to the nearest epoch millisecond, with ties away from zero, before
scaling to the clock's ticks. If an integer step in either time conversion
is non-finite or out of range, `try_from_v8` returns `std::nullopt`
and `from_v8` throws `v8pp::invalid_argument`. Converting a time point back
to JavaScript truncates to whole milliseconds and throws
`std::overflow_error` if scaling overflows.

## Strings

Use `std::string` for UTF-8 and `std::u16string` for UTF-16. Windows also
supports UTF-16 `std::wstring`. The string overloads accept null-terminated
text or an explicit length in code units. Reading a non-string value can
invoke JavaScript's `ToString` conversion. To require an actual string,
check `!value.IsEmpty() && value->IsString()` first.

```cpp
auto name = v8pp::to_v8(isolate, "violet");
auto owner = v8pp::from_v8<std::string_view>(isolate, name);
std::string_view view = owner; // valid while owner is alive and unchanged

auto prefix = v8pp::to_v8(isolate, u"violet", 3);
auto letters = v8pp::from_v8<std::u16string>(isolate, prefix); // u"vio"
```

The direct `from_v8` result for a string view or character pointer owns the
converted text. Keep that result in an `auto` variable while using the view
or pointer. Assigning the temporary directly to a `std::string_view` or
`char const*` leaves it dangling at the end of the statement.

Bound functions can take a view or pointer and return part of the argument.
v8pp keeps the argument alive until the return value has been converted back
to JavaScript. Copy the text into an owning string before storing it for
later use. Also use owning strings for elements of containers, tuples,
variants and optionals converted from JavaScript. Those types store the
requested element type and cannot keep a temporary conversion owner alive.

## Optional values and variants

`from_v8<std::optional<T>>` treats an empty handle, `null` and `undefined`
as an empty optional. An empty `std::optional<T>` converts back to
`undefined`. With `try_from_v8<std::optional<T>>`, the outer optional reports
conversion success and the inner optional holds the value, if present.

Use a variant when `null` and `undefined` have different meanings.

```cpp
using field = std::variant<int, std::nullopt_t, std::monostate>;
auto clear = v8pp::from_v8<field>(isolate, v8::Null(isolate));      // std::nullopt_t
auto skip = v8pp::from_v8<field>(isolate, v8::Undefined(isolate)); // std::monostate
```

The JavaScript value kind determines which groups of alternatives v8pp
tries. Within a group, declaration order matters. For example, a small
positive integer can fit both a signed and an unsigned integer of the
same width. The first matching alternative wins. An unsupported input can
throw even with `try_from_v8`.

## Arrays and objects

Pass a sequence, two input iterators or an initializer list to `to_v8`.
Read the resulting array into a compatible sequence or set. Sets apply
their own ordering and duplicate rules.

```cpp
std::list<std::string> names{ "red", "green", "blue" };
auto colors = v8pp::to_v8(isolate, names.begin(), names.end());
auto labels = v8pp::from_v8<std::vector<std::string>>(isolate, colors);

auto values = v8pp::to_v8(isolate, { 1, 2, 3 });
auto rgb = v8pp::from_v8<std::array<int, 3>>(isolate, values);

std::map<std::string, int> counts{ { "red", 2 }, { "blue", 1 } };
auto object = v8pp::to_v8(isolate, counts);
auto copy = v8pp::from_v8<std::map<std::string, int>>(isolate, object);
```

Maps use JavaScript object properties. Keys that produce the same property
name overwrite each other. On input, v8pp enumerates property names with
`GetPropertyNames` and reads each property. This can include inherited
properties and invoke getters.

### Mapping ranges

Use `v8pp::to_array` to project a range into a fresh array of existing
JavaScript values. For example, a reset persistent handle produces an
empty local and is skipped. The other objects retain their identity and order.

```cpp
v8::Local<v8::Array> collect_objects(v8::Isolate* isolate,
    std::vector<v8::Global<v8::Object>> const& objects)
{
    return v8pp::to_array(isolate, objects, [isolate](auto const& object) {
        return v8pp::to_local(isolate, object);
    });
}
```

Return a `v8::Local<T>` where `T` is `v8::Value` or a subclass. JavaScript
`undefined` and `null` are ordinary elements. An empty handle skips an item.
Keep the range valid throughout the call, including during nested JavaScript
calls. A sized input longer than `UINT32_MAX` is rejected before mapping.

If JavaScript throws, `to_array` stops, returns an empty array handle and
propagates the exception. A C++ exception unwinds normally. Prefer calling
JavaScript from the mapper. With a lazy range, `to_array` can check for
exceptions only between iterator operations. A filter may call its predicate
several times during one increment. If the predicate calls JavaScript, it
must stop the search on failure. Returning `false` can resume the search
while an exception is pending.

Keep local handles in their original handle scope, even when stored in
a C++ container. Use `v8pp::to_local(isolate, persistent)` to obtain a local
from a `v8::Global<T>` in the current scope. To inspect an unknown value,
first read a `v8::Local<v8::Value>` and check its type before using `As<T>()`.

## Binary data

A byte vector produces an `ArrayBuffer`. A dynamic-extent `std::span<T>`
produces the corresponding typed array. Both conversions copy the bytes.

```cpp
std::vector<uint8_t> bytes{ 10, 20, 30 };
auto buffer = v8pp::to_v8(isolate, bytes);                      // ArrayBuffer
auto typed = v8pp::to_v8(isolate, std::span<uint8_t>{ bytes }); // Uint8Array
auto bytes_copy = v8pp::from_v8<std::vector<uint8_t>>(isolate, typed);
```

Use a span of `float`, `double` or a signed or unsigned fixed-width integer
of 8, 16, 32 or 64 bits. The element type must be unqualified. The 64-bit
spans produce `BigInt64Array` and `BigUint64Array`. There is no reverse
conversion to a borrowed span. Reading an `ArrayBufferView` into a byte
vector copies only the view's byte range, even with a nonzero offset.

## Wrapped C++ objects

Include [`<v8pp/class.hpp>`](../v8pp/class.hpp) and register the class with
[`v8pp::class_`](wrapping.md) before converting its instances. For a raw
pointer binding, a pointer and a reference to the same registered object
lead back to the same JavaScript wrapper.

```cpp
struct Item
{
    int count = 0;
};
v8pp::class_<Item> item(isolate);
auto wrapper = v8pp::class_<Item>::create_object(isolate);
Item* ptr = v8pp::from_v8<Item*>(isolate, wrapper);
Item& ref = v8pp::from_v8<Item&>(isolate, wrapper);
auto same = v8pp::to_v8(isolate, ptr); // same->StrictEquals(wrapper) and ptr == &ref
```

An unrelated JavaScript object yields `nullptr` for `Item*` and throws
`std::runtime_error` for `Item&`. Converting a pointer with no live wrapper
to JavaScript returns an empty handle. Keep the wrapper and its native
object alive for as long as you use the pointer or reference.

For a class registered with `v8pp::shared_ptr_traits`, read a
`std::shared_ptr<T>` to share ownership. A failed unwrap yields an empty
shared pointer.

## User-defined types

For a value type, specialize `v8pp::convert<T>` and opt out of class
wrapping with `v8pp::is_wrapped_class<T>`. Define both specializations
before the first use, including callback registration. This example
represents a three-component vector as a fixed-length JavaScript array.

```cpp
template<typename T>
struct Vector3
{
    T x, y, z;
};

template<typename T>
struct v8pp::is_wrapped_class<Vector3<T>> : std::false_type
{
};

template<typename T>
struct v8pp::convert<Vector3<T>>
{
    using from_type = Vector3<T>;
    using to_type = v8::Local<v8::Array>;

    static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value)
    {
        return !value.IsEmpty() && value->IsArray()
            && value.As<v8::Array>()->Length() == 3;
    }

    static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
    {
        if (!is_valid(isolate, value))
        {
            throw std::invalid_argument("expected [x, y, z] array");
        }

        auto const items = v8pp::from_v8<std::array<T, 3>>(isolate, value);
        return { items[0], items[1], items[2] };
    }

    static to_type to_v8(v8::Isolate* isolate, Vector3<T> const& value)
    {
        return v8pp::to_v8(isolate, std::array<T, 3>{ value.x, value.y, value.z });
    }
};
```

Use the converter in the same way as a built-in one.

```cpp
auto coordinates = v8pp::to_v8(isolate, Vector3<int>{ 1, 2, 3 });
auto point = v8pp::from_v8<Vector3<int>>(isolate, coordinates);
```

If a specialization omits `try_from_v8`, v8pp checks `is_valid` and then
calls `from_v8`. Here the initial check verifies the shape. The
`std::array` converter validates each component and can still throw.
