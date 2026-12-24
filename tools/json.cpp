#include "json.h"

#include <charconv>
#include <cmath>
#include <format>

namespace loonie {
namespace {

// The input may come from another program, so the depth has to be bounded.
constexpr int kMaxDepth = 200;

void appendUtf8(std::string& out, uint32_t code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xc0 | code >> 6);
    out += static_cast<char>(0x80 | (code & 0x3f));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xe0 | code >> 12);
    out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
    out += static_cast<char>(0x80 | (code & 0x3f));
  } else {
    out += static_cast<char>(0xf0 | code >> 18);
    out += static_cast<char>(0x80 | (code >> 12 & 0x3f));
    out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
    out += static_cast<char>(0x80 | (code & 0x3f));
  }
}

class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {}

  Json document() {
    Json result = value(0);
    skipBlanks();
    if (pos_ != text_.size()) fail("text after the end");
    return result;
  }

 private:
  [[noreturn]] void fail(std::string_view problem) const {
    throw JsonError(std::format("JSON: {} at byte {}", problem, pos_));
  }

  char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }

  void skipBlanks() {
    while (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r') ++pos_;
  }

  bool accept(std::string_view word) {
    if (!text_.substr(pos_).starts_with(word)) return false;
    pos_ += word.size();
    return true;
  }

  void expect(char c) {
    skipBlanks();
    if (peek() != c) fail(std::format("expected '{}'", c));
    ++pos_;
  }

  Json value(int depth) {
    if (depth > kMaxDepth) fail("nested too deeply");
    skipBlanks();
    switch (peek()) {
      case '{': return object(depth);
      case '[': return array(depth);
      case '"': return string();
      default: break;
    }
    if (accept("true")) return true;
    if (accept("false")) return false;
    if (accept("null")) return nullptr;
    return number();
  }

  Json object(int depth) {
    Json::Object fields;
    ++pos_;
    skipBlanks();
    if (accept("}")) return fields;
    do {
      skipBlanks();
      if (peek() != '"') fail("expected a field name");
      std::string key = string();
      expect(':');
      fields.emplace_back(std::move(key), value(depth + 1));
      skipBlanks();
    } while (accept(","));
    expect('}');
    return fields;
  }

  Json array(int depth) {
    Json::Array items;
    ++pos_;
    skipBlanks();
    if (accept("]")) return items;
    do {
      items.push_back(value(depth + 1));
      skipBlanks();
    } while (accept(","));
    expect(']');
    return items;
  }

  Json number() {
    size_t end = text_.find_first_not_of("+-0123456789.eE", pos_);
    std::string_view digits = text_.substr(pos_, end == text_.npos ? end : end - pos_);
    const char* last = digits.data() + digits.size();
    int64_t whole;
    if (auto [stop, error] = std::from_chars(digits.data(), last, whole);
        error == std::errc() && stop == last) {
      pos_ += digits.size();
      return whole;
    }
    // strtod and not from_chars, which older libc++ versions lack for doubles.
    std::string copy(digits);
    char* stop = nullptr;
    double value = std::strtod(copy.c_str(), &stop);
    if (copy.empty() || *stop != '\0') fail("expected a value");
    pos_ += digits.size();
    return value;
  }

  uint32_t hex4() {
    std::string_view digits = text_.substr(pos_, 4);
    uint32_t code = 0;
    auto [stop, error] = std::from_chars(digits.data(), digits.data() + digits.size(), code, 16);
    if (digits.size() != 4 || error != std::errc() || stop != digits.data() + 4) {
      fail("expected four hex digits");
    }
    pos_ += 4;
    return code;
  }

  std::string string() {
    std::string out;
    ++pos_;
    while (peek() != '"') {
      if (pos_ >= text_.size()) fail("unclosed string");
      char c = text_[pos_++];
      if (c != '\\') {
        out += c;
        continue;
      }
      char escape = peek();
      ++pos_;
      switch (escape) {
        case '"':
        case '\\':
        case '/': out += escape; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t code = hex4();
          // Characters above 0xffff come as two halves.
          if (code >= 0xd800 && code < 0xdc00 && accept("\\u")) {
            code = 0x10000 + ((code - 0xd800) << 10) + (hex4() - 0xdc00);
          }
          appendUtf8(out, code);
          break;
        }
        default: fail("unknown escape");
      }
    }
    ++pos_;
    return out;
  }

  std::string_view text_;
  size_t pos_ = 0;
};

void writeString(std::string& out, std::string_view text) {
  out += '"';
  for (char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          out += std::format("\\u{:04x}", static_cast<int>(c));
        } else {
          out += c;
        }
    }
  }
  out += '"';
}

template <typename T>
const T& get(const auto& value, std::string_view what) {
  if (const T* found = std::get_if<T>(&value)) return *found;
  throw JsonError(std::format("JSON: expected {}", what));
}

}  // namespace

Json Json::parse(std::string_view text) { return Reader(text).document(); }

std::string Json::dump() const {
  std::string out;
  write(out);
  return out;
}

void Json::write(std::string& out) const {
  if (isNull()) {
    out += "null";
  } else if (const bool* boolean = std::get_if<bool>(&value_)) {
    out += *boolean ? "true" : "false";
  } else if (const int64_t* whole = std::get_if<int64_t>(&value_)) {
    out += std::to_string(*whole);
  } else if (const double* number = std::get_if<double>(&value_)) {
    // JSON has no way to write infinity or NaN.
    out += std::isfinite(*number) ? std::format("{}", *number) : "null";
  } else if (const std::string* text = std::get_if<std::string>(&value_)) {
    writeString(out, *text);
  } else if (const Array* items = std::get_if<Array>(&value_)) {
    out += '[';
    for (size_t i = 0; i < items->size(); ++i) {
      if (i > 0) out += ',';
      (*items)[i].write(out);
    }
    out += ']';
  } else {
    const Object& fields = std::get<Object>(value_);
    out += '{';
    for (size_t i = 0; i < fields.size(); ++i) {
      if (i > 0) out += ',';
      writeString(out, fields[i].first);
      out += ':';
      fields[i].second.write(out);
    }
    out += '}';
  }
}

bool Json::asBool() const { return get<bool>(value_, "true or false"); }
int64_t Json::asInt() const { return get<int64_t>(value_, "a whole number"); }
const std::string& Json::asString() const { return get<std::string>(value_, "a string"); }
const Json::Array& Json::asArray() const { return get<Array>(value_, "an array"); }

const Json& Json::operator[](std::string_view key) const {
  static const Json null;
  if (const Object* fields = std::get_if<Object>(&value_)) {
    for (const auto& [name, value] : *fields) {
      if (name == key) return value;
    }
  }
  return null;
}

}  // namespace loonie
