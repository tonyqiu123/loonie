// Compile errors: what they are, how they are collected, and how they are shown.
#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "source.h"

namespace loonie {

// Every error has a number that never changes, so that it can be looked up in
// docs/language/errors.md. The first digit says which stage reports it: 1 is the
// syntax, 2 names, 3 types, 4 the flow of control, 5 a limit of the compiler.
#define LOONIE_ERRORS(X)          \
  X(UnexpectedCharacter, "E101")  \
  X(UnclosedString, "E102")       \
  X(UnknownEscape, "E103")        \
  X(NumberTooBig, "E104")         \
  X(UnexpectedToken, "E105")      \
  X(ExpectedExpression, "E106")   \
  X(ExpectedType, "E107")         \
  X(CannotAssign, "E108")         \
  X(NotAtTopLevel, "E109")        \
  X(BadCharLiteral, "E110")       \
  X(BadNumber, "E111")            \
  X(ExpectedPattern, "E112")      \
  X(VariantName, "E113")          \
  X(UndefinedName, "E201")        \
  X(AlreadyDeclared, "E202")      \
  X(BuiltinName, "E203")          \
  X(UnknownType, "E204")          \
  X(UnknownField, "E205")         \
  X(NotAValue, "E206")            \
  X(UnknownVariant, "E207")       \
  X(AmbiguousVariant, "E208")     \
  X(NotExternal, "E209")          \
  X(NoSuchFile, "E210")           \
  X(ImportCycle, "E211")          \
  X(OnlyDeclarations, "E212")     \
  X(PrivateName, "E213")          \
  X(WrongType, "E301")            \
  X(OperatorType, "E302")         \
  X(WrongArgumentCount, "E303")   \
  X(NotCallable, "E304")          \
  X(NotIndexable, "E305")         \
  X(UnclearType, "E306")          \
  X(NoValue, "E307")              \
  X(CannotChange, "E309")         \
  X(NotConstant, "E310")          \
  X(EndlessTypes, "E311")         \
  X(TypeArguments, "E312")        \
  X(CannotPropagate, "E313")      \
  X(WrongImpl, "E314")            \
  X(DoesNotFit, "E315")           \
  X(CannotExist, "E316")          \
  X(MissingReturn, "E401")        \
  X(MisplacedReturn, "E402")      \
  X(NotInALoop, "E403")           \
  X(NotExhaustive, "E404")        \
  X(UnreachableArm, "E405")       \
  X(ArmWithoutValue, "E406")      \
  X(TooManyRegisters, "E501")     \
  X(ProgramTooLarge, "E502")      \
  X(NestedTooDeeply, "E503")      \
  X(NotInNativeBackend, "E504")

enum class Code {
#define X(name, number) name,
  LOONIE_ERRORS(X)
#undef X
};

// The number, such as "E201".
std::string_view codeNumber(Code code);

struct Diagnostic {
  // A second place that helps to understand the error, such as "first declared here".
  struct Label {
    Loc loc;
    std::string text;
  };

  Code code;
  Loc loc;
  std::string message;
  std::string help = "";
  std::vector<Label> labels = {};
};

// The errors of one compilation. Each stage reports as many as it can find. The
// next stage only runs if there are none, so a wrong program never leads to
// errors about things that the reader did not write.
class Diagnostics {
 public:
  void add(Diagnostic diagnostic) { all_.push_back(std::move(diagnostic)); }
  bool empty() const { return all_.empty(); }
  size_t size() const { return all_.size(); }
  // Sorted by their place in the program.
  std::vector<Diagnostic> take();

  // Throws a CompileError with everything that was reported, if there is anything.
  void throwIfAny();

 private:
  std::vector<Diagnostic> all_;
};

// Ends a compilation. what() is the first message.
class CompileError : public std::runtime_error {
 public:
  explicit CompileError(std::vector<Diagnostic> diagnostics);
  CompileError(Code code, Loc loc, std::string message, std::string help = "");

  std::vector<Diagnostic> diagnostics;
};

// Renders the title, the position, and the source line with a marker under it.
std::string formatSnippet(std::string_view title, const Source& source, Loc loc);
// The same with all labels and the help line.
std::string format(const Diagnostic& diagnostic, const Sources& sources);
// All of them, up to a limit that keeps the first ones on the screen.
std::string format(const CompileError& error, const Sources& sources);

}  // namespace loonie
