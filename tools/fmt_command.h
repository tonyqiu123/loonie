// `loonie fmt`: formats files in place, or checks that they are formatted.
#pragma once

#include <string>
#include <vector>

namespace loonie {

int fmtCommand(const std::vector<std::string>& args);

}  // namespace loonie
