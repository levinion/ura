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

std::string value_text(JSContext* ctx, JSValueConst value) {
  auto owned = JsValue(ctx, JS_DupValue(ctx, value));
  if (JS_IsError(owned.get())) {
    std::string message;
    auto message_value =
      JsValue(ctx, JS_GetPropertyStr(ctx, owned.get(), "message"));
    if (!JS_IsException(message_value.get()))
      message = js_string(ctx, message_value.get());

    auto stack_value =
      JsValue(ctx, JS_GetPropertyStr(ctx, owned.get(), "stack"));
    if (!JS_IsException(stack_value.get())) {
      auto stack = js_string(ctx, stack_value.get());
      if (!stack.empty()) {
        // QuickJS may already include the message in `stack`; keep whatever
        // carries the most information so the failing line stays visible.
        if (message.empty() || stack.find(message) != std::string::npos)
          return stack;
        return message + "\n" + stack;
      }
    }
    if (!message.empty())
      return message;
  }
  auto text = js_string(ctx, owned.get());
  return text.empty() ? "JavaScript exception" : text;
}

std::string exception_text(JSContext* ctx) {
  auto exception = JsValue(ctx, JS_GetException(ctx));
  // QuickJS signals allocation failure with a null exception value
  // (the error object itself could not be allocated); surface that as
  // "out of memory" instead of the literal text "null".
  if (JS_IsNull(exception.get()))
    return "out of memory";
  return value_text(ctx, exception.get());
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
