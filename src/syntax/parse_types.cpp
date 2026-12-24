// Functions and types.
#include <algorithm>
#include <iterator>

#include "syntax/parser_impl.h"

namespace loonie::syntax {

// Parses `name: type, ...` up to and including `close`.
std::vector<Param> Parser::parameters(Tok close, bool typesOptional) {
  std::vector<Param> params;
  while (!at(close)) {
    Param param{identifier("here"), std::nullopt};
    if (param.name.text == "self" && !at(Tok::Colon)) {
      fail({Code::UnexpectedToken, param.name.loc, "'self' does not belong here",
            "it can only be the first parameter of a function in an impl"});
    }
    if (!typesOptional || at(Tok::Colon)) {
      expect(Tok::Colon, std::format("and a type after '{}'", param.name.text));
      param.type = type();
    }
    params.push_back(std::move(param));
    if (!accept(Tok::Comma)) break;
  }
  expect(close, "after the list");
  return params;
}

std::unique_ptr<Function> Parser::function(Ident name, FunctionKind kind) {
  bool isLambda = kind == FunctionKind::Lambda;
  auto fn = std::make_unique<Function>();
  fn->name = std::move(name);
  fn->isExtern = kind == FunctionKind::Extern;
  if (!isLambda && !fn->isExtern) fn->typeParams = typeParameters();
  expect(Tok::LeftParen, "to start the parameters");
  bool canHaveSelf = kind == FunctionKind::InImpl || kind == FunctionKind::InInterface;
  if (canHaveSelf && at(Tok::Identifier) && peek().text == "self") {
    fn->hasSelf = true;
    fn->params.push_back({identifier("here"), std::nullopt});
    if (!accept(Tok::Comma) && !at(Tok::RightParen)) expect(Tok::RightParen, "after 'self'");
  }
  std::ranges::move(parameters(Tok::RightParen, isLambda), std::back_inserter(fn->params));
  if (accept(Tok::Arrow)) fn->returnType = type();
  if (isLambda && accept(Tok::FatArrow)) {
    fn->result = expression();
  } else if (kind == FunctionKind::InInterface || fn->isExtern) {
    expect(Tok::Semicolon, "after the function, which has no body here");
  } else {
    fn->body = block();
  }
  return fn;
}

// --- Type parameters and arguments ---

std::vector<TypeParam> Parser::typeParameters() {
  std::vector<TypeParam> params;
  if (!accept(Tok::Less)) return params;
  do {
    auto [loc, name] = identifier("for the type parameter");
    TypeParam param{loc, std::move(name), {}};
    if (accept(Tok::Colon)) {
      do {
        param.bounds.push_back(path("for the interface"));
      } while (accept(Tok::Plus));
    }
    params.push_back(std::move(param));
  } while (accept(Tok::Comma));
  closeAngle();
  return params;
}

// After a name: is `<` the start of type arguments, as in f<int>(x), or a comparison?
// They are type arguments if a list of types and a '>' follow, and after that something
// that no comparison can go on with. This gives up f(a < b, c > (d)) as a comparison.
bool Parser::atTypeArguments() const {
  if (!at(Tok::Less)) return false;
  int angles = 0;
  int parens = 0;
  for (size_t i = pos_;; ++i) {
    switch (tokens_[i].kind) {
      case Tok::Less: ++angles; break;
      case Tok::Greater:
      case Tok::ShiftRight:
      case Tok::ShiftRightZero:
        angles -= static_cast<int>(tokens_[i].text.size());
        if (angles > 0) break;
        switch (tokens_[i + 1].kind) {
          case Tok::LeftParen:
          case Tok::RightParen:
          case Tok::RightBracket:
          case Tok::RightBrace:
          case Tok::Comma:
          case Tok::Semicolon:
          case Tok::Dot: return angles == 0 && parens == 0;
          default: return false;
        }
      case Tok::LeftParen: ++parens; break;
      case Tok::RightParen:
        if (--parens < 0) return false;
        break;
      case Tok::Identifier:
      case Tok::Comma:
      case Tok::LeftBracket:
      case Tok::RightBracket:
      case Tok::Fn:
      case Tok::Question:
      case Tok::Arrow: break;
      default: return false;
    }
  }
}

std::vector<Type> Parser::typeArguments() {
  std::vector<Type> args;
  if (!accept(Tok::Less)) return args;
  do {
    args.push_back(type());
  } while (accept(Tok::Comma));
  closeAngle();
  return args;
}

// Takes one '>'. In Stack<Stack<int>> the lexer has read a '>>', which is split here.
void Parser::closeAngle() {
  Token first = peek();
  if (first.text.starts_with('>') && first.text.size() > 1) {
    Token& rest = tokens_[pos_];
    rest.text.remove_prefix(1);
    rest.kind = symbolNamed(rest.text);
    ++rest.loc.column;
    --rest.loc.length;
    first = {Tok::Greater, first.text.substr(0, 1), first.loc};
    first.loc.length = 1;
    tokens_.insert(tokens_.begin() + static_cast<std::ptrdiff_t>(pos_), first);
  }
  expect(Tok::Greater, "after the types");
}

// --- Types ---

// `T?` is short for Option<T>.
Type Parser::type() {
  Nesting nesting(*this);
  Type result = plainType();
  while (at(Tok::Question)) {
    nesting.deeper();
    Type option{.loc = advance().loc, .name = "Option"};
    option.args.push_back(std::move(result));
    result = std::move(option);
  }
  return result;
}

Type Parser::plainType() {
  Loc loc = peek().loc;
  if (accept(Tok::LeftParen)) {
    Type tuple{.loc = loc, .kind = Type::Kind::Tuple};
    do {
      tuple.args.push_back(type());
    } while (accept(Tok::Comma) && !(at(Tok::RightParen) && tuple.args.size() > 1));
    expect(Tok::RightParen, "after the type");
    return tuple.args.size() == 1 ? std::move(tuple.args[0]) : tuple;
  }
  if (accept(Tok::LeftBracket)) {
    Type array{.loc = loc, .kind = Type::Kind::Array};
    array.args.push_back(type());
    expect(Tok::RightBracket, "after the element type");
    return array;
  }
  if (accept(Tok::Fn)) {
    Type fn{.loc = loc, .kind = Type::Kind::Function};
    expect(Tok::LeftParen, "in the function type");
    while (!at(Tok::RightParen)) {
      fn.args.push_back(type());
      if (!accept(Tok::Comma)) break;
    }
    expect(Tok::RightParen, "after the parameter types");
    if (accept(Tok::Arrow)) fn.returns.push_back(type());
    return fn;
  }
  if (!at(Tok::Identifier)) {
    fail({Code::ExpectedType, loc, std::format("expected a type, found {}", found())});
  }
  auto [nameLoc, module, name, moduleLoc] = path("for the type");
  Type named{.loc = nameLoc, .name = std::move(name), .module = std::move(module)};
  named.moduleLoc = moduleLoc;
  named.args = typeArguments();
  return named;
}

}  // namespace loonie::syntax
