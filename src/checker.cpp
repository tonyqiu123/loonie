#include "checker.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace loonie {
namespace {

using Kind = Type::Kind;

struct BuiltinInfo {
  Builtin id;
  size_t arity;
};

const std::map<std::string, BuiltinInfo> kBuiltins = {
    {"print", {Builtin::Print, 1}}, {"len", {Builtin::Len, 1}},
    {"push", {Builtin::Push, 2}},   {"pop", {Builtin::Pop, 1}},
    {"str", {Builtin::Str, 1}},     {"int", {Builtin::Int, 1}},
    {"float", {Builtin::Float, 1}}, {"sqrt", {Builtin::Sqrt, 1}},
    {"clock", {Builtin::Clock, 0}},
};

size_t editDistance(const std::string& a, const std::string& b) {
  std::vector<size_t> row(b.size() + 1);
  for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    size_t diagonal = row[0];
    row[0] = i;
    for (size_t j = 1; j <= b.size(); ++j) {
      size_t substitute = diagonal + (a[i - 1] != b[j - 1]);
      diagonal = row[j];
      row[j] = std::min({substitute, row[j] + 1, row[j - 1] + 1});
    }
  }
  return row.back();
}

// "did you mean 'length'?" for the closest candidate, or "" if none is close.
// The set is sorted, so the answer does not depend on hash order.
std::string suggest(const std::string& name, const std::set<std::string>& candidates) {
  size_t best = name.size() / 3 + 2;
  std::string match;
  for (const std::string& candidate : candidates) {
    size_t distance = editDistance(name, candidate);
    if (distance < best && distance < name.size()) {
      best = distance;
      match = candidate;
    }
  }
  return match.empty() ? "" : std::format("did you mean '{}'?", match);
}

std::string conversionHelp(const Type* want, const Type* got) {
  if (want->is(Kind::Float) && got->is(Kind::Int)) return "use float(...) to convert an int";
  if (want->is(Kind::Int) && got->is(Kind::Float)) {
    return "use int(...) to convert a float, which drops the fraction";
  }
  if (want->is(Kind::String)) return "use str(...) to turn a value into a string";
  return "";
}

bool supports(BinaryOp op, const Type* type) {
  switch (op) {
    case BinaryOp::Add: return type->isNumber() || type->is(Kind::String);
    case BinaryOp::Mod: return type->is(Kind::Int);
    case BinaryOp::Eq:
    case BinaryOp::Ne: return !type->is(Kind::Array) && !type->is(Kind::Function);
    default: return type->isNumber();
  }
}

bool isComparison(BinaryOp op) { return op >= BinaryOp::Eq && op <= BinaryOp::Ge; }

}  // namespace

// --- Program level ---

void Checker::check(Block& program) {
  declareStructs(program);
  declareFunctions(program);
  statements(program);
}

void Checker::restore(Names names) {
  scopes_.assign(1, std::move(names.variables));
  structs_ = std::move(names.structs);
  returnTypes_.clear();
  loops_.clear();
}

// Struct names first and fields second, so structs can refer to each other.
void Checker::declareStructs(Block& program) {
  std::vector<std::pair<StructStmt*, Type*>> found;
  for (auto& stmt : program) {
    auto* decl = std::get_if<StructStmt>(&stmt->node);
    if (!decl) continue;
    if (kBuiltins.contains(decl->name) || decl->name == "string" || decl->name == "bool") {
      throw CompileError(stmt->loc, std::format("'{}' is a builtin name", decl->name));
    }
    if (structs_.contains(decl->name) && !repl_) {
      throw CompileError(stmt->loc, std::format("struct '{}' is already declared", decl->name));
    }
    Type* type = types_.newStruct(decl->name);
    structs_[decl->name] = type;
    scopes_.front().erase(decl->name);  // only matters in a REPL
    found.emplace_back(decl, type);
  }
  for (auto& [decl, type] : found) {
    for (const Param& field : decl->fields) {
      for (const FieldInfo& other : type->fields) {
        if (other.name == field.name) {
          throw CompileError(field.loc, std::format("field '{}' is already declared", field.name));
        }
      }
      if (type->fields.size() == 255) {
        throw CompileError(field.loc, "a struct can have at most 255 fields");
      }
      const Type* fieldType = resolve(field.type);
      if (fieldType->isRef()) type->refFields.push_back(static_cast<uint8_t>(type->fields.size()));
      type->fields.push_back({field.name, fieldType});
    }
  }
}

// Top-level functions are declared before any body is checked, so they can call
// each other in any order.
void Checker::declareFunctions(Block& program) {
  for (auto& stmt : program) {
    if (auto* fn = std::get_if<FnStmt>(&stmt->node)) {
      fn->symbol = declare(stmt->loc, fn->function->name, signature(*fn->function),
                           Symbol::Kind::Function);
    }
  }
}

// --- Names ---

Symbol* Checker::declare(Loc loc, const std::string& name, const Type* type, Symbol::Kind kind) {
  bool topLevel = scopes_.size() == 1;
  if (structs_.contains(name)) {
    throw CompileError(loc, std::format("'{}' is already the name of a struct", name));
  }
  if (scopes_.back().contains(name) && !(repl_ && topLevel)) {
    throw CompileError(loc, std::format("'{}' is already declared in this scope", name));
  }
  symbols_.push_back({.name = name,
                      .type = type,
                      .kind = kind,
                      .depth = static_cast<int>(returnTypes_.size()),
                      .topLevel = topLevel});
  return scopes_.back()[name] = &symbols_.back();
}

Symbol* Checker::lookup(const std::string& name) {
  for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
    if (auto found = scope->find(name); found != scope->end()) {
      Symbol* symbol = found->second;
      if (symbol->depth < static_cast<int>(returnTypes_.size())) symbol->captured = true;
      return symbol;
    }
  }
  return nullptr;
}

void Checker::undefined(Loc loc, const std::string& name) {
  if (structs_.contains(name)) {
    throw CompileError(loc, std::format("'{}' is a struct, not a value", name),
                       std::format("create one with {}(...)", name));
  }
  if (kBuiltins.contains(name)) {
    throw CompileError(loc, std::format("builtin '{}' can only be called", name));
  }
  std::set<std::string> known;
  for (const auto& [builtin, info] : kBuiltins) known.insert(builtin);
  for (const auto& [structName, type] : structs_) known.insert(structName);
  for (const Scope& scope : scopes_) {
    for (const auto& [variable, symbol] : scope) known.insert(variable);
  }
  throw CompileError(loc, std::format("undefined name '{}'", name), suggest(name, known));
}

// --- Types ---

const Type* Checker::resolve(const TypeSyntax& syntax) {
  switch (syntax.kind) {
    case TypeSyntax::Kind::Array: return types_.array(resolve(syntax.args[0]));
    case TypeSyntax::Kind::Function: {
      std::vector<const Type*> params;
      for (const TypeSyntax& param : syntax.args) params.push_back(resolve(param));
      return types_.function(std::move(params),
                             syntax.returns.empty() ? types_.voidType : resolve(syntax.returns[0]));
    }
    case TypeSyntax::Kind::Named: break;
  }
  for (const Type* type : {types_.intType, types_.floatType, types_.boolType, types_.stringType}) {
    if (type->name == syntax.name) return type;
  }
  if (auto found = structs_.find(syntax.name); found != structs_.end()) return found->second;
  std::set<std::string> known = {"int", "float", "bool", "string"};
  for (const auto& [name, type] : structs_) known.insert(name);
  throw CompileError(syntax.loc, std::format("unknown type '{}'", syntax.name),
                     suggest(syntax.name, known));
}

const Type* Checker::signature(const Function& fn) {
  std::vector<const Type*> params;
  for (const Param& param : fn.params) params.push_back(resolve(param.type));
  return types_.function(std::move(params),
                         fn.returnType ? resolve(*fn.returnType) : types_.voidType);
}

void Checker::functionBody(Function& fn, const Type* type) {
  returnTypes_.push_back(type->returnType);
  scopes_.emplace_back();
  auto outerLoops = std::exchange(loops_, {});  // break cannot leave a function
  for (size_t i = 0; i < fn.params.size(); ++i) {
    Param& param = fn.params[i];
    param.symbol = declare(param.loc, param.name, type->params[i], Symbol::Kind::Variable);
  }
  bool returns = statements(fn.body);
  if (!returns && !type->returnType->is(Kind::Void)) {
    throw CompileError(fn.loc, std::format("'{}' can reach its end without returning {}", fn.name,
                                           type->returnType->name));
  }
  loops_ = std::move(outerLoops);
  scopes_.pop_back();
  returnTypes_.pop_back();
}

// --- Statements ---

bool Checker::statements(Block& block) {
  bool returns = false;
  for (auto& stmt : block) {
    returns |= std::visit([&](auto& node) { return check(node, stmt->loc); }, stmt->node);
  }
  return returns;
}

bool Checker::block(Block& block) {
  scopes_.emplace_back();
  bool returns = statements(block);
  scopes_.pop_back();
  return returns;
}

bool Checker::check(LetStmt& n, Loc loc) {
  const Type* type;
  if (n.type) {
    type = resolve(*n.type);
    expect(*n.init, type, std::format("the value of '{}'", n.name));
  } else {
    type = infer(*n.init);
  }
  n.symbol = declare(loc, n.name, type, Symbol::Kind::Variable);
  return false;
}

bool Checker::check(AssignStmt& n, Loc loc) {
  const Type* type = infer(*n.target);
  std::string what = "the assigned value";
  if (auto* name = std::get_if<Name>(&n.target->node)) {
    if (name->symbol->kind == Symbol::Kind::Function) {
      throw CompileError(loc, std::format("cannot assign to function '{}'", name->name));
    }
    if (name->symbol->kind == Symbol::Kind::LoopVariable) {
      throw CompileError(loc, std::format("cannot assign to loop variable '{}'", name->name),
                         "copy it into a new variable, or use a while loop");
    }
    name->symbol->assigned = true;
    what = std::format("the value of '{}'", name->name);
  } else if (auto* index = std::get_if<Index>(&n.target->node)) {
    if (index->object->type->is(Kind::String)) {
      throw CompileError(n.target->loc, "strings cannot be changed in place");
    }
  }
  if (!n.compound) {
    expect(*n.value, type, what);
  } else if (auto* name = std::get_if<Name>(&n.target->node)) {
    // A variable can be read twice without harm, so x += e becomes x = x + e.
    auto [op, opLoc] = *n.compound;
    auto old = std::make_unique<Expr>(Expr{n.target->loc, Name{name->name}});
    n.value = std::make_unique<Expr>(Expr{opLoc, Binary{op, std::move(old), std::move(n.value)}});
    n.compound.reset();
    infer(*n.value);
  } else {
    binaryType(n.compound->op, type, infer(*n.value, type), n.compound->loc);
  }
  return false;
}

bool Checker::check(ExprStmt& n, Loc) {
  inferAllowVoid(*n.expr, nullptr);
  return false;
}

bool Checker::check(IfStmt& n, Loc) {
  expect(*n.condition, types_.boolType, "the condition");
  bool thenReturns = block(n.thenBlock);
  bool elseReturns = block(n.elseBlock);
  return thenReturns && elseReturns;
}

bool Checker::check(WhileStmt& n, Loc) {
  expect(*n.condition, types_.boolType, "the condition");
  bool hasBreak = loopBody(n.body);
  // Nothing comes after `while true` unless a break leaves it.
  const auto* literal = std::get_if<BoolLit>(&n.condition->node);
  return literal && literal->value && !hasBreak;
}

bool Checker::check(ForStmt& n, Loc loc) {
  expect(*n.from, types_.intType, "the start of the range");
  expect(*n.to, types_.intType, "the end of the range");
  scopes_.emplace_back();
  n.symbol = declare(loc, n.name, types_.intType, Symbol::Kind::LoopVariable);
  loopBody(n.body);
  scopes_.pop_back();
  return false;
}

bool Checker::check(ReturnStmt& n, Loc loc) {
  if (returnTypes_.empty()) throw CompileError(loc, "return outside of a function");
  const Type* want = returnTypes_.back();
  if (want->is(Kind::Void)) {
    if (n.value) {
      throw CompileError(n.value->loc, "this function does not return a value",
                         "add a return type, as in fn name() -> int");
    }
  } else if (!n.value) {
    throw CompileError(loc, std::format("this function must return {}", want->name));
  } else {
    expect(*n.value, want, "the return value");
  }
  return true;
}

bool Checker::check(BlockStmt& n, Loc) { return block(n.body); }

bool Checker::check(FnStmt& n, Loc loc) {
  // Top-level functions already have a symbol. A nested one is declared before
  // its body so it can call itself.
  if (!n.symbol) {
    n.symbol = declare(loc, n.function->name, signature(*n.function), Symbol::Kind::Function);
  }
  functionBody(*n.function, n.symbol->type);
  return false;
}

bool Checker::check(StructStmt&, Loc) { return false; }

// Returns whether a `break` in the body leaves this loop.
bool Checker::loopBody(Block& body) {
  loops_.push_back(false);
  block(body);
  bool hasBreak = loops_.back();
  loops_.pop_back();
  return hasBreak;
}

bool Checker::check(BreakStmt&, Loc loc) {
  if (loops_.empty()) throw CompileError(loc, "'break' outside of a loop");
  loops_.back() = true;
  return true;
}

bool Checker::check(ContinueStmt&, Loc loc) {
  if (loops_.empty()) throw CompileError(loc, "'continue' outside of a loop");
  return true;
}

// --- Expressions ---

const Type* Checker::inferAllowVoid(Expr& e, const Type* expected) {
  e.type = std::visit([&](auto& node) { return infer(node, e.loc, expected); }, e.node);
  return e.type;
}

const Type* Checker::infer(Expr& e, const Type* expected) {
  if (inferAllowVoid(e, expected)->is(Kind::Void)) {
    throw CompileError(e.loc, "this call does not return a value");
  }
  return e.type;
}

void Checker::expect(Expr& e, const Type* want, const std::string& what) {
  const Type* got = infer(e, want);
  if (got != want) {
    throw CompileError(e.loc, std::format("{} must be {}, but this is {}", what, want->name,
                                          got->name),
                       conversionHelp(want, got));
  }
}

const Type* Checker::infer(NilLit&, Loc loc, const Type* expected) {
  if (!expected) {
    throw CompileError(loc, "cannot tell which struct this nil stands for",
                       "write the type, as in let node: Node = nil;");
  }
  if (!expected->is(Kind::Struct)) {
    throw CompileError(loc, std::format("only structs can be nil, but {} is expected here",
                                        expected->name));
  }
  return expected;
}

const Type* Checker::infer(Name& n, Loc loc, const Type*) {
  n.symbol = lookup(n.name);
  if (!n.symbol) undefined(loc, n.name);
  return n.symbol->type;
}

const Type* Checker::infer(Unary& n, Loc loc, const Type*) {
  if (n.op == UnaryOp::Not) {
    expect(*n.operand, types_.boolType, "the operand of '!'");
    return types_.boolType;
  }
  const Type* type = infer(*n.operand);
  if (!type->isNumber()) {
    throw CompileError(loc, std::format("operator '-' does not work on {}", type->name));
  }
  return type;
}

const Type* Checker::infer(Binary& n, Loc loc, const Type*) {
  if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
    std::string what = std::format("each side of '{}'", spelling(n.op));
    expect(*n.left, types_.boolType, what);
    expect(*n.right, types_.boolType, what);
    return types_.boolType;
  }
  // In `nil == x` the right side has to be typed first.
  bool rightFirst = std::holds_alternative<NilLit>(n.left->node);
  Expr& first = rightFirst ? *n.right : *n.left;
  Expr& second = rightFirst ? *n.left : *n.right;
  infer(second, infer(first));
  return binaryType(n.op, n.left->type, n.right->type, loc);
}

// The type of `left op right`, or an error if the operator does not allow them.
const Type* Checker::binaryType(BinaryOp op, const Type* left, const Type* right, Loc loc) {
  if (left != right) {
    bool mixed = left->isNumber() && right->isNumber();
    throw CompileError(
        loc,
        std::format("operator '{}' cannot combine {} and {}", spelling(op), left->name, right->name),
        mixed ? "there are no implicit conversions: use float(...) or int(...)" : "");
  }
  if (!supports(op, left)) {
    throw CompileError(loc, std::format("operator '{}' does not work on {}", spelling(op),
                                        left->name));
  }
  return isComparison(op) ? types_.boolType : left;
}

const Type* Checker::infer(Index& n, Loc, const Type*) {
  const Type* object = infer(*n.object);
  if (!object->is(Kind::Array) && !object->is(Kind::String)) {
    throw CompileError(n.object->loc, std::format("cannot index into {}", object->name));
  }
  expect(*n.index, types_.intType, "the index");
  return object->is(Kind::Array) ? object->element : types_.stringType;
}

const Type* Checker::infer(Field& n, Loc loc, const Type*) {
  const Type* object = infer(*n.object);
  if (!object->is(Kind::Struct)) {
    throw CompileError(loc, std::format("{} has no fields", object->name));
  }
  std::set<std::string> known;
  for (size_t i = 0; i < object->fields.size(); ++i) {
    if (object->fields[i].name == n.name) {
      n.slot = static_cast<int>(i);
      return object->fields[i].type;
    }
    known.insert(object->fields[i].name);
  }
  throw CompileError(loc, std::format("struct '{}' has no field '{}'", object->name, n.name),
                     suggest(n.name, known));
}

const Type* Checker::infer(ArrayLit& n, Loc loc, const Type* expected) {
  const Type* element = expected && expected->is(Kind::Array) ? expected->element : nullptr;
  if (!element) {
    if (n.items.empty()) {
      throw CompileError(loc, "cannot tell the element type of this empty array",
                         "write the type, as in let items: [int] = [];");
    }
    element = infer(*n.items[0]);
  }
  for (auto& item : n.items) {
    // The first item may already have been typed, just above.
    if (!item->type) expect(*item, element, "every array item");
  }
  return types_.array(element);
}

const Type* Checker::infer(ArrayFill& n, Loc, const Type* expected) {
  const Type* hint = expected && expected->is(Kind::Array) ? expected->element : nullptr;
  const Type* element = infer(*n.value, hint);
  expect(*n.count, types_.intType, "the array length");
  return types_.array(element);
}

const Type* Checker::infer(Lambda& n, Loc, const Type*) {
  const Type* type = signature(*n.function);
  functionBody(*n.function, type);
  return type;
}

const Type* Checker::infer(Call& n, Loc loc, const Type*) {
  auto* name = std::get_if<Name>(&n.callee->node);
  if (name && !lookup(name->name)) {
    if (auto found = structs_.find(name->name); found != structs_.end()) {
      n.target = Call::Target::Struct;
      std::vector<const Type*> fields;
      for (const FieldInfo& field : found->second->fields) fields.push_back(field.type);
      arguments(n, loc, name->name, fields);
      return found->second;
    }
    if (kBuiltins.contains(name->name)) return builtinCall(n, loc, name->name);
  }
  const Type* callee = infer(*n.callee);
  if (!callee->is(Kind::Function)) {
    throw CompileError(loc, std::format("only functions can be called, and this is {}",
                                        callee->name));
  }
  if (name && name->symbol->isTopLevelFunction()) n.target = Call::Target::TopLevelFunction;
  arguments(n, loc, name ? name->name : "this function", callee->params);
  return callee->returnType;
}

void Checker::arguments(Call& call, Loc loc, const std::string& name,
                        const std::vector<const Type*>& params) {
  if (call.args.size() != params.size()) {
    throw CompileError(loc, std::format("'{}' takes {} argument{}, but got {}", name, params.size(),
                                        params.size() == 1 ? "" : "s", call.args.size()));
  }
  for (size_t i = 0; i < params.size(); ++i) {
    expect(*call.args[i], params[i], std::format("argument {} of '{}'", i + 1, name));
  }
}

const Type* Checker::builtinCall(Call& call, Loc loc, const std::string& name) {
  const BuiltinInfo& info = kBuiltins.at(name);
  call.target = Call::Target::Builtin;
  call.builtin = info.id;
  bool countMatches = info.id == Builtin::Print ? !call.args.empty()
                                                : call.args.size() == info.arity;
  if (!countMatches) {
    throw CompileError(loc, std::format("'{}' takes {}{} argument{}, but got {}", name,
                                        info.id == Builtin::Print ? "at least " : "", info.arity,
                                        info.arity == 1 ? "" : "s", call.args.size()));
  }
  auto firstArray = [&] {
    const Type* type = infer(*call.args[0]);
    if (!type->is(Kind::Array)) {
      throw CompileError(call.args[0]->loc,
                         std::format("'{}' needs an array, but this is {}", name, type->name));
    }
    return type;
  };
  std::string what = std::format("the argument of '{}'", name);
  switch (info.id) {
    case Builtin::Print:
      for (auto& arg : call.args) infer(*arg);
      return types_.voidType;
    case Builtin::Len: {
      const Type* type = infer(*call.args[0]);
      if (!type->is(Kind::Array) && !type->is(Kind::String)) {
        throw CompileError(call.args[0]->loc,
                           std::format("'len' needs an array or a string, but this is {}",
                                       type->name));
      }
      return types_.intType;
    }
    case Builtin::Push:
      expect(*call.args[1], firstArray()->element, "the pushed value");
      return types_.voidType;
    case Builtin::Pop: return firstArray()->element;
    case Builtin::Str:
      infer(*call.args[0]);
      return types_.stringType;
    case Builtin::Int:
      expect(*call.args[0], types_.floatType, what);
      return types_.intType;
    case Builtin::Float:
      expect(*call.args[0], types_.intType, what);
      return types_.floatType;
    case Builtin::Sqrt:
      expect(*call.args[0], types_.floatType, what);
      return types_.floatType;
    case Builtin::Clock: return types_.floatType;
  }
  return types_.voidType;
}

}  // namespace loonie
