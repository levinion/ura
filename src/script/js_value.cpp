#include "script/js_value.hpp"

#include <string>
#include <string_view>

namespace ura {

JsValue::JsValue(JSContext* ctx, JSValue value) : ctx_(ctx), value_(value) {}

JsValue::JsValue(JsValue&& other) noexcept :
  ctx_(other.ctx_),
  value_(other.value_) {
  other.ctx_ = nullptr;
  other.value_ = JS_UNDEFINED;
}

JsValue& JsValue::operator=(JsValue&& other) noexcept {
  if (this != &other) {
    this->reset();
    this->ctx_ = other.ctx_;
    this->value_ = other.value_;
    other.ctx_ = nullptr;
    other.value_ = JS_UNDEFINED;
  }
  return *this;
}

JsValue::~JsValue() {
  this->reset();
}

JSValue JsValue::get() const {
  return this->value_;
}

JSValue JsValue::release() {
  auto value = this->value_;
  this->value_ = JS_UNDEFINED;
  return value;
}

bool JsValue::is_exception() const {
  return this->ctx_ && JS_IsException(this->value_);
}

bool JsValue::is_undefined() const {
  return JS_IsUndefined(this->value_);
}

void JsValue::reset() {
  if (this->ctx_) {
    JS_FreeValue(this->ctx_, this->value_);
    this->ctx_ = nullptr;
    this->value_ = JS_UNDEFINED;
  }
}

std::string js_string(JSContext* ctx, JSValueConst value) {
  std::size_t length = 0;
  const char* text = JS_ToCStringLen(ctx, &length, value);
  if (!text)
    return {};
  std::string result(text, length);
  JS_FreeCString(ctx, text);
  return result;
}

std::string exception_text(JSContext* ctx) {
  auto exception = JsValue(ctx, JS_GetException(ctx));
  if (JS_IsError(exception.get())) {
    auto message =
      JsValue(ctx, JS_GetPropertyStr(ctx, exception.get(), "message"));
    if (!JS_IsException(message.get())) {
      auto text = js_string(ctx, message.get());
      if (!text.empty())
        return text;
    }
  }
  auto text = js_string(ctx, exception.get());
  return text.empty() ? "JavaScript exception" : text;
}

hierro::Status js_status(JSContext* ctx, std::string_view context) {
  auto message = exception_text(ctx);
  if (!context.empty())
    return hierro::Internal(std::string(context) + ": " + message);
  return hierro::Internal(std::move(message));
}

glz::generic generic_from_js(JSContext* ctx, JSValueConst value) {
  auto text =
    JsValue(ctx, JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED));
  glz::generic result;
  if (text.is_exception())
    return result;
  auto source = js_string(ctx, text.get());
  if (glz::read_json(result, source))
    return glz::generic {};
  return result;
}

JSValue js_from_generic(JSContext* ctx, const glz::generic& value) {
  std::string text;
  if (glz::write_json(value, text))
    return JS_UNDEFINED;
  return JS_ParseJSON(ctx, text.data(), text.size(), "<generic>");
}

} // namespace ura
