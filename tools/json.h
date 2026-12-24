// A small JSON value with a reader and a writer. The playground and the language
// server talk to JavaScript with it.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace loonie {

class JsonError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class Json {
 public:
  using Array = std::vector<Json>;
  // In the order the fields were added, so output is stable. Objects here have a
  // handful of fields, so a linear search is fine.
  using Object = std::vector<std::pair<std::string, Json>>;

  Json() = default;  // null
  Json(std::nullptr_t) {}
  Json(bool value) : value_(value) {}
  Json(int value) : value_(static_cast<int64_t>(value)) {}
  Json(int64_t value) : value_(value) {}
  Json(size_t value) : value_(static_cast<int64_t>(value)) {}
  Json(double value) : value_(value) {}
  Json(const char* value) : value_(std::string(value)) {}
  Json(std::string_view value) : value_(std::string(value)) {}
  Json(std::string value) : value_(std::move(value)) {}
  Json(Array value) : value_(std::move(value)) {}
  Json(Object value) : value_(std::move(value)) {}

  // Throws JsonError with the position of the first problem.
  static Json parse(std::string_view text);
  std::string dump() const;

  bool isNull() const { return std::holds_alternative<std::monostate>(value_); }
  bool isInt() const { return std::holds_alternative<int64_t>(value_); }
  bool isString() const { return std::holds_alternative<std::string>(value_); }
  bool isArray() const { return std::holds_alternative<Array>(value_); }
  bool isObject() const { return std::holds_alternative<Object>(value_); }

  // These throw JsonError when the value is of another kind.
  bool asBool() const;
  int64_t asInt() const;
  const std::string& asString() const;
  const Array& asArray() const;

  // A field of an object, or null when it is missing or this is not an object.
  // So a chain of lookups needs one check at the end.
  const Json& operator[](std::string_view key) const;

 private:
  void write(std::string& out) const;

  std::variant<std::monostate, bool, int64_t, double, std::string, Array, Object> value_;
};

}  // namespace loonie
