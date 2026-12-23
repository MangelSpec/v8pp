#pragma once

#include <v8.h>

class MyObject
{
public:
	explicit MyObject(v8::FunctionCallbackInfo<v8::Value> const& args);
	[[nodiscard]] double value() const noexcept { return value_; }

private:
	double value_;
};
