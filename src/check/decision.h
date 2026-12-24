// From patterns to tests. A match becomes a decision tree that looks at every part of
// the value at most once. Building the tree also shows which values no arm covers and
// which arms never run.
//
// The method is the one from "Compiling Pattern Matching to Good Decision Trees"
// (Maranget, 2008): the arms are the rows of a table, the values to look at are its
// columns, and each test splits the table into smaller ones.
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "tree.h"

namespace loonie {

using Literal = std::variant<IntLit, BoolLit, StringLit>;

// A pattern after its names and types have been checked.
struct Pattern {
  enum class Kind { Any, Literal, Variant, OneOf };
  Kind kind = Kind::Any;
  Loc loc;
  Symbol* variable = nullptr;  // Any: the variable that takes the value, if there is one
  Literal literal = IntLit{0};
  int variant = 0;             // Variant: its number, or 0 for a struct
  std::vector<Pattern> parts;  // Variant: one per value inside. OneOf: the alternatives
  bool hasError = false;
};

struct Decision;
using DecisionPtr = std::unique_ptr<Decision>;

// The arm that runs, after `bindings` gives its variables their values. If its guard
// says no, the decision goes on with `next`.
struct ChooseArm {
  size_t arm;
  std::vector<std::pair<Symbol*, Symbol*>> bindings;  // (variable, value)
  DecisionPtr next;                                   // null without a guard

  // Whether both do the same, with no question left.
  bool isSame(const ChooseArm& other) const {
    return arm == other.arm && bindings == other.bindings && !next && !other.next;
  }
};
// Looks at the variant of an enum. The symbols in `values` hold what is inside.
struct SwitchVariant {
  struct Case { std::vector<int> variants; std::vector<Symbol*> values; DecisionPtr next; };
  Symbol* subject;
  std::vector<Case> cases;
  DecisionPtr otherwise;  // null if the cases are all there are
};
struct CompareLiteral {
  Symbol* subject;
  std::vector<Literal> literals;  // any of these
  DecisionPtr then, otherwise;
};
// Takes the fields out of a struct. There is nothing to decide.
struct OpenStruct { Symbol* subject; std::vector<Symbol*> values; DecisionPtr next; };
// No arm covers the value.
struct NoArm {};

struct Decision {
  std::variant<NoArm, ChooseArm, SwitchVariant, CompareLiteral, OpenStruct> node;
};

class DecisionBuilder {
 public:
  using NewSymbol = std::function<Symbol*(const std::string& name, const Type* type)>;

  explicit DecisionBuilder(NewSymbol newSymbol) : newSymbol_(std::move(newSymbol)) {}

  // Adds the next arm. `pattern` has to outlive the builder.
  void addArm(const Pattern& pattern, bool hasGuard);
  DecisionPtr build(Symbol* subject);

  // Examples of values that no arm covers, such as "Some(Circle(_))".
  const std::vector<std::string>& uncovered() const { return uncovered_; }
  // The patterns that never decide anything, because the ones above cover them.
  std::vector<const Pattern*> unreachable() const;
  // How often the tree chooses this arm.
  int timesChosen(size_t arm) const { return timesChosen_[arm]; }
  // How often the tree reads the value of this symbol.
  int uses(const Symbol* symbol) const;
  bool isTooLarge() const { return size_ > kMostDecisions; }

 private:
  // Different arms with the same tail can multiply. Nobody writes such a match by hand.
  static constexpr int kMostDecisions = 10'000;
  static constexpr size_t kMostExamples = 3;

  struct Row {
    std::vector<const Pattern*> columns;
    size_t arm;
    const Pattern* source;  // the arm's pattern, or one alternative of it
    std::vector<std::pair<Symbol*, Symbol*>> bindings;
  };
  using Rows = std::vector<Row>;
  using Columns = std::vector<Symbol*>;
  // What is known about a value on the way to the current point.
  struct Fact { std::string name; std::vector<Symbol*> values; };

  DecisionPtr decide(const Columns& columns, Rows rows);
  DecisionPtr choose(const Columns& columns, Rows rows);
  DecisionPtr switchVariant(const Columns& columns, Rows rows, size_t column);
  DecisionPtr compareLiteral(const Columns& columns, Rows rows, size_t column);
  DecisionPtr openStruct(const Columns& columns, Rows rows, size_t column);
  Columns valuesOf(const std::vector<const Type*>& types, const Rows& rows, size_t column);
  void join(std::vector<SwitchVariant::Case>& cases, const Decision* otherwise);
  void forget(const ChooseArm& choice);
  Rows splitAlternatives(Rows rows, size_t column) const;
  std::string example(const Symbol* symbol) const;

  NewSymbol newSymbol_;
  Rows rows_;
  std::vector<bool> hasGuard_;
  std::vector<int> timesChosen_;
  std::vector<const Pattern*> reached_;
  std::map<const Symbol*, int> uses_;
  std::map<const Symbol*, Fact> facts_;
  std::vector<std::string> uncovered_;
  const Symbol* subject_ = nullptr;
  int size_ = 0;
};

}  // namespace loonie
