#include "check/suggest.h"

#include <algorithm>
#include <format>
#include <vector>

namespace loonie {
namespace {

size_t editDistance(const std::string& a, const std::string& b) {
  std::vector<size_t> row(b.size() + 1);
  for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    size_t diagonal = row[0];
    row[0] = i;
    for (size_t j = 1; j <= b.size(); ++j) {
      size_t substitute = diagonal + (a[i - 1] != b[j - 1]);
      diagonal = row[j];
      row[j] = std::min({substitute, row[j] + 1, row[j - 1] + 1});
    }
  }
  return row.back();
}

}  // namespace

std::string suggest(const std::string& name, const std::set<std::string>& candidates) {
  size_t best = name.size() / 3 + 2;
  std::string match;
  for (const std::string& candidate : candidates) {
    size_t distance = editDistance(name, candidate);
    if (distance < best && distance < name.size()) {
      best = distance;
      match = candidate;
    }
  }
  return match.empty() ? "" : std::format("did you mean '{}'?", match);
}

}  // namespace loonie
