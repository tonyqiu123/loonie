// Turns a decision tree into statements: MatchStmt, IfStmt and variables.
#pragma once

#include <functional>
#include <unordered_map>
#include <vector>

#include "check/decision.h"
#include "tree.h"

namespace loonie {

class MatchLowering {
 public:
  struct Arm {
    ExprPtr guard;
    Block body;
    bool isDeclared = false;  // its variables exist before the match, as in let ... else
  };
  // Checks the guard of an arm another time, for a tree that asks for it twice.
  using CopyGuard = std::function<ExprPtr(size_t arm)>;

  MatchLowering(const TypeTable& types, const DecisionBuilder& builder,
                DecisionBuilder::NewSymbol newSymbol, CopyGuard copyGuard, std::vector<Arm> arms)
      : types_(types),
        builder_(builder),
        newSymbol_(std::move(newSymbol)),
        copyGuard_(std::move(copyGuard)),
        arms_(std::move(arms)) {}

  // `whole` is the symbol that stands for the subject in the tree.
  Block run(Decision& decision, ExprPtr subject, Symbol* whole);

 private:
  void findAliases(const Decision& decision);
  Symbol* placeOf(Symbol* value) const;
  bool isShared(size_t arm) const { return builder_.timesChosen(arm) > 1; }

  void lower(Block& out, Decision& decision);
  void lower(Block&, NoArm&) {}
  void lower(Block& out, ChooseArm& choice);
  void lower(Block& out, SwitchVariant& decision);
  void lower(Block& out, CompareLiteral& decision);
  void lower(Block& out, OpenStruct& decision);
  Block lower(Decision& decision);

  ExprPtr read(Symbol* symbol);
  ExprPtr expr(const Type* type, ExprNode node) const;
  void add(Block& out, StmtNode node) const;
  void assign(Block& out, Symbol* symbol, ExprPtr value) const;

  const TypeTable& types_;
  const DecisionBuilder& builder_;
  DecisionBuilder::NewSymbol newSymbol_;
  CopyGuard copyGuard_;
  std::vector<Arm> arms_;
  // Values that only one variable wants. They go into that variable at once.
  std::unordered_map<const Symbol*, Symbol*> aliases_;
  Symbol* chosen_ = nullptr;  // the number of the shared arm that runs
  Block shared_;              // the declarations for shared arms
  Symbol* whole_ = nullptr;
  ExprPtr subject_;  // until its only reader has taken it
  Loc loc_;
  Range range_;
};

}  // namespace loonie
