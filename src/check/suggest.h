// "Did you mean ...?"
#pragma once

#include <set>
#include <string>

namespace loonie {

// A help line with the candidate that is closest to `name`, or "" if none is
// close. The set is sorted, so the answer does not depend on hash order.
std::string suggest(const std::string& name, const std::set<std::string>& candidates);

}  // namespace loonie
