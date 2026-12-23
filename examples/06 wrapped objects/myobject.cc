#include "myobject.h"
#include <v8pp/convert.hpp>

MyObject::MyObject(v8::FunctionCallbackInfo<v8::Value> const& args) : value_(v8pp::from_v8<double>(args.GetIsolate(), args[0], 0))
{
}
