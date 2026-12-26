#pragma once

// V8 uses numeric_limits<T>::min() and max(). A host may already have
// included windows.h and may still need its function-like macros afterward.
#if defined(_WIN32)
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#endif

#include <v8.h>

#if defined(_WIN32)
#pragma pop_macro("max")
#pragma pop_macro("min")
#endif

namespace v8pp::detail {

// V8 now exposes callback payloads as Data. Our registrations always use
// values, and checked V8 builds require the intermediate Value cast.
template<typename T>
v8::Local<T> callback_data_as(v8::Local<v8::Data> data)
{
	return data.As<v8::Value>().As<T>();
}

template<typename View>
auto view_buffer(v8::Local<View> view)
{
	if constexpr (requires { view->GetBuffer(); })
	{
		return view->GetBuffer();
	}
	else
	{
		return view->Buffer();
	}
}

inline v8::Local<v8::Value> wrapper_prototype(v8::Local<v8::Object> object)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 7)
	return object->GetPrototype();
#elif V8_MAJOR_VERSION > 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION >= 9)
	return object->GetPrototypeV2();
#else
	return object->GetPrototype();
#endif
}

#if V8_MAJOR_VERSION >= 15
using setter_callback_info = v8::PropertyCallbackInfo<v8::Boolean>;
using accessor_setter_callback = v8::AccessorNameSetterCallbackV2;
#else
using setter_callback_info = v8::PropertyCallbackInfo<void>;
using accessor_setter_callback = v8::AccessorNameSetterCallback;
#endif

// Earlier V8 releases take an access-control argument and, on V8 9,
// an empty accessor signature. Select the overload supplied by the SDK.
template<typename ObjectTemplate>
void set_native_data_property(v8::Local<ObjectTemplate> object, v8::Local<v8::Name> name, v8::AccessorNameGetterCallback getter,
	accessor_setter_callback setter, v8::Local<v8::Value> data, v8::SideEffectType effect,
	v8::PropertyAttribute attributes = v8::DontDelete)
{
	if constexpr (requires { object->SetNativeDataProperty(name, getter, setter, data, attributes, effect); })
	{
		object->SetNativeDataProperty(name, getter, setter, data, attributes, effect);
	}
	else if constexpr (requires { object->SetNativeDataProperty(name, getter, setter, data, attributes, {}, effect); })
	{
		object->SetNativeDataProperty(name, getter, setter, data, attributes, {}, effect);
	}
	else
	{
		object->SetNativeDataProperty(name, getter, setter, data, attributes, {}, {}, effect);
	}
}

#if V8_MAJOR_VERSION < 12 || (V8_MAJOR_VERSION == 12 && V8_MINOR_VERSION < 9)
template<typename ObjectTemplate>
void set_class_accessor(v8::Local<ObjectTemplate> object, v8::Local<v8::Name> name, v8::AccessorNameGetterCallback getter,
	accessor_setter_callback setter, v8::Local<v8::Value> data, v8::SideEffectType effect,
	v8::PropertyAttribute attributes = v8::DontDelete)
{
	if constexpr (requires { object->SetAccessor(name, getter, setter, data, attributes, effect); })
	{
		object->SetAccessor(name, getter, setter, data, attributes, effect);
	}
	else if constexpr (requires { object->SetAccessor(name, getter, setter, data, {}, attributes, effect); })
	{
		object->SetAccessor(name, getter, setter, data, {}, attributes, effect);
	}
	else
	{
		object->SetAccessor(name, getter, setter, data, {}, attributes, {}, effect);
	}
}
#endif

inline v8::Local<v8::External> new_external(v8::Isolate* isolate, void* value)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 3)
	return v8::External::New(isolate, value, v8::kExternalPointerTypeTagDefault);
#else
	return v8::External::New(isolate, value);
#endif
}

inline void* external_value(v8::Local<v8::External> value)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 3)
	return value->Value(v8::kExternalPointerTypeTagDefault);
#else
	return value->Value();
#endif
}

inline void* aligned_pointer(v8::Local<v8::Object> object, int index)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 2)
	return object->GetAlignedPointerFromInternalField(index, v8::kEmbedderDataTypeTagDefault);
#else
	return object->GetAlignedPointerFromInternalField(index);
#endif
}

inline void set_aligned_pointer(v8::Local<v8::Object> object, int index, void* value)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 2)
	object->SetAlignedPointerInInternalField(index, value, v8::kEmbedderDataTypeTagDefault);
#else
	object->SetAlignedPointerInInternalField(index, value);
#endif
}

template<typename T>
v8::Local<v8::Object> property_receiver(v8::PropertyCallbackInfo<T> const& info)
{
#if V8_MAJOR_VERSION > 14 || (V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 7)
	return info.Holder();
#elif V8_MAJOR_VERSION == 14 && V8_MINOR_VERSION >= 6
	return info.HolderV2();
#else
	return info.This();
#endif
}

} // namespace v8pp::detail
