#include "stage.h"

#include <format>
#include <iterator>

namespace loonie {

Json place(Loc loc) { return Json::Array{loc.line, loc.column, loc.length}; }

bool isInProgram(Loc loc) { return loc.line > 0 && loc.file > 0; }

bool isInPrelude(Loc loc) { return loc.line > 0 && loc.file == 0; }

void FunctionList::add(Json::Object function, bool isPrelude) {
  if (isPrelude) function.push_back({"prelude", true});
  (isPrelude ? prelude_ : program_).push_back(std::move(function));
}

Json::Array FunctionList::take() && {
  program_.insert(program_.end(), std::make_move_iterator(prelude_.begin()),
                  std::make_move_iterator(prelude_.end()));
  return std::move(program_);
}

std::string plural(size_t count, std::string_view noun) {
  return std::format("{} {}{}", count, noun, count == 1 ? "" : "s");
}

void Stage::add(std::string title, std::string note, std::string field, Json content,
                size_t count) {
  versions_.push_back(Json::Object{{"title", std::move(title)},
                                   {"note", std::move(note)},
                                   {"count", count},
                                   {std::move(field), std::move(content)}});
}

Json Stage::take() && {
  return Json::Object{{"id", std::move(id_)},
                      {"title", std::move(title_)},
                      {"unit", std::move(unit_)},
                      {"alternatives", kind_ == Versions::Alternatives},
                      {"versions", std::move(versions_)},
                      {"idle", std::move(idle_)}};
}

}  // namespace loonie
