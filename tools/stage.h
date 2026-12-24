// One stage of the compiler in the output of explain(). See explain.h for the format.
#pragma once

#include <string>
#include <string_view>

#include "json.h"
#include "source.h"

namespace loonie {

Json place(Loc loc);

// Whether `loc` is in the text that is explained. Code that the compiler made up is nowhere,
// and the prelude is file 0 of every program.
bool isInProgram(Loc loc);
bool isInPrelude(Loc loc);

std::string plural(size_t count, std::string_view noun);

// The functions of one version. Those of the prelude come last: nobody wrote them here, but
// the program calls them.
class FunctionList {
 public:
  // `function` has "name", "note" and "rows".
  void add(Json::Object function, bool isPrelude);
  Json::Array take() &&;

 private:
  Json::Array program_, prelude_;
};

class Stage {
 public:
  // Does each version come from the one before it, or are they to choose from?
  enum class Versions { Steps, Alternatives };

  Stage(std::string id, std::string title, std::string unit, Versions kind = Versions::Steps)
      : id_(std::move(id)), title_(std::move(title)), unit_(std::move(unit)), kind_(kind) {}

  // `count` is in the unit of the stage. `field` is "tokens", "tree" or "functions".
  void add(std::string title, std::string note, std::string field, Json content, size_t count);

  // A pass that left the program as it was. It gets no version of its own.
  void addIdle(std::string pass) { idle_.emplace_back(std::move(pass)); }

  Json take() &&;

 private:
  std::string id_, title_, unit_;
  Versions kind_;
  Json::Array versions_, idle_;
};

}  // namespace loonie
