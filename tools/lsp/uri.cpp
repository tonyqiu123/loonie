#include "lsp/uri.h"

#include <cctype>
#include <charconv>
#include <format>

namespace loonie::lsp {
namespace {

constexpr std::string_view kFile = "file://";

}  // namespace

std::string pathOf(std::string_view uri) {
  if (!uri.starts_with(kFile)) return std::string(uri);
  uri.remove_prefix(kFile.size());
  std::string path;
  for (size_t i = 0; i < uri.size(); ++i) {
    unsigned byte = 0;
    const char* digits = uri.data() + i + 1;
    if (uri[i] == '%' && i + 2 < uri.size() &&
        std::from_chars(digits, digits + 2, byte, 16).ptr == digits + 2) {
      path += static_cast<char>(byte);
      i += 2;
    } else {
      path += uri[i];
    }
  }
  return path;
}

std::string uriOf(std::string_view path) {
  std::string uri(kFile);
  for (char c : path) {
    auto byte = static_cast<unsigned char>(c);
    bool isPlain = std::isalnum(byte) || std::string_view("/-_.~").find(c) != std::string_view::npos;
    uri += isPlain ? std::string(1, c) : std::format("%{:02X}", byte);
  }
  return uri;
}

}  // namespace loonie::lsp
