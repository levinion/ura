#include "script/js_value.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace ura {

namespace {

  constexpr int kMaxConversionDepth = 64;

  glz::generic generic_from_js_depth(
    JSContext* ctx,
    JSValueConst value,
    int depth
  ) {
    if (depth >= kMaxConversionDepth)
      return glz::generic(nullptr);
    if (JS_IsNull(value) || JS_IsUndefined(value))
      return glz::generic(nullptr);
    if (JS_IsBool(value))
      return glz::generic(JS_ToBool(ctx, value) > 0);
    if (JS_IsNumber(value)) {
      double number = 0.0;
      if (JS_ToFloat64(ctx, &number, value) < 0 || !std::isfinite(number))
        return glz::generic(nullptr);
      return glz::generic(number);
    }
    if (JS_IsString(value))
      return glz::generic(js_string(ctx, value));
    if (JS_IsArray(value)) {
      glz::generic::array_t array;
      auto len_val = JsValue(ctx, JS_GetPropertyStr(ctx, value, "length"));
      uint32_t length = 0;
      if (JS_ToUint32(ctx, &length, len_val.get()) < 0)
        return glz::generic(std::move(array));
      array.reserve(length);
      for (uint32_t i = 0; i < length; ++i) {
        auto elem = JsValue(ctx, JS_GetPropertyUint32(ctx, value, i));
        array.push_back(generic_from_js_depth(ctx, elem.get(), depth + 1));
      }
      return glz::generic(std::move(array));
    }
    if (JS_IsObject(value) && !JS_IsFunction(ctx, value)) {
      glz::generic::object_t object;
      JSPropertyEnum* props = nullptr;
      uint32_t count = 0;
      if (
        JS_GetOwnPropertyNames(
          ctx, &props, &count, value, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY
        )
        < 0
      )
        return glz::generic(std::move(object));
      for (uint32_t i = 0; i < count; ++i) {
        auto prop_val = JsValue(ctx, JS_GetProperty(ctx, value, props[i].atom));
        if (prop_val.is_undefined() || JS_IsFunction(ctx, prop_val.get()))
          continue;
        const char* key = JS_AtomToCString(ctx, props[i].atom);
        if (!key)
          continue;
        std::string key_str(key);
        JS_FreeCString(ctx, key);
        object.emplace(
          std::move(key_str),
          generic_from_js_depth(ctx, prop_val.get(), depth + 1)
        );
      }
      JS_FreePropertyEnum(ctx, props, count);
      return glz::generic(std::move(object));
    }
    return glz::generic(nullptr);
  }

  JSValue
  js_from_generic_depth(JSContext* ctx, const glz::generic& value, int depth) {
    if (depth >= kMaxConversionDepth || value.is_null())
      return JS_NULL;
    if (value.is_boolean())
      return JS_NewBool(ctx, value.get<bool>());
    if (value.is_number())
      return JS_NewFloat64(ctx, value.get<double>());
    if (value.is_string()) {
      const auto& text = value.get<std::string>();
      return JS_NewStringLen(ctx, text.data(), text.size());
    }
    if (value.is_array()) {
      const auto& items = value.get<glz::generic::array_t>();
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < items.size(); ++i) {
        JS_SetPropertyUint32(
          ctx, array, i, js_from_generic_depth(ctx, items[i], depth + 1)
        );
      }
      return array;
    }
    if (value.is_object()) {
      const auto& map = value.get<glz::generic::object_t>();
      JSValue obj = JS_NewObject(ctx);
      for (const auto& [k, v] : map) {
        JS_SetPropertyStr(
          ctx, obj, k.c_str(), js_from_generic_depth(ctx, v, depth + 1)
        );
      }
      return obj;
    }
    return JS_NULL;
  }

} // namespace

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
  return JS_IsException(this->value_);
}

bool JsValue::is_undefined() const {
  return JS_IsUndefined(this->value_);
}

void JsValue::reset() {
  if (this->ctx_)
    JS_FreeValue(this->ctx_, this->value_);
  this->ctx_ = nullptr;
  this->value_ = JS_UNDEFINED;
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
  auto message = js_string(ctx, value);
  if (JS_IsError(value) || JS_IsObject(value)) {
    auto stack = JsValue(ctx, JS_GetPropertyStr(ctx, value, "stack"));
    if (!stack.is_undefined() && !JS_IsNull(stack.get())) {
      auto stack_text = js_string(ctx, stack.get());
      if (!stack_text.empty())
        message += "\n" + stack_text;
    }
  }
  return message;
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

glz::generic generic_from_js(JSContext* ctx, JSValueConst value) {
  return generic_from_js_depth(ctx, value, 0);
}

JSValue js_from_generic(JSContext* ctx, const glz::generic& value) {
  return js_from_generic_depth(ctx, value, 0);
}

} // namespace ura
