// Functions, structs, enums, impls and interfaces.
#include "syntax/parser_impl.h"

namespace loonie::syntax {

StmtPtr Parser::functionStatement() {
  Position start = begin();
  advance();
  Ident name = identifier("after 'fn'");
  Loc loc = name.loc;
  return makeStmt(start, loc, FnStmt{function(std::move(name), FunctionKind::Plain)});
}

// extern fn sin(x: float) -> float;
StmtPtr Parser::externStatement() {
  Position start = begin();
  advance();
  expect(Tok::Fn, "after 'extern'");
  Ident name = identifier("after 'fn'");
  Loc loc = name.loc;
  return makeStmt(start, loc, FnStmt{function(std::move(name), FunctionKind::Extern)});
}

StmtPtr Parser::structStatement() {
  Position start = begin();
  advance();
  Ident name = identifier("after 'struct'");
  Loc loc = name.loc;
  std::vector<TypeParam> typeParams = typeParameters();
  expect(Tok::LeftBrace, "to start the fields");
  std::vector<Param> fields = parameters(Tok::RightBrace);
  StructStmt decl{std::move(name), std::move(typeParams), std::move(fields)};
  return makeStmt(start, loc, std::move(decl));
}

StmtPtr Parser::implStatement() {
  Position start = begin();
  Loc loc = advance().loc;
  ImplStmt impl{.typeParams = typeParameters(), .type = type(), .functions = {}};
  expect(Tok::LeftBrace, "to start the functions");
  while (!accept(Tok::RightBrace)) {
    expect(Tok::Fn, "or '}' in an impl");
    Ident name = identifier("after 'fn'");
    impl.functions.push_back(function(std::move(name), FunctionKind::InImpl));
  }
  return makeStmt(start, loc, std::move(impl));
}

StmtPtr Parser::enumStatement() {
  Position start = begin();
  advance();
  EnumStmt decl{.name = identifier("after 'enum'"), .typeParams = typeParameters(), .variants = {}};
  expect(Tok::LeftBrace, "to start the variants");
  do {
    if (at(Tok::RightBrace) && !decl.variants.empty()) break;  // after a last comma
    EnumStmt::Variant variant{.name = identifier("for the variant"), .payload = {}};
    // Patterns tell variants from new variables by the first letter.
    if (!startsWithCapital(variant.name.text)) {
      report({Code::VariantName, variant.name.loc,
              "the name of a variant starts with a capital letter"});
    }
    if (accept(Tok::LeftParen)) {
      do {
        variant.payload.push_back(type());
      } while (accept(Tok::Comma) && !at(Tok::RightParen));
      expect(Tok::RightParen, "after the types");
    }
    decl.variants.push_back(std::move(variant));
  } while (accept(Tok::Comma));
  expect(Tok::RightBrace, "after the variants");
  Loc loc = decl.name.loc;
  return makeStmt(start, loc, std::move(decl));
}

// interface Shape { fn area(self) -> float; }
StmtPtr Parser::interfaceStatement() {
  Position start = begin();
  advance();
  InterfaceStmt decl{.name = identifier("after 'interface'"), .functions = {}};
  Loc loc = decl.name.loc;
  expect(Tok::LeftBrace, "to start the functions");
  while (!accept(Tok::RightBrace)) {
    expect(Tok::Fn, "or '}' in an interface");
    Ident name = identifier("after 'fn'");
    if (at(Tok::Less)) {
      fail({Code::UnexpectedToken, peek().loc,
            "a function in an interface cannot have type parameters"});
    }
    decl.functions.push_back(function(std::move(name), FunctionKind::InInterface));
    if (!decl.functions.back()->hasSelf) {
      fail({Code::UnexpectedToken, decl.functions.back()->name.loc,
            "a function in an interface needs 'self'", "write it as the first parameter"});
    }
  }
  return makeStmt(start, loc, std::move(decl));
}

}  // namespace loonie::syntax
