// assert, which can say more than that a condition was false. `assert(a == b, text)` becomes
//
//   let left = a;
//   let right = b;
//   if !(left == right) { panic(_compared("assertion failed: " + text, left, right)); }
//
// so the text is put together only for an assertion that fails.
#include <format>
#include <utility>

#include "check/checker.h"
#include "library.h"

namespace loonie {
namespace {

const syntax::Binary* comparison(const syntax::Expr& e) {
  const auto* binary = std::get_if<syntax::Binary>(&e.node);
  return binary && isComparison(binary->op) ? binary : nullptr;
}

}  // namespace

// The others are a plain call of the library.
bool Checker::explainsFailure(const syntax::Call& call) {
  return call.args.size() > 1 || (call.args.size() == 1 && comparison(*call.args[0]));
}

ExprPtr Checker::assertion(const syntax::Call& call, const syntax::Expr& e) {
  if (call.args.size() > 2) {
    return fail(e, {Code::WrongArgumentCount, e.loc,
                    std::format("'assert' takes a condition and a message, but got {}",
                                count(call.args.size(), "argument"))});
  }
  const syntax::Expr& condition = *call.args[0];
  auto statement = [&](StmtNode node) {
    return std::make_unique<Stmt>(Stmt{e.loc, e.range, std::move(node)});
  };
  BlockExpr result;
  // Puts the value into a variable, and returns a way to read it.
  auto keep = [&](const char* name, ExprPtr value) {
    const Type* type = value->type;
    Symbol* symbol = newSymbol(name, type, Symbol::Kind::Variable, e.loc);
    result.stmts.push_back(statement(LetStmt{std::move(value), symbol}));
    return [symbol, type, &e] { return makeExpr(e, type, Name{symbol}); };
  };

  ExprPtr holds;
  std::vector<ExprPtr> compared;
  if (const syntax::Binary* binary = comparison(condition)) {
    ExprPtr left = infer(*binary->left);
    ExprPtr right = infer(*binary->right, left->type);
    bool isWrong = left->type != right->type || left->type->hasError;
    auto readLeft = keep("left", std::move(left));
    auto readRight = keep("right", std::move(right));
    holds = combine(binary->op, readLeft(), readRight(), condition);
    if (isWrong) return placeholder(e, types_.voidType);
    compared.push_back(readLeft());
    compared.push_back(readRight());
  } else {
    holds = expect(condition, types_.boolType, "argument 1 of 'assert'");
  }

  ExprPtr text = makeExpr(e, types_.stringType, StringLit{"assertion failed"});
  if (call.args.size() > 1) {
    text = makeExpr(e, types_.stringType, StringLit{"assertion failed: "});
    ExprPtr message = expect(*call.args[1], types_.stringType, "argument 2 of 'assert'");
    text = makeExpr(e, types_.stringType,
                    Binary{BinaryOp::Add, std::move(text), std::move(message)});
  }
  if (!compared.empty()) {
    Symbol* function = functionCopy(compared_, {compared[0]->type}, e.loc);
    compared.insert(compared.begin(), std::move(text));
    text = makeExpr(e, types_.stringType,
                    Call{Call::Target::TopLevelFunction,
                         makeExpr(e, function->type, Name{function}), std::move(compared)});
  }

  Call panic{Call::Target::Library, nullptr, {}};
  panic.args.push_back(std::move(text));
  panic.library = libraryNumber("panic");
  IfStmt check{makeExpr(e, types_.boolType, Unary{UnaryOp::Not, std::move(holds)}), {}, {}};
  check.thenBlock.push_back(
      statement(ExprStmt{makeExpr(e, types_.voidType, std::move(panic))}));
  result.stmts.push_back(statement(std::move(check)));
  return makeExpr(e, types_.voidType, std::move(result));
}

}  // namespace loonie
