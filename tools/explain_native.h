// The stages of the native back end for explain(): the IR after every pass that changed
// it, and the assembly for each processor.
#pragma once

#include <string_view>

#include "source.h"
#include "stage.h"

namespace loonie {

// The program must have no errors.
void addNativeStages(Stage& ir, Stage& assembly, const Source& source);

// What a pass does, in a sentence for the page. Empty if there is no such pass.
std::string_view passNote(std::string_view pass);

}  // namespace loonie
