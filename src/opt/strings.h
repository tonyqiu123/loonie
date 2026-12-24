// String building: `text = text + piece` in a loop, without a new string in every round.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Finds strings that a loop only appends to and reads. Inside of the loop, such a string is
// no object but four values: its bytes, their number, the room there is, and the object that
// owns the bytes. An append writes behind the last byte, and the string is made where the
// loop ends or hands it to somebody else.
void buildStrings(ir::Function& function);

}  // namespace loonie::opt
