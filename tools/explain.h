// Describes what every stage of the compiler makes of one program, as JSON. The
// stage explorer in the playground draws it.
//
//   { diagnostics: [ {code, at, message, help, labels: [ {at, text} ]} ],
//     stages: [ {id, title, unit, alternatives, versions: [ {title, note, count, ...} ],
//                idle: [pass] } ],
//     refused: "'assert' is not supported by the native backend yet" }
//
// A stage has one version for each pass that changes it, so the explorer can step
// through them. `idle` names the passes that found nothing to do. With `alternatives`
// the versions are to choose from instead, like the assembly for two processors. A
// version holds one of these:
//
//   tokens     [ {at, kind, text} ]
//   tree       [ {at, depth, text, type} ]
//   functions  [ {name, note, registers, references, rows: [ROW]} ]
//
// A ROW is an instruction, or the start of a basic block or label:
//
//   {at, label, result, text, operands, note, reads, writes, live}
//   {block, note}
//
// `at` is [line, column, length]. In `functions` everything may be missing but `name`,
// and `text` or `block`. When the program has an error, the stages it did not reach
// have no versions. The last two have none either when the native back end cannot compile
// a program yet that is right and runs in the virtual machine. Then `refused` says why, and
// otherwise it is empty.
#pragma once

#include "json.h"
#include "source.h"

namespace loonie {

Json explain(const Source& source);

}  // namespace loonie
