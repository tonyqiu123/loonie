#include "lsp/connection.h"

#include <charconv>
#include <string>

namespace loonie::lsp {
namespace {

constexpr size_t kMaxLength = size_t{1} << 28;

}  // namespace

std::optional<Json> readMessage(std::istream& in) {
  constexpr std::string_view kLength = "Content-Length:";
  size_t length = 0;
  for (std::string line; std::getline(in, line) && line != "\r" && !line.empty();) {
    if (!line.starts_with(kLength)) continue;  // Content-Type says nothing new
    const char* digits = line.data() + kLength.size();
    while (*digits == ' ') ++digits;
    std::from_chars(digits, line.data() + line.size(), length);
  }
  if (!in) return {};
  if (length == 0 || length > kMaxLength) throw JsonError("a message without a valid length");
  std::string text(length, '\0');
  if (!in.read(text.data(), static_cast<std::streamsize>(length))) return {};
  return Json::parse(text);
}

void writeMessage(std::ostream& out, const Json& message) {
  std::string text = message.dump();
  out << "Content-Length: " << text.size() << "\r\n\r\n" << text << std::flush;
}

}  // namespace loonie::lsp
