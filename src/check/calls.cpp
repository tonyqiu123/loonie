#include <format>

#include "check/builtins.h"
#include "check/checker.h"
#include "library.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

}  // namespace

std::string countMessage(std::string_view name, size_t want, bool orMore, size_t got) {
  return std::format("'{}' takes {}{}, but got {}", name, orMore ? "at least " : "",
                     count(want, "argument"), got);
}

ExprPtr Checker::infer(const syntax::Call& n, const syntax::Expr& e, const Type* expected) {
  if (std::optional<Callee> callee = calleeOf(*n.callee, expected)) {
    return callOf(*callee, *n.callee, n.args, e, expected);
  }
  const auto* name = std::get_if<syntax::Name>(&n.callee->node);
  Symbol* known = name ? lookup(*name) : nullptr;
  if (known && known->kind == Symbol::Kind::Library) {
    recordUse(n.callee->loc, known->loc);
    return libraryCall(*known, n, e);
  }
  if (name && name->module.empty() && !known) {
    if (const BuiltinInfo* builtin = builtinNamed(name->name)) {
      if (!name->typeArgs.empty()) infer(*n.callee);  // reports that there cannot be any
      return builtinCall(n, e, builtin->id);
    }
  }

  ExprPtr callee;
  if (const auto* field = std::get_if<syntax::Field>(&n.callee->node)) {
    ExprPtr object = infer(*field->object);
    if (int method = methodOf(object->type, field->name.text); method >= 0) {
      Loc declared = declarations_[method].loc;
      recordUse(field->name.loc, declared);
      if (!mayUse(field->name, declared, object->type->name)) {
        for (const auto& arg : n.args) infer(*arg, types_.errorType);
        return placeholder(e, types_.errorType);
      }
      return callOf({method}, *n.callee, n.args, e, expected, std::move(object));
    }
    callee = fieldOf(std::move(object), *field, *n.callee, true);
  } else {
    callee = infer(*n.callee);
  }
  const Type* type = callee->type;
  if (!type->is(Kind::Function)) {
    if (!type->hasError) {
      error({Code::NotCallable, e.loc,
             std::format("only functions can be called, and this is {}", type->name)});
    }
    // Look for errors in the arguments all the same.
    for (const auto& arg : n.args) infer(*arg, types_.errorType);
    return placeholder(e, types_.errorType);
  }
  auto args = arguments(n, e.loc, name ? name->name : "this function", type->params);
  const auto* symbol = std::get_if<Name>(&callee->node);
  auto target = symbol && symbol->symbol->isTopLevelFunction() ? Call::Target::TopLevelFunction
                                                               : Call::Target::Value;
  return makeExpr(e, type->returnType, Call{target, std::move(callee), std::move(args)});
}

std::vector<ExprPtr> Checker::arguments(const syntax::Call& call, Loc loc, const std::string& name,
                                        const std::vector<const Type*>& params) {
  if (call.args.size() != params.size()) {
    error({Code::WrongArgumentCount, loc,
           countMessage(name, params.size(), false, call.args.size())});
  }
  std::vector<ExprPtr> args;
  for (size_t i = 0; i < call.args.size(); ++i) {
    const Type* want = i < params.size() ? params[i] : types_.errorType;
    args.push_back(expect(*call.args[i], want, std::format("argument {} of '{}'", i + 1, name)));
  }
  return args;
}

ExprPtr Checker::builtinCall(const syntax::Call& call, const syntax::Expr& e, Builtin builtin) {
  std::string_view name = spelling(builtin);
  const BuiltinInfo& info = *builtinNamed(name);
  bool orMore = builtin == Builtin::Print;
  if (orMore ? call.args.size() < info.arity : call.args.size() != info.arity) {
    return fail(e, {Code::WrongArgumentCount, e.loc,
                    countMessage(name, info.arity, orMore, call.args.size())});
  }
  if (builtin == Builtin::Len) return lengthOf(infer(*call.args[0]), e);
  Call result{Call::Target::Builtin, nullptr, {}, builtin};
  const Type* type = builtinResult(builtin, call, result.args);
  if (builtin == Builtin::Int) return toInt(e, std::move(result.args[0]));
  return makeExpr(e, type, std::move(result));
}

ExprPtr Checker::libraryCall(const Symbol& symbol, const syntax::Call& call,
                             const syntax::Expr& e) {
  if (symbol.name == "assert" && explainsFailure(call)) return assertion(call, e);
  std::vector<ExprPtr> args = arguments(call, e.loc, symbol.name, symbol.type->params);
  Call result{Call::Target::Library, nullptr, std::move(args)};
  result.library = symbol.library;
  if (libraryFunctions()[symbol.library].neverReturns) reachable_ = false;
  return makeExpr(e, symbol.type->returnType, std::move(result));
}

// Checks the arguments, whose number is right, and returns the type of the result.
const Type* Checker::builtinResult(Builtin builtin, const syntax::Call& call,
                                   std::vector<ExprPtr>& args) {
  auto take = [&](const Type* want) {
    args.push_back(expect(*call.args[args.size()], want,
                          std::format("the argument of '{}'", spelling(builtin))));
  };
  // The first argument of push and pop. Returns the type of its items.
  auto takeArray = [&] {
    args.push_back(infer(*call.args[0]));
    const Type* type = args[0]->type;
    if (type->is(Kind::Array)) return type->element;
    if (!type->hasError) {
      error({Code::WrongType, call.args[0]->loc,
             std::format("'{}' needs an array, but this is {}", spelling(builtin), type->name)});
    }
    return types_.errorType;
  };
  switch (builtin) {
    case Builtin::Print:
      for (const auto& arg : call.args) args.push_back(infer(*arg));
      if (args.empty()) args.push_back(makeExpr(*call.callee, types_.stringType, StringLit{""}));
      return types_.voidType;
    case Builtin::Push: {
      const Type* element = takeArray();
      args.push_back(expect(*call.args[1], element, "the pushed value"));
      return types_.voidType;
    }
    case Builtin::Pop: return takeArray();
    case Builtin::Str: args.push_back(infer(*call.args[0])); return types_.stringType;
    case Builtin::Int: args.push_back(infer(*call.args[0])); return types_.intType;
    case Builtin::Float: take(types_.intType); return types_.floatType;
    case Builtin::Char: take(types_.intType); return types_.charType;
    case Builtin::Sqrt: take(types_.floatType); return types_.floatType;
    case Builtin::Clock: return types_.floatType;
    case Builtin::Len: break;    // see lengthOf
    case Builtin::Slice: break;  // has a syntax of its own
  }
  return types_.errorType;
}

// int(value). A char is stored as its number already, and so is a variant of an enum
// without values inside, so only the type changes.
ExprPtr Checker::toInt(const syntax::Expr& e, ExprPtr value) {
  const Type* type = value->type;
  if (type->is(Kind::Char) || isPlainEnum(type)) {
    if (auto* variant = std::get_if<EnumLit>(&value->node)) value->node = IntLit{variant->variant};
    value->type = types_.intType;
    return value;
  }
  if (!type->is(Kind::Float) && !type->hasError) {
    error({Code::WrongType, value->loc,
           std::format("'int' converts a float, a char or an enum without values, but this is {}",
                       type->name)});
  }
  return makeExpr(e, types_.intType, builtinCallOf(Builtin::Int, std::move(value)));
}

}  // namespace loonie
