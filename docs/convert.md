# Data conversion

V8 has a set of classes for JavaScript types - `Object`, `Array`, `Number`, 
and others. There is a `v8pp::convert` template to convert fundamental and
user-defined C++ types from and to V8 JavaScript types in a header file
[`v8pp/convert.hpp`](../v8pp/convert.hpp)

Function template `v8pp::to_v8(v8::Isolate*, T const& value)` converts a C++
value to a V8 Value instance:

```c++
v8::Isolate* isolate = v8::Isolate::GetCurrent();

v8::Local<v8::Value>  v8_int = v8pp::to_v8(isolate, 42);
v8::Local<v8::String> v8_str = v8pp::to_v8(isolate, "hello");
```

The opposite function template `v8pp::from_v8<T>(v8::Isolate*, v8::Local<v8::Value> value)`
converts a V8 value to a C++ value of explicitly declared type `T`.

The selected converter determines how invalid inputs are handled. For example,
numeric converters throw `std::invalid_argument` and wrapped pointers return
`nullptr` when the object cannot be unwrapped.

An overloaded function `v8pp::from_v8<T>(v8::Isolate*, v8::Local<v8::Value>, T const& default_value)`
returns `default_value` when the converter's `is_valid` check fails. Exceptions
from the conversion itself propagate to the caller.

```c++
auto i = v8pp::from_v8<int>(isolate, v8_int); // i == 42
auto s = v8pp::from_v8<std::string>(isolate, v8_str); // s = "hello"

v8pp::from_v8<int>(isolate, v8_str); // throws std::invalid_argument("expected Number")

auto i2 = v8pp::from_v8<int>(isolate, v8_str, -1); // i2 == -1 
```

Currently v8pp allows following conversions:

  * `bool` <-> `v8::Boolean`
  * integral type (`short`, `int`, `long`, and unsigned) <-> `v8::Number`
  * C++ `enum` <--> `v8::Number`
  * floating point (`float`, `double`) <-> `v8::Number`
  * `std::chrono::duration` and `std::chrono::time_point` <-> `v8::Number` in milliseconds
  * string <-> `v8::String`
  * `std::vector<T>` <-> `v8::Array`
  * `std::map<Key, Value>` <-> `v8::Object`
  * [wrapped](wrapping.md) C++ objects <-> `v8::Object`

JavaScript `Number` cannot represent every integer beyond ±2^53. The
64-bit converters also accept a lossless `BigInt` input and return a `Number`.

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
text or an explicit length in code units.

```c++
v8::Isolate* isolate = v8::Isolate::GetCurrent();

v8::Local<v8::String> v8_str1 = v8pp::to_v8(isolate, std::string("UTF-8 encoded std::string"));
v8::Local<v8::String> v8_str2 = v8pp::to_v8(isolate, "UTF-8 encoded C-string");
v8::Local<v8::String> v8_str3 = v8pp::to_v8(isolate, u"UTF-16 encoded string with optional explicit length", 21);

auto const str1 = v8pp::from_v8<std::string>(isolate, v8_str1);
auto const str2 = v8pp::from_v8<char const*>(isolate, v8_str2); // keeps the converted text alive
auto const str3 = v8pp::from_v8<std::u16string>(isolate, v8_str3);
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

## Arrays and Objects

There is a `v8pp::to_v8(v8::Isolate*, InputIterator begin, InputIterator end)`
and `v8pp::to_v8(v8::Isolate* isolate, std::initializer_list<T> const& init)`
function templates to convert a pair of input iterators or initializer list of
elements to V8 `Array`:

```c++
std::list<std::string> container{ "a", "b", "c" };
v8::Local<v8::Array> v8_arr = v8pp::to_v8(isolate, container.begin(), container.end());
v8::Local<v8::Array> v8_arr2 = v8pp::to_v8(isolate, { 1, 2, 3 });

auto arr = v8pp::from_v8<std::vector<std::string>>(isolate, v8_arr);
auto arr2 = v8pp::from_v8<std::array<int, 3>>(isolate, v8_arr2);
```

The library allows conversion between `std::vector<T>` and `v8::Array` if
type `T` is convertible.

Use `v8pp::to_array` to project a range into a fresh array of existing
JavaScript values. For example, a reset persistent handle produces an
empty local and is skipped. The other objects retain their identity and order.

```c++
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

The similar is for `std::map<Key, Type>` and `v8::Object` for `Key` and
`Value` types.

```c++
std::vector<int> vector{ 1, 2, 3 };
v8::Local<v8::Array> v8_vector = v8pp::to_v8(isolate, vector);

std::map<std::string, int> map{ { "a", 0 }, { "b", 1 } };
v8::Local<v8::Object> v8_map = v8pp::to_v8(isolate, map);

auto v = v8pp::from_v8<std::vector<int>>(isolate, v8_vector);
auto m = v8pp::from_v8<std::map<std::string, int>>(isolate, v8_map);
```

## Wrapped C++ objects

[Wrapped](wrapping.md) C++ objects can be converted by pointer or by reference:

```c++
class MyClass {};

v8pp::class_<MyClass> bind_MyClass(isolate);

v8::Local<v8::Object> obj = v8pp::class_<MyClass>::create_object(isolate);

MyClass* ptr = v8pp::from_v8<MyClass*>(isolate, obj);
MyClass& ref = v8pp::from_v8<MyClass&>(isolate, obj);

MyClass* none = v8pp::from_v8<MyClass*>(isolate, v8::Null(isolate)); // none == nullptr

v8::Local<v8::Object> obj2 = v8pp::to_v8(isolate, ptr); // obj == obj2
v8::Local<v8::Object> obj3 = v8pp::to_v8(isolate, ref); // obj == obj3

MyClass unwrapped{};
auto obj4 = v8pp::to_v8(isolate, &unwrapped); // obj4.IsEmpty() == true
```

An invalid wrapped reference, such as `from_v8<MyClass&>` on a plain JavaScript
object, throws `std::runtime_error`.

## User-defined types

A `v8pp::convert` template may be specialized to allow conversion from/to
V8 values for user defined types that have not been wrapped with `v8pp::class_`

Such a specialization of `v8pp::convert` template should have following
conversion functions:

```c++
// Generic convertor
template<typename T>
struct convert
{
    // C++ return type for v8pp::from_v8() function
	using from_type = T;

	// V8 return type for v8pp::to_v8() function
	using to_type = v8::Local<v8::Value>;

	// Is V8 value valid to convert from?
	static bool is_valid(v8::Isolate* isolate, v8::Local<v8::Value> value);

	// Convert V8 value to C++
	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value);

	// Convert C++ value to V8
	static to_type to_v8(v8::Isolate* isolate, T const& value);
};
```

For value types, specialize `v8pp::is_wrapped_class` so callback argument
conversion and overload selection also use the custom converter. This example
uses the `std::array` converter for checked element access.

```c++
struct Vector3
{
	float x, y, z;
};

template<>
struct v8pp::is_wrapped_class<Vector3> : std::false_type {};

template<>
struct v8pp::convert<Vector3>
{
	using from_type = Vector3;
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

		auto const items = v8pp::from_v8<std::array<float, 3>>(isolate, value);
		return { items[0], items[1], items[2] };
	}

	static to_type to_v8(v8::Isolate* isolate, Vector3 const& value)
	{
		return v8pp::to_v8(isolate, std::array<float, 3>{ value.x, value.y, value.z });
	}
};

v8::Local<v8::Array> vec3_js = v8pp::to_v8(isolate, Vector3{ 1, 2, 3 });
Vector3 vec3 = v8pp::from_v8<Vector3>(isolate, vec3_js); // == { 1, 2, 3 }

```


The same approach works for a class template with numeric components.

```c++
template<typename T>
struct Vector3
{
	T x, y, z;
};

template<typename T>
struct v8pp::is_wrapped_class<Vector3<T>> : std::false_type {};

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

v8::Local<v8::Array> vec3_js = v8pp::to_v8(isolate, Vector3<int>{ 1, 2, 3 });
Vector3<int> vec3 = v8pp::from_v8<Vector3<int>>(isolate, vec3_js); // == { 1, 2, 3 }
```
