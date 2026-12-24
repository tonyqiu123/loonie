// Visits every expression, statement and function of a syntax tree. The tools use it
// to look for one kind of node without spelling out all the others.
#pragma once

#include "syntax/syntax.h"

namespace loonie {

class SyntaxVisitor {
 public:
  virtual ~SyntaxVisitor() = default;
  // Called for a node before its children.
  virtual void enter(const syntax::Expr&) {}
  virtual void enter(const syntax::Stmt&) {}
  virtual void enter(const syntax::Function&) {}
};

void walk(const syntax::Block& block, SyntaxVisitor& visitor);

}  // namespace loonie
