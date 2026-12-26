#include "v8pp/convert.hpp"
#include "v8pp/class.hpp"

#include "test.hpp"

#include <array>
#include <sstream>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <forward_list>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <unordered_set>
#include <vector>

template<typename T, typename U>
void test_conv(v8::Isolate* isolate, T const& value, U const& expected)
{
	auto const obtained = v8pp::from_v8<U>(isolate, v8pp::to_v8(isolate, value));
	check_eq(v8pp::detail::type_id<T>().name(), obtained, expected);

	auto const obtained2 = v8pp::from_v8<T>(isolate, v8pp::to_v8(isolate, expected));
	check_eq(v8pp::detail::type_id<U>().name(), obtained2, value);
}

template<typename T>
void test_conv(v8::Isolate* isolate, T const& value)
{
	test_conv(isolate, value, value);
}

template<typename Char, size_t N>
void test_string_conv(v8::Isolate* isolate, Char const (&str)[N])
{
	std::basic_string<Char> const str2(str, 2);

	std::basic_string_view<Char> const sv(str);
	std::basic_string_view<Char> const sv2(str, 2);

	test_conv(isolate, str[0]);
	Char const* const ptr = str;
	test_conv(isolate, ptr);
	test_conv(isolate, sv2);

	check_eq("string literal", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, str)), str);
	check_eq("string literal2", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, str, 2)), str2);
	auto const text = v8pp::from_v8<std::basic_string_view<Char>>(isolate, v8pp::to_v8(isolate, sv));
	std::basic_string_view<Char> const view = text;
	check_eq("string view", view, sv);

	check_eq("string pointer", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, ptr)), str);
	check_eq("string pointer2", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, ptr, 2)), str2);
	check_eq("the conversion owner preserves text across subsequent reads", view, sv);

	Char const* empty = str + N - 1; // use last \0 in source string
	check_eq("empty string literal", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, "")), empty);
	check_eq("empty string literal0", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, "", 0)), empty);

	check_eq("empty string pointer", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, empty)), empty);
	check_eq("empty string pointer0", v8pp::from_v8<Char const*>(isolate, v8pp::to_v8(isolate, empty, 0)), empty);
}

struct address
{
	std::string zip;
	std::string city;
	std::string street;
	std::string house;
	std::optional<std::string> flat;

	// for test framework
	bool operator==(address const& other) const = default;

	friend std::ostream& operator<<(std::ostream& os, address const& a)
	{
		return os << "address: " << a.zip << " " << a.city << " " << a.street << " " << a.house << " " << a.flat;
	}
};

struct person
{
	std::string name;
	int age = 0;
	std::optional<address> home;

	// for test framework
	bool operator==(person const& other) const = default;

	friend std::ostream& operator<<(std::ostream& os, person const& p)
	{
		return os << "person: " << p.name << " age: " << p.age << " home: " << p.home;
	}
};

namespace v8pp {

template<>
struct convert<address>
{
	using from_type = address;
	using to_type = v8::Local<v8::Object>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsObject(); }

	static to_type to_v8(v8::Isolate* isolate, address const& a)
	{
		v8::EscapableHandleScope scope(isolate);
		v8::Local<v8::Object> obj = v8::Object::New(isolate);
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "zip"), v8pp::to_v8(isolate, a.zip)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "city"), v8pp::to_v8(isolate, a.city)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "street"), v8pp::to_v8(isolate, a.street)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "house"), v8pp::to_v8(isolate, a.house)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "flat"), v8pp::to_v8(isolate, a.flat)).FromJust();
		return scope.Escape(obj);
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw std::runtime_error("expected object");
		}

		v8::HandleScope scope(isolate);
		v8::Local<v8::Object> obj = value.As<v8::Object>();

		address result;
		result.zip =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "zip")).ToLocalChecked());
		result.city =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "city")).ToLocalChecked());
		result.street =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "street")).ToLocalChecked());
		result.house =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "house")).ToLocalChecked());
		result.flat =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "flat")).ToLocalChecked());
		return result;
	}
};

template<>
struct convert<person>
{
	using from_type = person;
	using to_type = v8::Local<v8::Object>;

	static bool is_valid(v8::Isolate*, v8::Local<v8::Value> value) { return !value.IsEmpty() && value->IsObject(); }

	static to_type to_v8(v8::Isolate* isolate, person const& p)
	{
		v8::EscapableHandleScope scope(isolate);
		v8::Local<v8::Object> obj = v8::Object::New(isolate);
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "name"), v8pp::to_v8(isolate, p.name)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "age"), v8pp::to_v8(isolate, p.age)).FromJust();
		obj->Set(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "home"), v8pp::to_v8(isolate, p.home)).FromJust();
		return scope.Escape(obj);
	}

	static from_type from_v8(v8::Isolate* isolate, v8::Local<v8::Value> value)
	{
		if (!is_valid(isolate, value))
		{
			throw std::runtime_error("expected object");
		}

		v8::HandleScope scope(isolate);
		v8::Local<v8::Object> obj = value.As<v8::Object>();

		person result;
		result.name =
			v8pp::from_v8<std::string>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "name")).ToLocalChecked());
		result.age = v8pp::from_v8<int>(isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "age")).ToLocalChecked());
		result.home = v8pp::from_v8<std::optional<address>>(
			isolate, obj->Get(isolate->GetCurrentContext(), v8pp::to_v8(isolate, "home")).ToLocalChecked());

		return result;
	}
};

} // namespace v8pp

void test_convert_user_type(v8::Isolate* isolate)
{
	person p;
	p.name = "Al";
	p.age = 33;
	test_conv(isolate, p);
	p.home = { .zip = "90210", .city = "Beverly Hills", .street = "Main St", .house = "123", .flat = "B2" };
	test_conv(isolate, p);
}

void test_convert_optional(v8::Isolate* isolate)
{
	test_conv(isolate, std::optional<int>{ 42 });
	test_conv(isolate, std::optional<int>{ std::nullopt });

	check("null", v8pp::from_v8<std::optional<std::string>>(isolate, v8::Null(isolate)) == std::nullopt);
	check("undefined", v8pp::from_v8<std::optional<std::string>>(isolate, v8::Undefined(isolate)) == std::nullopt);

	check("nullopt", v8pp::to_v8(isolate, std::nullopt)->IsNull());
	check("monostate", v8pp::to_v8(isolate, std::monostate{})->IsUndefined());

	check_ex<v8pp::invalid_argument>("wrong optional type",
		[isolate]() { v8pp::from_v8<std::optional<int>>(isolate, v8pp::to_v8(isolate, std::optional<std::string>{ "aa" })); });
}

void test_convert_tuple(v8::Isolate* isolate)
{
	check_eq("empty tuple creates an empty array", v8pp::to_v8(isolate, std::tuple{})->Length(), 0u);

	auto const first = v8::Object::New(isolate);
	auto const second = v8::Object::New(isolate);
	auto const input = v8pp::to_v8(isolate, std::tuple{ std::pair{ first, second }, 7 });
	using handles = std::pair<v8::Local<v8::Object>, v8::Local<v8::Object>>;
	auto const [objects, number] = v8pp::from_v8<std::tuple<handles, int>>(isolate, input);
	// Reuse any handle slots that a nested conversion released too early.
	for (int i = 0; i < 16; ++i)
	{
		static_cast<void>(v8::Object::New(isolate));
	}
	check("nested local handles survive subsequent allocations", objects.first == first && objects.second == second && number == 7);

	std::tuple<size_t, bool> const tuple_1{ 2, true };
	test_conv(isolate, tuple_1);

	std::tuple<size_t, bool, std::string> const tuple_2{ 2, true, "test" };
	test_conv(isolate, tuple_2);

	std::tuple<size_t, size_t, size_t> const tuple_3{ 1, 2, 3 };
	test_conv(isolate, tuple_3);

	std::tuple<int, std::optional<int>, int, std::optional<int>> const tuple_4{ 1, 2, 3, std::nullopt };
	test_conv(isolate, tuple_4);

	check_ex<v8pp::invalid_argument>("Tuple",
		[isolate, &tuple_1]()
		{
			// incorrect number of elements
			v8::Local<v8::Array> tuple_1_ = v8pp::to_v8(isolate, tuple_1);
			v8pp::from_v8<std::tuple<size_t, bool, std::string>>(isolate, tuple_1_);
		});

	{
		// bool converts to string via ToString()
		v8::Local<v8::Array> tuple_1_ = v8pp::to_v8(isolate, tuple_1);
		auto result = v8pp::from_v8<std::tuple<size_t, std::string>>(isolate, tuple_1_);
		check_eq("tuple bool->string", std::get<1>(result), "true");
	}
}

template<typename... Ts>
struct variant_check
{
	using variant = std::variant<Ts...>;

	v8::Isolate* isolate;

	explicit variant_check(v8::Isolate* isolate) : isolate(isolate) {}

	template<typename T, typename From, typename To>
	void check(T const& value)
	{
		v8::Local<v8::Value> v8_value = v8pp::convert<To>::to_v8(isolate, value);
		auto const value2 = v8pp::convert<From>::from_v8(isolate, v8_value);
		if constexpr (std::same_as<From, variant>)
		{
			::check_eq(v8pp::detail::type_id<variant>().name(), std::get<T>(value2), value);
		}
		else
		{
			::check_eq(v8pp::detail::type_id<variant>().name(), value2, value);
		}
	}

	template<typename T>
	void check(T const& value)
	{
		this->check<T, variant, variant>(value); // variant to variant
		this->check<T, variant, T>(value); // variant to type
		this->check<T, T, variant>(value); // type to variant
	}

	template<typename T>
	void check_ex(T const& value)
	{
		v8::Local<v8::Value> v8_value = v8pp::convert<T>::to_v8(isolate, value);
		::check_ex<std::exception>("variant", [&]() { v8pp::convert<variant>::from_v8(isolate, v8_value); });
	}

	void operator()(Ts const&... values) { (check(values), ...); }
};

static int64_t const V8_MAX_INT = (uint64_t{ 1 } << std::numeric_limits<double>::digits) - 1;
static int64_t const V8_MIN_INT = -V8_MAX_INT - 1;

template<typename T>
void check_range(v8::Isolate* isolate)
{
	variant_check<T> check_range{ isolate };

	T zero{ 0 };
	check_range(zero);

	if constexpr (sizeof(T) > sizeof(uint32_t))
	{
		// 64-bit types convert through double, so test values within double precision
		check_range(static_cast<T>(V8_MAX_INT));
		if constexpr (std::is_signed_v<T>)
		{
			check_range(static_cast<T>(V8_MIN_INT));
		}
	}
	else
	{
		T min = std::numeric_limits<T>::lowest();
		T max = std::numeric_limits<T>::max();
		check_range(min);
		check_range(max);
		// For <=32-bit types, test out-of-range doubles
		check_range.check_ex(std::nextafter(double(min), std::numeric_limits<double>::lowest()));
		check_range.check_ex(std::nextafter(double(max), std::numeric_limits<double>::max()));
	}
}

template<typename... Ts>
void check_ranges(v8::Isolate* isolate)
{
	(check_range<Ts>(isolate), ...);
}

struct U
{
	int value = 1;
	// for test framework
	bool operator==(U const& other) const { return value == other.value; }
	bool operator!=(U const& other) const { return value != other.value; }
	friend std::ostream& operator<<(std::ostream& os, U const& val) { return os << val.value; }
};

struct U2
{
	double value = 2.0;
	// for test framework
	bool operator==(U2 const& other) const { return value == other.value; }
	bool operator!=(U2 const& other) const { return value != other.value; }
	friend std::ostream& operator<<(std::ostream& os, U2 const& val) { return os << val.value; }
};

struct V
{
	std::string value;
	// for test framework
	bool operator==(V const& other) const { return value == other.value; }
	bool operator!=(V const& other) const { return value != other.value; }
	friend std::ostream& operator<<(std::ostream& os, V const& val) { return os << val.value; }
};

struct V2
{
	std::string value;
	// for test framework
	bool operator==(V2 const& other) const { return value == other.value; }
	bool operator!=(V2 const& other) const { return value != other.value; }
	friend std::ostream& operator<<(std::ostream& os, V2 const& val) { return os << val.value; }
};

void test_convert_variant(v8::Isolate* isolate)
{
	using numeric = std::variant<int, bool>;
	auto number = v8pp::try_from_v8<numeric>(isolate, v8pp::to_v8(isolate, 42));
	check("try_from_v8 uses the variant converter", number && std::get<int>(*number) == 42);
	auto symbol = v8::Symbol::New(isolate);
	using symbol_value = std::variant<int, int64_t, double, v8::Local<v8::Value>>;
	auto symbol_result = v8pp::from_v8<symbol_value>(isolate, symbol);
	check("numeric alternatives skip symbols", std::get<v8::Local<v8::Value>>(symbol_result)->StrictEquals(symbol));

	using nullable = std::variant<int, std::nullopt_t, std::monostate>;
	check("variant keeps null distinct from undefined",
		std::holds_alternative<std::nullopt_t>(v8pp::from_v8<nullable>(isolate, v8::Null(isolate))) &&
			std::holds_alternative<std::monostate>(v8pp::from_v8<nullable>(isolate, v8::Undefined(isolate))));

	v8pp::class_<U, v8pp::raw_ptr_traits> U_class(isolate);
	U_class.template ctor<>().auto_wrap_objects(true);

	v8pp::class_<U2, v8pp::raw_ptr_traits> U2_class(isolate);
	U2_class.template ctor<>().auto_wrap_objects(true);

	v8pp::class_<V, v8pp::shared_ptr_traits> V_class(isolate);
	V_class.template ctor<>().auto_wrap_objects(true);

	v8pp::class_<V2, v8pp::shared_ptr_traits> V2_class(isolate);
	V2_class.template ctor<>().auto_wrap_objects(true);

	auto const v = std::make_shared<V>(V{ "test" });
	auto const v2 = std::make_shared<V2>(V2{ "test2" });

	V_class.reference_external(isolate, v);
	V2_class.reference_external(isolate, v2);

	variant_check<U, std::shared_ptr<V>, int, std::string, U2, std::shared_ptr<V2>> check{ isolate };
	check(U{ 2 }, v, -1, "Hello", U2{ 3.0 }, v2);

	variant_check<bool, float, int32_t> check_arithmetic{ isolate };
	check_arithmetic(true, 5.5f, 2);
	check_arithmetic(false, 1.1f, 0);

	variant_check<int32_t, float, bool> check_arithmetic_reversed{ isolate };
	check_arithmetic_reversed(2, 5.5f, true);
	check_arithmetic_reversed(-2, 2.2f, false);

	variant_check<std::vector<float>, float, std::optional<std::string>> check_vector{ isolate };
	check_vector({ 1.0f, 2.0f, 3.0f }, 4.0f, std::optional<std::string>("testing"));
	check_vector(std::vector<float>{}, 0.0f, std::optional<std::string>{});

	// The order here matters — int64_t/uint64_t not included because both map
	// to Number, so positive values can't distinguish them in a mixed variant
	variant_check<int8_t, uint8_t, int16_t, uint16_t, int32_t, uint32_t, float, double> order_check{ isolate };
	order_check(std::numeric_limits<int8_t>::min(), std::numeric_limits<uint8_t>::max(), std::numeric_limits<int16_t>::min(),
		std::numeric_limits<uint16_t>::max(), std::numeric_limits<int32_t>::min(), std::numeric_limits<uint32_t>::max(),
		std::numeric_limits<float>::lowest(), std::numeric_limits<double>::max());

	// int64_t in variant: negative value resolves unambiguously
	variant_check<int64_t, double> int64_check{ isolate };
	int64_check(static_cast<int64_t>(V8_MIN_INT), std::numeric_limits<double>::max());

	variant_check<bool, int8_t> simple_arithmetic{ isolate };
	simple_arithmetic.check_ex(std::numeric_limits<uint32_t>::max()); // does not fit into int8_t
	simple_arithmetic.check_ex(1.5); // is not integral
	simple_arithmetic.check_ex(v); // is not arithmetic

	variant_check<U, std::shared_ptr<V>, std::vector<float>> objects_only{ isolate };
	objects_only.check_ex(true);
	objects_only.check_ex(std::string{ "test" });
	objects_only.check_ex(1.0);

	// Number conversion covers int64_t/uint64_t (with double precision limits)
	check_ranges<int8_t, uint8_t, int16_t, uint16_t, int32_t, uint32_t, int64_t, uint64_t>(isolate);

	// test map
	variant_check<U, std::map<size_t, U>> map_check{ isolate };
	map_check(U{ 3 }, std::map<size_t, U>{ { 4, U{ 4 } }, { 2, U{ 2 } } });

	variant_check<U, std::unordered_map<int, U2>> unordered_map_check{ isolate };
	unordered_map_check(U{ 1 }, std::unordered_map<int, U2>{ { 1, U2{ 1.0 } }, { 2, U2{ 2.0 } } });

	variant_check<U, std::multimap<std::string, U>> multimap_check{ isolate };
	multimap_check(U{ 2 }, std::multimap<std::string, U>{ { "x", U{ 0 } }, { "y", U{ 1 } } });

	variant_check<U2, std::unordered_multimap<char, U>> unordered_multimap_check{ isolate };
	unordered_multimap_check(U2{ 3.0 }, std::unordered_multimap<char, U>{ { 'a', U{ 1 } }, { 'b', U{ 2 } } });

	variant_check<int, std::optional<std::string>, bool> optional_check{ isolate };
	optional_check(true, "test", 1);
	optional_check(0, std::optional<std::string>{}, false);
}

void test_convert_crash_safety(v8::Isolate* isolate)
{
	// from_v8<int> with non-numeric types should throw, not crash
	check_ex<v8pp::invalid_argument>("from_v8<int> undefined", [isolate]() { v8pp::from_v8<int>(isolate, v8::Undefined(isolate)); });
	check_ex<v8pp::invalid_argument>("from_v8<int> null", [isolate]() { v8pp::from_v8<int>(isolate, v8::Null(isolate)); });
	check_ex<v8pp::invalid_argument>("from_v8<int> string", [isolate]() { v8pp::from_v8<int>(isolate, v8pp::to_v8(isolate, "hello")); });
	check_ex<v8pp::invalid_argument>("from_v8<int> bool", [isolate]() { v8pp::from_v8<int>(isolate, v8pp::to_v8(isolate, true)); });
	check_ex<v8pp::invalid_argument>("from_v8<int> object", [isolate]() { v8pp::from_v8<int>(isolate, v8::Object::New(isolate)); });
	check_ex<v8pp::invalid_argument>("from_v8<int> empty handle", [isolate]() { v8pp::from_v8<int>(isolate, v8::Local<v8::Value>()); });

	// from_v8<uint32_t> with non-numeric
	check_ex<v8pp::invalid_argument>(
		"from_v8<uint32_t> string", [isolate]() { v8pp::from_v8<uint32_t>(isolate, v8pp::to_v8(isolate, "hello")); });

	// from_v8<double> with non-numeric
	check_ex<v8pp::invalid_argument>(
		"from_v8<double> string", [isolate]() { v8pp::from_v8<double>(isolate, v8pp::to_v8(isolate, "hello")); });
	check_ex<v8pp::invalid_argument>("from_v8<double> undefined", [isolate]() { v8pp::from_v8<double>(isolate, v8::Undefined(isolate)); });

	// from_v8<bool> with non-boolean
	check_ex<v8pp::invalid_argument>("from_v8<bool> int", [isolate]() { v8pp::from_v8<bool>(isolate, v8pp::to_v8(isolate, 42)); });
	check_ex<v8pp::invalid_argument>("from_v8<bool> string", [isolate]() { v8pp::from_v8<bool>(isolate, v8pp::to_v8(isolate, "hello")); });
	check_ex<v8pp::invalid_argument>("from_v8<bool> undefined", [isolate]() { v8pp::from_v8<bool>(isolate, v8::Undefined(isolate)); });

	// from_v8<string> with empty handle
	check_ex<v8pp::invalid_argument>(
		"from_v8<string> empty handle", [isolate]() { v8pp::from_v8<std::string>(isolate, v8::Local<v8::Value>()); });

	// from_v8<string> with object that has throwing toString (Phase 1a fix)
	{
		v8::TryCatch try_catch(isolate);
		v8::Local<v8::Context> ctx = isolate->GetCurrentContext();
		v8::Local<v8::Object> throwing_obj = v8::Object::New(isolate);
		auto throwing_fn = v8::Function::New(ctx,
			[](v8::FunctionCallbackInfo<v8::Value> const& args)
			{
				args.GetIsolate()->ThrowException(v8pp::to_v8(args.GetIsolate(), "toString throws!"));
			}).ToLocalChecked();
		throwing_obj->Set(ctx, v8pp::to_v8(isolate, "toString"), throwing_fn).FromJust();

		check_ex<v8pp::invalid_argument>(
			"from_v8<string> throwing toString", [isolate, &throwing_obj]() { v8pp::from_v8<std::string>(isolate, throwing_obj); });
	}

	// from_v8<vector<int>> with non-array
	check_ex<v8pp::invalid_argument>(
		"from_v8<vector<int>> int", [isolate]() { v8pp::from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, 42)); });
	check_ex<v8pp::invalid_argument>(
		"from_v8<vector<int>> undefined", [isolate]() { v8pp::from_v8<std::vector<int>>(isolate, v8::Undefined(isolate)); });
	check_ex<v8pp::invalid_argument>(
		"from_v8<vector<int>> string", [isolate]() { v8pp::from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, "hello")); });

	// from_v8<map> with non-object
	check_ex<v8pp::invalid_argument>(
		"from_v8<map> int", [isolate]() { v8pp::from_v8<std::map<std::string, int>>(isolate, v8pp::to_v8(isolate, 42)); });
	check_ex<v8pp::invalid_argument>(
		"from_v8<map> array", [isolate]() { v8pp::from_v8<std::map<std::string, int>>(isolate, v8::Array::New(isolate)); });
	check_ex<v8pp::invalid_argument>(
		"from_v8<map> undefined", [isolate]() { v8pp::from_v8<std::map<std::string, int>>(isolate, v8::Undefined(isolate)); });

	// from_v8 with default value — should return default on type mismatch, not crash
	check_eq("from_v8<int> default on undefined", v8pp::from_v8<int>(isolate, v8::Undefined(isolate), -1), -1);
	check_eq("from_v8<int> default on string", v8pp::from_v8<int>(isolate, v8pp::to_v8(isolate, "hello"), -1), -1);
	check_eq("from_v8<int> default on null", v8pp::from_v8<int>(isolate, v8::Null(isolate), -1), -1);
	check_eq("from_v8<bool> default on int", v8pp::from_v8<bool>(isolate, v8pp::to_v8(isolate, 42), false), false);
	check_eq("from_v8<double> default on string", v8pp::from_v8<double>(isolate, v8pp::to_v8(isolate, "hello"), -1.0), -1.0);

	// Enum with non-numeric should throw
	enum class color
	{
		red = 0,
		green = 1,
		blue = 2
	};
	check_ex<v8pp::invalid_argument>("from_v8<enum> string", [isolate]() { v8pp::from_v8<color>(isolate, v8pp::to_v8(isolate, "red")); });
	check_ex<v8pp::invalid_argument>("from_v8<enum> undefined", [isolate]() { v8pp::from_v8<color>(isolate, v8::Undefined(isolate)); });
}

void test_convert_try_from_v8(v8::Isolate* isolate)
{
	// Primitives: valid conversions return value
	auto int_result = v8pp::try_from_v8<int>(isolate, v8pp::to_v8(isolate, 42));
	check("try int value", int_result == 42);

	auto uint_result = v8pp::try_from_v8<uint32_t>(isolate, v8pp::to_v8(isolate, 100u));
	check("try uint value", uint_result == 100u);

	auto double_result = v8pp::try_from_v8<double>(isolate, v8pp::to_v8(isolate, 3.14));
	check("try double value", double_result == 3.14);

	auto bool_result = v8pp::try_from_v8<bool>(isolate, v8pp::to_v8(isolate, true));
	check("try bool value", bool_result == true);

	// Primitives: type mismatch returns nullopt
	check("try int from string", !v8pp::try_from_v8<int>(isolate, v8pp::to_v8(isolate, "hello")));
	check("try int from bool", !v8pp::try_from_v8<int>(isolate, v8pp::to_v8(isolate, true)));
	check("try bool from int", !v8pp::try_from_v8<bool>(isolate, v8pp::to_v8(isolate, 42)));
	check("try int from undefined", !v8pp::try_from_v8<int>(isolate, v8::Undefined(isolate)));
	check("try int from null", !v8pp::try_from_v8<int>(isolate, v8::Null(isolate)));
	check("try int from empty", !v8pp::try_from_v8<int>(isolate, v8::Local<v8::Value>()));

	// Strings: valid conversion
	auto str_result = v8pp::try_from_v8<std::string>(isolate, v8pp::to_v8(isolate, "hello"));
	check("try string value", str_result == std::string("hello"));

	// Strings: any non-empty value converts to string (via toString)
	auto str_from_int = v8pp::try_from_v8<std::string>(isolate, v8pp::to_v8(isolate, 42));
	check("try string from int value", str_from_int == std::string("42"));

	// Strings: empty handle returns nullopt
	check("try string from empty", !v8pp::try_from_v8<std::string>(isolate, v8::Local<v8::Value>()));

	// Enums
	enum class color
	{
		red = 0,
		green = 1,
		blue = 2
	};
	auto enum_result = v8pp::try_from_v8<color>(isolate, v8pp::to_v8(isolate, 1));
	check("try enum value", enum_result == color::green);
	check("try enum from string", !v8pp::try_from_v8<color>(isolate, v8pp::to_v8(isolate, "red")));

	// Sequences
	auto vec_result = v8pp::try_from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, std::vector<int>{ 1, 2, 3 }));
	check("try vector value", vec_result == std::vector<int>({ 1, 2, 3 }));
	check("try vector from int", !v8pp::try_from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, 42)));

	// Maps
	check("try map from int", !v8pp::try_from_v8<std::map<std::string, int>>(isolate, v8pp::to_v8(isolate, 42)));

	// Tuples
	auto tuple_val = std::tuple<int, bool>{ 42, true };
	auto tuple_result = v8pp::try_from_v8<std::tuple<int, bool>>(isolate, v8pp::to_v8(isolate, tuple_val));
	check("try tuple value", tuple_result == tuple_val);
	check("try tuple from int", !v8pp::try_from_v8<std::tuple<int, bool>>(isolate, v8pp::to_v8(isolate, 42)));

	// Optional: undefined/null returns optional containing nullopt
	auto opt_undef = v8pp::try_from_v8<std::optional<int>>(isolate, v8::Undefined(isolate));
	check("try optional undef is nullopt", opt_undef && !opt_undef->has_value());

	auto opt_val = v8pp::try_from_v8<std::optional<int>>(isolate, v8pp::to_v8(isolate, 42));
	check("try optional<int> value", opt_val && *opt_val == 42);

	// Optional: wrong type returns outer nullopt
	check("try optional<int> from string", !v8pp::try_from_v8<std::optional<int>>(isolate, v8pp::to_v8(isolate, "hello")));

	// Wrapped class: valid unwrap (class_<U> already registered by test_convert_variant)
	U u_obj{ 42 };
	auto u_v8 = v8pp::class_<U, v8pp::raw_ptr_traits>::reference_external(isolate, &u_obj);

	auto u_ptr_result = v8pp::try_from_v8<U*>(isolate, u_v8);
	check("try U* value", u_ptr_result && *u_ptr_result && (*u_ptr_result)->value == 42);

	// Wrapped class: wrong object type returns nullopt
	check("try U* from int", !v8pp::try_from_v8<U*>(isolate, v8pp::to_v8(isolate, 42)));
	check("try U* from plain object", !v8pp::try_from_v8<U*>(isolate, v8::Object::New(isolate)));
	v8pp::class_<U>::unreference_external(isolate, &u_obj);

	// Wrapped class via shared_ptr (class_<V> already registered by test_convert_variant)
	auto v_obj = std::make_shared<V>(V{ "test" });
	v8pp::class_<V, v8pp::shared_ptr_traits>::reference_external(isolate, v_obj);
	auto v_v8 = v8pp::class_<V, v8pp::shared_ptr_traits>::find_object(isolate, v_obj);

	auto v_result = v8pp::try_from_v8<std::shared_ptr<V>>(isolate, v_v8);
	check("try shared_ptr<V> value", v_result && *v_result && (*v_result)->value == "test");

	check("try shared_ptr<V> from int", !v8pp::try_from_v8<std::shared_ptr<V>>(isolate, v8pp::to_v8(isolate, 42)));
}

void test_number_conversion(v8pp::context& context)
{
	auto* isolate = context.isolate();
	auto const number = v8::Number::New(isolate, 42.5);
	auto const wrap = v8::Number::New(isolate, -1.0);
	auto const infinity = v8::Number::New(isolate, std::numeric_limits<double>::infinity());
	int const handles = v8::HandleScope::NumberOfHandles(isolate);
	for (int i = 0; i < 128; ++i)
	{
		v8pp::from_v8<int32_t>(isolate, number);
		v8pp::from_v8<int32_t>(isolate, infinity);
		v8pp::from_v8<uint32_t>(isolate, wrap);
		v8pp::from_v8<int64_t>(isolate, number);
		v8pp::from_v8<double>(isolate, number);
		v8pp::from_v8<std::chrono::milliseconds>(isolate, number);
		v8pp::from_v8<std::chrono::sys_time<std::chrono::milliseconds>>(isolate, number);
	}
	check_eq("scalar numeric reads leave no temporary handles in the caller's scope", v8::HandleScope::NumberOfHandles(isolate), handles);

	context.function("readInt32", [](int32_t n) { return n; })
		.function("readUint32", [](uint32_t n) { return n; })
		.function("readInt8", [](int8_t n) { return n; })
		.function("readUint16", [](uint16_t n) { return n; })
		.function("readDouble", [](double n) { return n; });
	check("native number arguments match JavaScript truncation, wrapping and signed zero", run_script<bool>(context, R"(
		(() => {
			const values = [-Infinity, -Number.MAX_VALUE, -(2 ** 32) - 1, -(2 ** 31) - 0.5,
				-(2 ** 31), -65537.75, -129.5, -1.75, -0, 0, Number.MIN_VALUE, 0.75, 127,
				128, 65536.5, 2 ** 31 - 1, 2 ** 31 - 0.5, 2 ** 31, 2 ** 32 - 1, 2 ** 32,
				2 ** 32 + 3, Number.MAX_SAFE_INTEGER, Number.MAX_VALUE, Infinity, NaN];
			return values.every(n => readInt32(n) === (n | 0) && readUint32(n) === (n >>> 0) &&
				readInt8(n) === ((n << 24) >> 24) && readUint16(n) === (n & 0xffff) &&
				Object.is(readDouble(n), n));
		})()
	)"));
}

void test_convert_bigint(v8::Isolate* isolate)
{
	// Basic round-trip for int64_t (values within double precision)
	test_conv(isolate, int64_t{ 0 });
	test_conv(isolate, int64_t{ 42 });
	test_conv(isolate, int64_t{ -42 });

	// Basic round-trip for uint64_t (values within double precision)
	test_conv(isolate, uint64_t{ 0 });
	test_conv(isolate, uint64_t{ 42 });

	// to_v8 produces Number (not BigInt)
	auto v8_val = v8pp::to_v8(isolate, int64_t{ 123 });
	check("int64_t to_v8 is Number", v8_val->IsNumber());

	auto v8_uval = v8pp::to_v8(isolate, uint64_t{ 456 });
	check("uint64_t to_v8 is Number", v8_uval->IsNumber());

	// from_v8 accepts Number
	auto num_val = v8::Number::New(isolate, 42.0);
	check_eq("int64_t from Number", v8pp::from_v8<int64_t>(isolate, num_val), int64_t{ 42 });
	check_eq("uint64_t from Number", v8pp::from_v8<uint64_t>(isolate, num_val), uint64_t{ 42 });

	// from_v8 also accepts BigInt for interop
	auto bigint_val = v8::BigInt::New(isolate, 99);
	check_eq("int64_t from BigInt", v8pp::from_v8<int64_t>(isolate, bigint_val), int64_t{ 99 });

	// from_v8 rejects non-numeric types
	check_ex<v8pp::invalid_argument>(
		"int64_t from string", [isolate]() { v8pp::from_v8<int64_t>(isolate, v8pp::to_v8(isolate, "hello")); });
	check_ex<v8pp::invalid_argument>("uint64_t from bool", [isolate]() { v8pp::from_v8<uint64_t>(isolate, v8pp::to_v8(isolate, true)); });

	// try_from_v8 for int64_t
	auto try_i64 = v8pp::try_from_v8<int64_t>(isolate, v8pp::to_v8(isolate, int64_t{ -999 }));
	check("try int64_t value", try_i64 == int64_t{ -999 });
	check("try int64_t from string", !v8pp::try_from_v8<int64_t>(isolate, v8pp::to_v8(isolate, "abc")));
}

void test_convert_set(v8::Isolate* isolate)
{
	// std::set round-trip
	std::set<int> int_set{ 1, 2, 3, 4, 5 };
	auto v8_val = v8pp::to_v8(isolate, int_set);
	check("set to_v8 is Array", v8_val->IsArray());
	auto result = v8pp::from_v8<std::set<int>>(isolate, v8_val);
	check_eq("set round-trip", result, int_set);

	// std::unordered_set round-trip
	std::unordered_set<std::string> str_set{ "hello", "world" };
	auto v8_str = v8pp::to_v8(isolate, str_set);
	check("unordered_set to_v8 is Array", v8_str->IsArray());
	auto str_result = v8pp::from_v8<std::unordered_set<std::string>>(isolate, v8_str);
	check_eq("unordered_set round-trip", str_result, str_set);

	// Empty set
	std::set<int> empty_set;
	auto v8_empty = v8pp::to_v8(isolate, empty_set);
	auto empty_result = v8pp::from_v8<std::set<int>>(isolate, v8_empty);
	check("empty set", empty_result.empty());

	// Invalid input
	check_ex<v8pp::invalid_argument>(
		"set from non-array", [isolate]() { v8pp::from_v8<std::set<int>>(isolate, v8pp::to_v8(isolate, 42)); });

	// try_from_v8
	auto try_set = v8pp::try_from_v8<std::set<int>>(isolate, v8pp::to_v8(isolate, std::set<int>{ 10, 20 }));
	check("try set value", try_set && *try_set == std::set<int>{ 10, 20 });
	check("try set from int", !v8pp::try_from_v8<std::set<int>>(isolate, v8pp::to_v8(isolate, 42)));
}

void test_convert_pair(v8::Isolate* isolate)
{
	// Basic round-trip
	std::pair<int, std::string> p{ 42, "hello" };
	auto v8_val = v8pp::to_v8(isolate, p);
	check("pair to_v8 is Array", v8_val->IsArray());
	auto result = v8pp::from_v8<std::pair<int, std::string>>(isolate, v8_val);
	check_eq("pair first", result.first, 42);
	check_eq("pair second", result.second, std::string("hello"));

	// pair<double, bool>
	std::pair<double, bool> p2{ 3.14, true };
	test_conv(isolate, p2);

	// Invalid: non-array
	check_ex<v8pp::invalid_argument>(
		"pair from int", [isolate]() { v8pp::from_v8<std::pair<int, int>>(isolate, v8pp::to_v8(isolate, 42)); });

	// Invalid: wrong array length
	check_ex<v8pp::invalid_argument>("pair from 3-element array",
		[isolate]() { v8pp::from_v8<std::pair<int, int>>(isolate, v8pp::to_v8(isolate, std::vector<int>{ 1, 2, 3 })); });

	// try_from_v8
	auto try_pair = v8pp::try_from_v8<std::pair<int, bool>>(isolate, v8pp::to_v8(isolate, std::pair<int, bool>{ 7, false }));
	check("try pair value", try_pair && *try_pair == std::pair{ 7, false });
	check("try pair from string", !v8pp::try_from_v8<std::pair<int, int>>(isolate, v8pp::to_v8(isolate, "x")));
}

void test_convert_path(v8::Isolate* isolate)
{
	// Basic round-trip
	std::filesystem::path p("some/path/file.txt");
	auto v8_val = v8pp::to_v8(isolate, p);
	check("path to_v8 is String", v8_val->IsString());
	auto result = v8pp::from_v8<std::filesystem::path>(isolate, v8_val);
	check_eq("path round-trip", result, p);

	std::filesystem::path const unicode_path(u"\u97F3\u697D/\u66F2\U0001F3B5.json");
	std::string const utf8 = "\u97F3\u697D/\u66F2\U0001F3B5.json";
	auto const filename = v8pp::to_v8(isolate, utf8);
	check("UTF-8 path preserves non-BMP characters", v8pp::from_v8<std::filesystem::path>(isolate, filename) == unicode_path);
	check("optional path conversion preserves non-BMP characters",
		v8pp::try_from_v8<std::filesystem::path>(isolate, filename) == unicode_path);
	check_eq("path uses generic UTF-8 separators", v8pp::from_v8<std::string>(isolate, v8pp::to_v8(isolate, unicode_path)), utf8);

	// Empty path
	test_conv(isolate, std::filesystem::path(""), std::filesystem::path(""));

	// try_from_v8
	auto try_path = v8pp::try_from_v8<std::filesystem::path>(isolate, v8pp::to_v8(isolate, std::filesystem::path("test")));
	check("try path value", try_path == std::filesystem::path("test"));
	check("try path from empty handle", !v8pp::try_from_v8<std::filesystem::path>(isolate, v8::Local<v8::Value>()));
}

void test_convert_chrono(v8::Isolate* isolate)
{
	using namespace std::chrono;

	// duration: milliseconds round-trip
	auto ms_val = milliseconds{ 1500 };
	auto v8_ms = v8pp::to_v8(isolate, ms_val);
	check("duration to_v8 is Number", v8_ms->IsNumber());
	auto ms_result = v8pp::from_v8<milliseconds>(isolate, v8_ms);
	check_eq("milliseconds round-trip", ms_result.count(), int64_t{ 1500 });

	// duration: seconds to Number (converts to ms internally)
	auto sec_val = seconds{ 3 };
	auto v8_sec = v8pp::to_v8(isolate, sec_val);
	double sec_ms = v8_sec->NumberValue(isolate->GetCurrentContext()).FromJust();
	check_eq("seconds to_v8 as ms", sec_ms, 3000.0);
	auto sec_result = v8pp::from_v8<seconds>(isolate, v8_sec);
	check_eq("seconds round-trip", sec_result.count(), int64_t{ 3 });

	// duration: microseconds
	auto us_val = microseconds{ 123456 };
	test_conv(isolate, us_val);

	using small_ms = duration<int8_t, std::milli>;
	check("duration truncates before narrowing", v8pp::from_v8<small_ms>(isolate, v8pp::to_v8(isolate, 127.9)) == small_ms{ 127 });
	check("duration rejects a narrow overflow", !v8pp::try_from_v8<small_ms>(isolate, v8pp::to_v8(isolate, 128)));
	auto const infinity = v8pp::to_v8(isolate, std::numeric_limits<double>::infinity());
	check("floating duration preserves infinity", std::isinf(v8pp::from_v8<duration<double>>(isolate, infinity).count()));

	// duration: invalid input
	check_ex<v8pp::invalid_argument>(
		"duration from string", [isolate]() { v8pp::from_v8<milliseconds>(isolate, v8pp::to_v8(isolate, "hello")); });

	// time_point: system_clock round-trip
	constexpr sys_time<milliseconds> timestamp{ milliseconds{ 1'700'000'000'123 } };
	auto v8_now = v8pp::to_v8(isolate, timestamp);
	check("time_point to_v8 is Number", v8_now->IsNumber());
	auto now_result = v8pp::from_v8<system_clock::time_point>(isolate, v8_now);
	auto now_result_ms = time_point_cast<milliseconds>(now_result);
	check_eq("time_point round-trip ms", now_result_ms.time_since_epoch().count(), timestamp.time_since_epoch().count());
	check("nanosecond epoch preserves integer scaling", v8pp::from_v8<sys_time<nanoseconds>>(isolate, v8_now) == timestamp);
	for (int sign : { -1, 1 })
	{
		auto const fractional = v8pp::to_v8(isolate, sign * 1.5);
		auto const point = v8pp::from_v8<sys_time<milliseconds>>(isolate, fractional);
		check("time_point rounds half milliseconds away from zero", point.time_since_epoch() == milliseconds{ sign * 2 });
	}
	using unsigned_ms = duration<uint32_t, std::milli>;
	check("negative epoch cannot wrap to unsigned", !v8pp::try_from_v8<sys_time<unsigned_ms>>(isolate, v8pp::to_v8(isolate, -1)));
	using unsigned_ns = duration<uint64_t, std::nano>;
	constexpr sys_time<unsigned_ns> future{ unsigned_ns{ 10'000'000'000'000'000'000ULL } };
	check("unsigned epoch can exceed the signed tick range",
		v8pp::from_v8<sys_time<unsigned_ns>>(isolate, v8pp::to_v8(isolate, future)) == future);
	check("negative epoch cannot wrap during scaling", !v8pp::try_from_v8<sys_time<unsigned_ns>>(isolate, v8pp::to_v8(isolate, -1)));
	check("epoch rejects a narrow overflow", !v8pp::try_from_v8<sys_time<small_ms>>(isolate, v8pp::to_v8(isolate, 127.5)));
	for (double ms : { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -1e14, 1e14, 1e300 })
	{
		auto const value = v8pp::to_v8(isolate, ms);
		check("unrepresentable integer duration", !v8pp::try_from_v8<nanoseconds>(isolate, value));
		check("unrepresentable nanosecond epoch", !v8pp::try_from_v8<sys_time<nanoseconds>>(isolate, value));
	}
	check_ex<v8pp::invalid_argument>("non-finite duration", [&] { v8pp::from_v8<milliseconds>(isolate, infinity); });
	check_ex<v8pp::invalid_argument>("non-finite epoch", [&] { v8pp::from_v8<sys_time<milliseconds>>(isolate, infinity); });
	check_ex<std::overflow_error>("epoch overflows milliseconds", [isolate] { v8pp::to_v8(isolate, (sys_time<seconds>::max)()); });

	// time_point: epoch (zero)
	system_clock::time_point epoch{};
	auto v8_epoch = v8pp::to_v8(isolate, epoch);
	double epoch_ms = v8_epoch->NumberValue(isolate->GetCurrentContext()).FromJust();
	check_eq("epoch to_v8", epoch_ms, 0.0);

	// time_point: invalid input
	check_ex<v8pp::invalid_argument>(
		"time_point from string", [isolate]() { v8pp::from_v8<system_clock::time_point>(isolate, v8pp::to_v8(isolate, "hello")); });

	// try_from_v8 for duration
	auto try_dur = v8pp::try_from_v8<milliseconds>(isolate, v8pp::to_v8(isolate, milliseconds{ 42 }));
	check("try duration value", try_dur && *try_dur == milliseconds{ 42 });
	check("try duration from string", !v8pp::try_from_v8<milliseconds>(isolate, v8pp::to_v8(isolate, "x")));
}

void test_convert_arraybuffer(v8::Isolate* isolate)
{
	// Basic round-trip: vector<uint8_t> -> ArrayBuffer -> vector<uint8_t>
	std::vector<uint8_t> data{ 0, 1, 2, 127, 255 };
	auto v8_val = v8pp::to_v8(isolate, data);
	check("vector<uint8_t> to_v8 is ArrayBuffer", v8_val->IsArrayBuffer());
	auto result = v8pp::from_v8<std::vector<uint8_t>>(isolate, v8_val);
	check_eq("arraybuffer round-trip size", result.size(), data.size());
	check("arraybuffer round-trip data", result == data);

	// Empty vector
	std::vector<uint8_t> empty;
	auto v8_empty = v8pp::to_v8(isolate, empty);
	check("empty vector to_v8 is ArrayBuffer", v8_empty->IsArrayBuffer());
	auto empty_result = v8pp::from_v8<std::vector<uint8_t>>(isolate, v8_empty);
	check("empty arraybuffer", empty_result.empty());

	// from_v8 from ArrayBufferView (Uint8Array)
	{
		v8::EscapableHandleScope scope(isolate);
		std::vector<uint8_t> src{ 10, 20, 30 };
		auto ab = v8pp::to_v8(isolate, src);
		auto typed = v8::Uint8Array::New(ab.As<v8::ArrayBuffer>(), 0, 3);
		auto view_result = v8pp::from_v8<std::vector<uint8_t>>(isolate, typed);
		check("from Uint8Array", view_result == src);
		auto slice = v8::DataView::New(ab, 1, 1);
		check("DataView uses its own offset and length", v8pp::from_v8<std::vector<uint8_t>>(isolate, slice) == std::vector<uint8_t>{ 20 });
	}

	// Invalid input
	check_ex<v8pp::invalid_argument>(
		"vector<uint8_t> from int", [isolate]() { v8pp::from_v8<std::vector<uint8_t>>(isolate, v8pp::to_v8(isolate, 42)); });
	check_ex<v8pp::invalid_argument>(
		"vector<uint8_t> from string", [isolate]() { v8pp::from_v8<std::vector<uint8_t>>(isolate, v8pp::to_v8(isolate, "hello")); });

	// try_from_v8
	auto try_buf = v8pp::try_from_v8<std::vector<uint8_t>>(isolate, v8pp::to_v8(isolate, std::vector<uint8_t>{ 5, 6, 7 }));
	check("try arraybuffer value", try_buf && *try_buf == std::vector<uint8_t>{ 5, 6, 7 });
	check("try arraybuffer from string", !v8pp::try_from_v8<std::vector<uint8_t>>(isolate, v8pp::to_v8(isolate, "x")));
}

void test_convert_span(v8::Isolate* isolate)
{
	// span<uint8_t> -> Uint8Array
	{
		std::vector<uint8_t> data{ 1, 2, 3, 4, 5 };
		std::span<uint8_t> sp(data);
		auto v8_val = v8pp::to_v8(isolate, sp);
		check("span<uint8_t> to_v8 is Uint8Array", v8_val->IsUint8Array());
		// Read back through ArrayBufferView
		auto view = v8_val.As<v8::Uint8Array>();
		check_eq("span<uint8_t> length", static_cast<size_t>(view->Length()), data.size());
	}

	// span<int32_t> -> Int32Array
	{
		std::vector<int32_t> data{ -1, 0, 1, 100 };
		std::span<int32_t> sp(data);
		auto v8_val = v8pp::to_v8(isolate, sp);
		check("span<int32_t> to_v8 is Int32Array", v8_val->IsInt32Array());
		auto view = v8_val.As<v8::Int32Array>();
		check_eq("span<int32_t> length", static_cast<size_t>(view->Length()), data.size());
	}

	// span<float> -> Float32Array
	{
		std::vector<float> data{ 1.0f, 2.5f, 3.14f };
		std::span<float> sp(data);
		auto v8_val = v8pp::to_v8(isolate, sp);
		check("span<float> to_v8 is Float32Array", v8_val->IsFloat32Array());
		auto view = v8_val.As<v8::Float32Array>();
		check_eq("span<float> length", static_cast<size_t>(view->Length()), data.size());
	}

	// span<double> -> Float64Array
	{
		std::vector<double> data{ 1.0, 2.0 };
		std::span<double> sp(data);
		auto v8_val = v8pp::to_v8(isolate, sp);
		check("span<double> to_v8 is Float64Array", v8_val->IsFloat64Array());
	}

	// Empty span
	{
		std::span<uint8_t> empty;
		auto v8_val = v8pp::to_v8(isolate, empty);
		check("empty span to_v8 is Uint8Array", v8_val->IsUint8Array());
		auto view = v8_val.As<v8::Uint8Array>();
		check_eq("empty span length", static_cast<size_t>(view->Length()), size_t{ 0 });
	}

	// span data is copied (modifying original doesn't affect JS)
	{
		std::vector<int32_t> data{ 10, 20, 30 };
		std::span<int32_t> sp(data);
		auto v8_val = v8pp::to_v8(isolate, sp);
		data[0] = 999; // modify original
		auto view = v8_val.As<v8::Int32Array>();
		v8::Local<v8::Value> first;
		check("span copy semantics",
			view->Get(isolate->GetCurrentContext(), 0).ToLocal(&first) && v8pp::from_v8<int32_t>(isolate, first) == 10);
	}
}

namespace {

struct scripted_number
{
	v8pp::context* context = nullptr;
	std::string_view source;
};

} // namespace

template<>
struct v8pp::convert<scripted_number> : v8pp::convert<int>
{
	static to_type to_v8(v8::Isolate* isolate, scripted_number const& item)
	{
		auto const fallback = convert<int>::to_v8(isolate, 0);
		if (item.context)
		{
			auto const result = item.context->run_script(item.source);
			if (!result.IsEmpty())
			{
				return result.As<v8::Number>();
			}
		}
		// A converter may return a nonempty handle with a pending script exception.
		return fallback;
	}
};

namespace {

void test_dense_arrays(v8pp::context& context)
{
	auto* isolate = context.isolate();
	{
		v8::HandleScope scope(isolate);
		std::vector<scripted_number> input(v8pp::detail::array_builder::buffered_capacity + 1);
		input[0] = { &context, "globalThis.arrayStep = 1; Promise.resolve().then(() => { arrayStep = 2; }); arrayStep" };
		input[1] = { &context, "arrayStep" };
		auto const values = v8pp::to_v8(isolate, input);
		v8::Local<v8::Value> first, second;
		check("large custom conversions preserve the JavaScript call boundary",
			!values.IsEmpty() && values->Length() == input.size() && values->Get(context.impl(), 0).ToLocal(&first) &&
				values->Get(context.impl(), 1).ToLocal(&second) && v8pp::from_v8<int>(isolate, first) == 1 &&
				v8pp::from_v8<int>(isolate, second) == 2);

		auto const error = v8::Object::New(isolate);
		context.value("arrayError", error);
		input[0] = input[1] = {};
		input[128] = { &context, "throw arrayError" };
		input[129] = { &context, "arrayStep = 3" };
		{
			v8::TryCatch caught(isolate);
			auto const rejected = v8pp::to_v8(isolate, input);
			check("dense conversion preserves the pending exception",
				rejected.IsEmpty() && caught.HasCaught() && caught.Exception() == error);
		}
		check("dense conversion stops after a script exception", run_script<int>(context, "arrayStep") == 2);
	}
	{
		v8::HandleScope scope(isolate);
		std::vector<uint32_t> input(v8pp::detail::array_builder::dense_capacity + 2);
		std::iota(input.begin(), input.end(), 0u);
		input.front() = (std::numeric_limits<uint32_t>::max)();
		auto const values = v8pp::to_v8(isolate, input);
		check("buffered values and the streamed tail share one array", !values.IsEmpty() && values->Length() == input.size());
		isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
		context.value("denseNumbers", values);
		check("numeric conversion preserves unsigned values and order through the tail", run_script<bool>(context, R"(
			((numbers) => {
				delete globalThis.denseNumbers;
				if (numbers[0] !== 0xffffffff) return false;
				for (let i = 1; i < numbers.length; ++i) {
					if (numbers[i] !== i) return false;
				}
				return true;
			})(denseNumbers)
		)"));
	}
}

struct array_entry
{
	v8::Local<v8::Value> value;
	int& visits;
	bool fail = false;

	friend v8::Local<v8::Value> to_v8(v8::Isolate* isolate, array_entry const& entry)
	{
		++entry.visits;
		if (entry.fail)
		{
			isolate->ThrowException(entry.value);
		}
		return entry.value;
	}
};

void test_iterator_arrays(v8::Isolate* isolate)
{
	auto const empty = v8pp::to_v8(isolate, std::initializer_list<int>{});
	check("an empty initializer list produces an array", !empty.IsEmpty() && empty->Length() == 0);

	std::istringstream input("3 1 4");
	auto const streamed = v8pp::to_v8(isolate, std::istream_iterator<int>(input), std::istream_iterator<int>{});
	check_eq("input iterators are consumed once", v8pp::from_v8<std::vector<int>>(isolate, streamed), std::vector{ 3, 1, 4 });

	struct cursor
	{
		int value;
		bool operator!=(cursor end) const { return value != end.value; }
		int operator*() const { return value; }
		void operator++() { ++value; }
	};
	auto const legacy = v8pp::to_v8(isolate, cursor{ 2 }, cursor{ 4 });
	check_eq("iterators without traits or equality", v8pp::from_v8<std::vector<int>>(isolate, legacy), std::vector{ 2, 3 });

	auto const marker = v8::Object::New(isolate);
	{
		struct sized_sequence
		{
			using value_type = int;
			v8::Isolate* isolate;
			v8::Local<v8::Object> error;
			std::vector<int> values{ 42 };
			mutable bool started = false;
			auto size() const
			{
				isolate->ThrowException(error);
				return values.size();
			}
			auto begin() const
			{
				started = true;
				return values.begin();
			}
			auto end() const { return values.end(); }
			void emplace_back(int n) { values.emplace_back(n); }
		};
		sized_sequence const items{ isolate, marker };
		v8::TryCatch caught(isolate);
		auto const result = v8pp::to_v8(isolate, items);
		check("a size failure prevents iteration", !items.started);
		check("a size failure discards the array and preserves the exception",
			result.IsEmpty() && caught.HasCaught() && caught.Exception() == marker);
	}

	int visits = 0;
	array_entry const item{ marker, visits };
	array_entry const failure{ marker, visits, true };
	v8::TryCatch caught(isolate);
	auto const result = v8pp::to_v8(isolate, { item, failure, item });
	check(
		"throwing with a nonempty result preserves the exception", result.IsEmpty() && caught.HasCaught() && caught.Exception() == marker);
	check_eq("a throwing converter stops iteration", visits, 2);
}

} // namespace

void test_conversion_failures(v8pp::context& context)
{
	struct Item
	{
	};
	auto* isolate = context.isolate();
	v8pp::class_<Item> binding(isolate);
	Item unregistered;
	auto rejects_empty = [isolate](std::string_view name, auto const& value)
	{
		check_ex<std::runtime_error>(name, [&] { v8pp::to_v8(isolate, value); });
	};
	rejects_empty("tuple with an unregistered object", std::tuple{ &unregistered, 1 });
	rejects_empty("pair with an unregistered object", std::pair{ 1, &unregistered });
	rejects_empty("sequence with a null native pointer", std::vector<Item*>{ nullptr });
	rejects_empty("set with an unregistered object", std::set{ &unregistered });
	rejects_empty("map with an unregistered key", std::map<Item*, int>{ { &unregistered, 1 } });
	rejects_empty("map with an unregistered value", std::map<int, Item*>{ { 1, &unregistered } });
	check_ex<std::runtime_error>("iterator range with an unregistered object", [&] { v8pp::to_v8(isolate, { &unregistered }); });

	context.function("review_vector", [](std::vector<int> const&) { return 1; });
	context.function("review_tuple", [](std::tuple<int, int> const&) { return 1; });
	context.function("review_pair", [](std::pair<int, int>) { return 1; });
	context.function("review_set", [](std::set<int> const&) { return 1; });
	context.function("review_map", [](std::map<std::string, int> const&) { return 1; });
	check("container getters preserve original exceptions", run_script<bool>(context, R"(
		(() => {
			const original = {reason: 'getter failure'};
			for (const fn of [review_vector, review_tuple, review_pair, review_set]) {
				const input = Object.defineProperty([1, 2], '0', {get() {throw original;}});
				try {fn(input); return false;} catch (error) {if (error !== original) return false;}
			}
			for (const input of [
				{get value() {throw original;}},
				new Proxy({value: 1}, {get() {throw original;}}),
				new Proxy({}, {ownKeys() {throw original;}})
			]) {
				try {review_map(input); return false;} catch (error) {if (error !== original) return false;}
			}
			return true;
		})()
	)"));
	context.function("review_vector_out", [] { return std::vector<int>{ 42 }; });
	context.function("review_tuple_out", [] { return std::tuple<int, int>{ 42, 7 }; });
	context.function("review_pair_out", [] { return std::pair<int, int>{ 42, 7 }; });
	context.function("review_set_out", [] { return std::set<int>{ 42 }; });
	context.function("review_map_out", [] { return std::map<std::string, int>{ { "value", 42 } }; });
	context.function("review_proto_out", [] { return std::map<std::string, std::string>{ { "__proto__", "data" } }; });
	check("container output defines own data properties", run_script<bool>(context, R"(
		(() => {
			Object.defineProperty(Array.prototype, '0', {configurable: true, set() {throw 'array setter';}});
			Object.defineProperty(Object.prototype, 'value', {configurable: true, set() {throw 'object setter';}});
			try {
				return review_vector_out()[0] === 42 && review_tuple_out()[0] === 42 &&
					review_pair_out()[0] === 42 && review_set_out()[0] === 42 && review_map_out().value === 42;
			} finally {
				delete Array.prototype[0]; delete Object.prototype.value;
			}
		})()
	)"));
	check("map output preserves __proto__ as an own key", run_script<bool>(context, R"(
		(() => {const result = review_proto_out();
			return Object.prototype.hasOwnProperty.call(result, '__proto__') && result.__proto__ === 'data' &&
				Object.getPrototypeOf(result) === Object.prototype;})()
	)"));
	context.function("review_i64", [](int64_t value) { return std::to_string(value); });
	context.function("review_u64", [](uint64_t value) { return std::to_string(value); });
	check("64-bit conversions check bounds", run_script<bool>(context, R"(
		(() => {
			if (review_i64(9223372036854775807n) !== '9223372036854775807' ||
				review_u64(18446744073709551615n) !== '18446744073709551615' ||
				review_u64(2 ** 63) !== '9223372036854775808') return false;
			for (const fn of [review_i64, review_u64]) {
				for (const value of [1n << 64n, Infinity, NaN, 2 ** 64]) {
					try {fn(value); return false;} catch (error) {}
				}
			}
			try {review_u64(-1n); return false;} catch (error) {}
			try {review_u64(-1); return false;} catch (error) {}
			return true;
		})()
	)"));
}

template<typename T>
concept maps_local_values =
	requires(v8::Isolate* isolate, std::span<v8::Local<T>> values) { v8pp::to_array(isolate, values, std::identity{}); };

static_assert(maps_local_values<v8::Object>);
static_assert(!maps_local_values<v8::Context>);

void test_to_array(v8pp::context& context)
{
	auto* isolate = context.isolate();
	context.function("map_values",
		[](v8::Isolate* iso, v8::Local<v8::Object> source, int on_error)
		{
			return v8pp::to_array(iso, std::array{ 0u, 1u, 2u, 3u },
				[&](uint32_t index) -> v8::Local<v8::Value>
				{
					v8::Local<v8::Value> value;
					if (!source->Get(iso->GetCurrentContext(), index).ToLocal(&value))
					{
						if (on_error == 1)
						{
							return source;
						}
						if (on_error == 2)
						{
							throw std::runtime_error("secondary failure");
						}
						return {};
					}
					return value->IsNull() ? v8::Local<v8::Value>{} : value;
				});
		});
	check("mapping preserves identity and order, skips empty handles and creates fresh own elements", run_script<bool>(context, R"(
		(() => {
			const first = {}, last = {}, input = [first, null, undefined, last];
			const oldLength = Array.prototype.length;
			Object.defineProperty(Array.prototype, '0', {configurable: true, set() {throw 'inherited setter';}});
			try {
				const a = map_values(input, 0), b = map_values(input, 0);
				return Array.isArray(a) && a !== b && a.length === 3 && a[0] === first && b[0] === first &&
					1 in a && a[1] === undefined && a[2] === last && b[2] === last;
			} finally { delete Array.prototype[0]; Array.prototype.length = oldLength; }
		})()
	)"));
	check("a pending script exception stops mapping even with a nonempty result or a native throw", run_script<bool>(context, R"(
		(() => {
			const marker = {};
			for (const onError of [0, 1, 2]) {
				let visits = '';
				const source = {
					get 0() { visits += 'a'; return this; },
					get 1() { visits += 'b'; throw marker; },
					get 2() { visits += 'c'; return this; }
				};
				try { map_values(source, onError); return false; }
				catch (error) { if (error !== marker || visits !== 'ab') return false; }
			}
			return true;
		})()
	)"));

	context.value("map_stream_count", v8pp::to_v8(isolate, static_cast<unsigned>(v8pp::detail::array_builder::buffered_capacity + 4)));
	context.function("map_boxed",
		[isolate](unsigned count, v8::Local<v8::Object> marker)
		{
			std::vector<unsigned> indices(count);
			std::iota(indices.begin(), indices.end(), 0u);
			return v8pp::to_array(isolate, std::span<unsigned const>{ indices },
				[isolate, count, marker](unsigned index) -> v8::Local<v8::Value>
				{
					if (index == 64 || index == 131 || index + 1 == count)
					{
						isolate->RequestGarbageCollectionForTesting(v8::Isolate::GarbageCollectionType::kFullGarbageCollection);
					}
					if (index == 127)
					{
						return {};
					}
					if (index + 1 == count)
					{
						return marker;
					}
					if (index < 132)
					{
						return v8::NumberObject::New(isolate, index);
					}
					return v8::Integer::New(isolate, static_cast<int>(index));
				});
		});
	check("mapped objects survive collection across buffered and streamed own-property writes", run_script<bool>(context, R"(
		(() => {
			const oldLength = Array.prototype.length;
			const firstStreamed = map_stream_count - 4;
			for (const index of [128, firstStreamed]) {
				Object.defineProperty(Array.prototype, index, {configurable: true, set() {throw 'inherited setter';}});
			}
			try {
				for (const count of [132, map_stream_count]) {
					const marker = {}, values = map_boxed(count, marker);
					if (values.length !== count - 1 || values[values.length - 1] !== marker) return false;
					for (let i = 0; i < values.length; ++i) {
						const descriptor = Object.getOwnPropertyDescriptor(values, i);
						if (!descriptor || !descriptor.writable || !descriptor.enumerable || !descriptor.configurable ||
							(i + 1 < values.length && descriptor.value.valueOf() !== (i < 127 ? i : i + 1))) return false;
					}
				}
				return true;
			} finally {
				delete Array.prototype[128];
				delete Array.prototype[firstStreamed];
				Array.prototype.length = oldLength;
			}
		})()
	)"));

	// Reading a transform or advancing a filter can enter JavaScript outside the mapper.
	auto const object = context.run_script("({0: true, get 1() { throw this; }})");
	check("lazy range source", !object.IsEmpty() && object->IsObject());
	auto const source = object.As<v8::Object>();
	int reads = 0;
	auto const read = [&](uint32_t index)
	{
		++reads;
		v8::Local<v8::Value> value;
		if (!source->Get(isolate->GetCurrentContext(), index).ToLocal(&value))
		{
			return v8::Local<v8::Value>{};
		}
		return value;
	};
	auto const check_lazy = [&](auto&& range)
	{
		v8::TryCatch caught(isolate);
		int mapped = 0;
		reads = 0;
		auto const result = v8pp::to_array(isolate, range,
			[&](auto)
			{
				++mapped;
				return source;
			});
		check_eq("a lazy search stops at a throwing getter", reads, 2);
		check_eq("no mapping after a throwing getter in a lazy range", mapped, 1);
		check("a lazy range error prevents array publication", result.IsEmpty() && caught.HasCaught() && caught.Exception() == source);
	};
	std::array const indices{ 0u, 1u, 2u };
	check_lazy(indices | std::views::transform(read));
	check_lazy(indices |
		std::views::filter(
			[&](uint32_t index)
			{
				auto const value = read(index);
				// End the filter's search immediately so to_array can observe the pending exception.
				return value.IsEmpty() || value->IsTrue();
			}));
	// A failure while advancing past the last item must also discard the partial result.
	check_lazy(std::span{ indices }.first<2>() | std::views::filter([&](uint32_t index) { return !read(index).IsEmpty(); }));

	// The range releases its read guard when the last copy of the sentinel goes away.
	{
		struct guarded_range
		{
			using cursor = std::forward_list<int>::const_iterator;
			struct sentinel
			{
				cursor last;
				std::shared_ptr<void> guard;
				bool operator==(cursor const& it) const { return it == last; }
			};
			v8::Isolate* isolate;
			v8::Local<v8::Object> error;
			std::forward_list<int> values{ 1 };
			cursor begin() const { return values.begin(); }
			sentinel end() const
			{
				return { values.end(),
					{ nullptr, [this](void*)
						{
							isolate->ThrowException(error);
						} } };
			}
		};
		v8::TryCatch caught(isolate);
		int mapped = 0;
		auto const result = v8pp::to_array(isolate, guarded_range{ isolate, source }, [&](int) { return v8pp::to_v8(isolate, ++mapped); });
		check_eq("the range finishes mapping before releasing the guard", mapped, 1);
		check("a sentinel cleanup failure discards the array", result.IsEmpty() && caught.HasCaught() && caught.Exception() == source);
	}

	std::forward_list<int> unsized(1025);
	std::iota(unsized.begin(), unsized.end(), 0);
	auto const filtered = v8pp::to_array(isolate, unsized,
		[isolate](int n) -> v8::Local<v8::Value>
		{
			if (n % 2 != 0)
			{
				return {};
			}
			return v8pp::to_v8(isolate, n / 2);
		});
	std::vector<int> expected(513);
	std::iota(expected.begin(), expected.end(), 0);
	check_eq(
		"unsized mapping preserves order and skips across buffer growth", v8pp::from_v8<std::vector<int>>(isolate, filtered), expected);

	// Conversion to a mapper parameter may leave a temporary alive until the call's full expression ends.
	struct mapper_input
	{
		v8::Isolate* isolate;
		v8::Local<v8::Value> const& marker;
	};
	struct mapper_argument
	{
		mapper_input const& input;
		mapper_argument(mapper_input const& value) : input(value) {}
		~mapper_argument() { input.isolate->ThrowException(input.marker); }
	};
	v8::Local<v8::Value> const marker = source;
	std::array const mapper_inputs{ mapper_input{ isolate, marker }, mapper_input{ isolate, marker } };
	for (std::size_t count : { 1u, 2u })
	{
		v8::TryCatch caught(isolate);
		int mapped = 0;
		auto const result = v8pp::to_array(isolate, std::span{ mapper_inputs }.first(count),
			[&](mapper_argument const&)
			{
				++mapped;
				return marker;
			});
		check("a mapper argument destructor preserves its script exception",
			result.IsEmpty() && caught.HasCaught() && caught.Exception() == marker);
		check_eq("a mapper argument destructor stops subsequent mapping", mapped, 1);
	}

	{
		struct borrowed_value
		{
			v8::Local<v8::Value>& slot;
			borrowed_value(v8::Local<v8::Value>& value) : slot(value) {}
			~borrowed_value() { slot.Clear(); }
			v8::Local<v8::Value> const& get() const { return slot; }
		};
		std::array slots{ marker };
		auto const copied = [&](v8::Local<v8::Array> result)
		{
			v8::Local<v8::Value> first;
			return slots[0].IsEmpty() && !result.IsEmpty() && result->Length() == 1 &&
				result->Get(isolate->GetCurrentContext(), 0u).ToLocal(&first) && first == marker;
		};
		check("a borrowed mapper result is copied before argument cleanup",
			copied(v8pp::to_array(isolate, slots, [](borrowed_value const& value) -> v8::Local<v8::Value> const& { return value.slot; })));

		struct proxy
		{
			v8::Local<v8::Value>& slot;
			borrowed_value operator*() const { return borrowed_value{ slot }; }
		};
		slots[0] = marker;
		check("a member getter result is copied before the proxy's temporary owner expires",
			copied(v8pp::to_array(isolate, std::array{ proxy{ slots[0] } }, &borrowed_value::get)));
	}

	auto const empty = v8pp::to_array(isolate, std::span<v8::Local<v8::Object>>{}, std::identity{});
	check("an empty range produces an empty array", !empty.IsEmpty() && empty->Length() == 0);

	int calls = 0;
	check_ex<std::domain_error>("a native mapper exception propagates",
		[&]
		{
			(void)v8pp::to_array(isolate, std::forward_list<int>{ 1, 2, 3 },
				[&](int n)
				{
					++calls;
					if (n == 2)
					{
						throw std::domain_error("no result");
					}
					return v8pp::to_v8(isolate, n);
				});
		});
	check_eq("no mapping after a native exception", calls, 2);

	auto const too_many = std::views::iota(uint64_t{ 0 }, uint64_t{ (std::numeric_limits<uint32_t>::max)() } + 1);
	check_ex<std::length_error>("an oversized range is rejected before allocation or mapping",
		[&]
		{
			(void)v8pp::to_array(isolate, too_many, [](uint64_t) -> v8::Local<v8::Value> { throw std::logic_error("unexpected call"); });
		});
}

void test_convert()
{
	auto context = make_test_context();
	v8::Isolate* isolate = context.isolate();
	v8::HandleScope scope(isolate);

	v8::Global<v8::Integer> persistent;
	check("empty persistent yields an empty local", v8pp::to_local(isolate, persistent).IsEmpty());
	{
		v8::HandleScope handles(isolate);
		persistent.Reset(isolate, v8::Integer::New(isolate, 42));
	}
	auto const original = v8pp::to_local(isolate, persistent);
	persistent.Reset();
	persistent.Reset(isolate, v8::Integer::New(isolate, 43));
	check_eq("local survives reset and replacement of persistent", original->Value(), 42);
	check_eq("replacement persistent has its own local", v8pp::to_local(isolate, persistent)->Value(), 43);

	test_conv(isolate, 1);
	test_conv(isolate, 2.2);
	test_conv(isolate, true);

	enum old_enum
	{
		A = 1,
		B = 5,
		C = -1
	};
	test_conv(isolate, B);

	enum class new_enum
	{
		X = 'a',
		Y = 'b',
		Z = 'c'
	};
	test_conv(isolate, new_enum::Z);

	test_string_conv(isolate, "qaz");
	test_string_conv(isolate, u"qaz");
#ifdef _WIN32
	test_string_conv(isolate, L"qaz");
#endif
	using namespace std::string_view_literals;
	constexpr auto utf8 = "A\0\U0001F3B5"sv;
	constexpr auto utf16 = u"A\0\U0001F3B5"sv;
	check_eq("UTF-16 to UTF-8 preserves embedded nulls", v8pp::from_v8<std::string>(isolate, v8pp::to_v8(isolate, utf16)), utf8);
	check_eq("UTF-8 to UTF-16 preserves embedded nulls", v8pp::from_v8<std::u16string>(isolate, v8pp::to_v8(isolate, utf8)), utf16);
	// numeric string
	test_string_conv(isolate, "0");

	const std::vector<int> vector{ 1, 2, 3 };
	test_conv(isolate, vector);
	test_conv(isolate, std::deque<unsigned>{ 1, 2, 3 }, vector);
	test_conv(isolate, std::list<int>{ 1, 2, 3 }, vector);

	const std::array<int, 3> array{ 1, 2, 3 };
	test_conv(isolate, array);
	check_ex<std::runtime_error>("wrong array length",
		[isolate, &array]()
		{
			v8::Local<v8::Array> arr = v8pp::to_v8(isolate, array);
			v8pp::from_v8<std::array<int, 2>>(isolate, arr);
		});

	test_conv(isolate, std::map<char, int>{ { 'a', 1 }, { 'b', 2 }, { 'c', 3 } });
	test_conv(isolate, std::multimap<int, int>{ { 1, -1 }, { 2, -2 } });
	test_conv(isolate, std::unordered_map<char, std::string>{ { 'x', "1" }, { 'y', "2" } });
	test_conv(isolate, std::unordered_multimap<std::string, int>{ { "0", 0 }, { "a", 1 }, { "b", 2 } });

	check_eq("initializer list to array", v8pp::from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, { 1, 2, 3 })), vector);

	std::list<int> list = { 1, 2, 3 };
	check_eq(
		"pair of iterators to array", v8pp::from_v8<std::vector<int>>(isolate, v8pp::to_v8(isolate, list.begin(), list.end())), vector);

	test_convert_user_type(isolate);
	test_convert_optional(isolate);
	test_convert_tuple(isolate);
	test_convert_variant(isolate);
	test_convert_crash_safety(isolate);
	test_convert_try_from_v8(isolate);
	test_number_conversion(context);
	test_convert_bigint(isolate);
	test_convert_set(isolate);
	test_convert_pair(isolate);
	test_convert_path(isolate);
	test_convert_chrono(isolate);
	test_convert_arraybuffer(isolate);
	test_convert_span(isolate);
	test_dense_arrays(context);
	test_iterator_arrays(isolate);
	test_to_array(context);
	test_conversion_failures(context);
}
