#include "value.h"

#include <charconv>
#include <cmath>

namespace loonie {

std::string floatToString(double value) {
  // The sign of a NaN depends on the processor and on the order of the operands.
  if (std::isnan(value)) return "nan";
  char buffer[32];
  // The shortest text that reads back the same.
  std::string text(buffer, std::to_chars(buffer, std::end(buffer), value).ptr);
  // Keep a whole float recognizable: 2.0 and not 2.
  if (text.find_first_not_of("-0123456789") == std::string::npos) text += ".0";
  return text;
}

}  // namespace loonie
