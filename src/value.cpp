#include "value.h"

#include <cmath>
#include <format>

namespace loonie {

std::string floatToString(double value) {
  // The sign of a NaN depends on the processor and on the order of the operands.
  if (std::isnan(value)) return "nan";
  std::string text = std::format("{}", value);  // the shortest text that reads back the same
  // Keep a whole float recognizable: 2.0 and not 2.
  if (text.find_first_not_of("-0123456789") == std::string::npos) text += ".0";
  return text;
}

}  // namespace loonie
