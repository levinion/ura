#pragma once

#include <cstddef>
#include <string>

#include <glaze/json/generic.hpp>
#include <hierro/core/status.hpp>
#include <quickjs.h>

namespace ura {

class JsValue {
public:
  JsValue() = default;
  JsValue(JSContext* ctx, JSValue value);
  JsValue(const JsValue&) = delete;
  JsValue& operator=(const JsValue&) = delete;
  JsValue(JsValue&& other) noexcept;
  JsValue& operator=(JsValue&& other) noexcept;
  ~JsValue();

  JSValue get() const;
  JSValue release();
  bool is_exception() const;
  bool is_undefined() const;
  void reset();

private:
  JSContext* ctx_ = nullptr;
  JSValue value_ = JS_UNDEFINED;
};

std::string js_string(JSContext* ctx, JSValueConst value);
// Human readable text for an arbitrary value: the message and stack for Error
// objects, the string conversion otherwise.
std::string value_text(JSContext* ctx, JSValueConst value);
std::string exception_text(JSContext* ctx);
hierro::Status js_status(JSContext* ctx, std::string_view context = {});
glz::generic generic_from_js(JSContext* ctx, JSValueConst value);
JSValue js_from_generic(JSContext* ctx, const glz::generic& value);

} // namespace ura
