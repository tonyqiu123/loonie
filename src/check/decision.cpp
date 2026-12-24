#include "check/decision.h"

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace loonie {
namespace {

const Pattern kAnything{};

bool isSame(const Literal& a, const Literal& b) {
  if (a.index() != b.index()) return false;
  return std::visit(
      [&](const auto& literal) {
        return literal.value == std::get<std::decay_t<decltype(literal)>>(b).value;
      },
      a);
}

bool isAnything(const Pattern* pattern) { return pattern->kind == Pattern::Kind::Any; }

DecisionPtr make(auto node) { return std::make_unique<Decision>(Decision{std::move(node)}); }

// The columns without the one that has been looked at, then the values inside it.
template <typename T>
std::vector<T> replaceColumn(const std::vector<T>& columns, size_t column,
                             const std::vector<T>& inside) {
  std::vector<T> result(columns);
  result.erase(result.begin() + static_cast<std::ptrdiff_t>(column));
  result.insert(result.end(), inside.begin(), inside.end());
  return result;
}

}  // namespace

void DecisionBuilder::addArm(const Pattern& pattern, bool hasGuard) {
  size_t arm = timesChosen_.size();
  hasGuard_.push_back(hasGuard);
  timesChosen_.push_back(0);
  if (pattern.kind != Pattern::Kind::OneOf) {
    rows_.push_back({{&pattern}, arm, &pattern, {}});
    return;
  }
  for (const Pattern& alternative : pattern.parts) {
    rows_.push_back({{&alternative}, arm, &alternative, {}});
  }
}

DecisionPtr DecisionBuilder::build(Symbol* subject) {
  subject_ = subject;
  return decide({subject}, rows_);
}

std::vector<const Pattern*> DecisionBuilder::unreachable() const {
  std::vector<const Pattern*> result;
  for (const Row& row : rows_) {
    if (std::ranges::find(reached_, row.source) == reached_.end()) result.push_back(row.source);
  }
  return result;
}

int DecisionBuilder::uses(const Symbol* symbol) const {
  auto found = uses_.find(symbol);
  return found == uses_.end() ? 0 : found->second;
}

DecisionPtr DecisionBuilder::decide(const Columns& columns, Rows rows) {
  if (++size_ > kMostDecisions) return make(NoArm{});
  if (rows.empty()) {
    if (uncovered_.size() < kMostExamples) uncovered_.push_back(example(subject_));
    return make(NoArm{});
  }
  // A variable accepts everything, so it is only something to remember.
  for (Row& row : rows) {
    for (size_t i = 0; i < columns.size(); ++i) {
      if (Symbol* variable = row.columns[i]->variable) {
        row.bindings.emplace_back(variable, columns[i]);
        row.columns[i] = &kAnything;
      }
    }
  }
  // The first row decides what to look at, since it is the first one that could run.
  auto tested = std::ranges::find_if_not(rows[0].columns, isAnything);
  if (tested == rows[0].columns.end()) return choose(columns, std::move(rows));
  size_t column = static_cast<size_t>(tested - rows[0].columns.begin());
  rows = splitAlternatives(std::move(rows), column);
  const Pattern* pattern = rows[0].columns[column];
  if (isAnything(pattern)) return decide(columns, std::move(rows));  // it was _ | A
  if (pattern->kind == Pattern::Kind::Literal) {
    return compareLiteral(columns, std::move(rows), column);
  }
  return columns[column]->type->is(Type::Kind::Struct)
             ? openStruct(columns, std::move(rows), column)
             : switchVariant(columns, std::move(rows), column);
}

// Turns `A | B` in this column into a row for A and a row for B.
DecisionBuilder::Rows DecisionBuilder::splitAlternatives(Rows rows, size_t column) const {
  Rows result;
  for (Row& row : rows) {
    if (row.columns[column]->kind != Pattern::Kind::OneOf) {
      result.push_back(std::move(row));
      continue;
    }
    for (const Pattern& alternative : row.columns[column]->parts) {
      result.push_back(row);
      result.back().columns[column] = &alternative;
    }
  }
  return result;
}

DecisionPtr DecisionBuilder::choose(const Columns& columns, Rows rows) {
  Row first = std::move(rows[0]);
  reached_.push_back(first.source);
  ++timesChosen_[first.arm];
  for (const auto& [variable, value] : first.bindings) ++uses_[value];
  ChooseArm choice{first.arm, std::move(first.bindings), nullptr};
  if (hasGuard_[first.arm]) {
    rows.erase(rows.begin());
    choice.next = decide(columns, std::move(rows));
  }
  return make(std::move(choice));
}

// New symbols for the values inside a variant or a struct. They take their names from
// the variables that the arms use for them.
DecisionBuilder::Columns DecisionBuilder::valuesOf(const std::vector<const Type*>& types,
                                                   const Rows& rows, size_t column) {
  Columns values;
  for (size_t i = 0; i < types.size(); ++i) {
    std::string name = "part";
    for (const Row& row : rows) {
      const std::vector<Pattern>& parts = row.columns[column]->parts;
      if (i < parts.size() && parts[i].variable) name = parts[i].variable->name;
    }
    values.push_back(newSymbol_(name, types[i]));
  }
  return values;
}

DecisionPtr DecisionBuilder::openStruct(const Columns& columns, Rows rows, size_t column) {
  Symbol* subject = columns[column];
  ++uses_[subject];
  std::vector<const Type*> types;
  for (const FieldInfo& field : subject->type->fields) types.push_back(field.type);
  Columns values = valuesOf(types, rows, column);
  for (Row& row : rows) {
    std::vector<const Pattern*> inside(types.size(), &kAnything);
    const std::vector<Pattern>& parts = row.columns[column]->parts;
    for (size_t i = 0; i < parts.size(); ++i) inside[i] = &parts[i];
    row.columns = replaceColumn(row.columns, column, inside);
  }
  facts_[subject] = {subject->type->shortName(), values};
  DecisionPtr next = decide(replaceColumn(columns, column, values), std::move(rows));
  facts_.erase(subject);
  return make(OpenStruct{subject, std::move(values), std::move(next)});
}

DecisionPtr DecisionBuilder::switchVariant(const Columns& columns, Rows rows, size_t column) {
  Symbol* subject = columns[column];
  ++uses_[subject];
  const std::vector<Variant>& variants = subject->type->variants;
  std::vector<bool> isNamed(variants.size());
  for (const Row& row : rows) {
    if (!isAnything(row.columns[column])) isNamed[row.columns[column]->variant] = true;
  }
  Rows rest;  // the rows that accept every variant
  std::ranges::copy_if(rows, std::back_inserter(rest),
                       [&](const Row& row) { return isAnything(row.columns[column]); });

  SwitchVariant result{subject, {}, nullptr};
  for (size_t number = 0; number < variants.size(); ++number) {
    if (!isNamed[number]) {
      // Without a row for the rest, each missing variant is an example of its own.
      if (!rest.empty()) continue;
      facts_[subject] = {variants[number].name, Columns(variants[number].payload.size())};
      decide(columns, {});
      continue;
    }
    const std::vector<const Type*>& types = variants[number].payload;
    Rows matching;
    for (const Row& row : rows) {
      const Pattern* pattern = row.columns[column];
      if (isAnything(pattern) || pattern->variant == static_cast<int>(number)) {
        matching.push_back(row);
      }
    }
    Columns values = valuesOf(types, matching, column);
    for (Row& row : matching) {
      std::vector<const Pattern*> inside(types.size(), &kAnything);
      const std::vector<Pattern>& parts = row.columns[column]->parts;
      for (size_t i = 0; i < parts.size(); ++i) inside[i] = &parts[i];
      row.columns = replaceColumn(row.columns, column, inside);
    }
    facts_[subject] = {variants[number].name, values};
    DecisionPtr next = decide(replaceColumn(columns, column, values), std::move(matching));
    result.cases.push_back({{static_cast<int>(number)}, std::move(values), std::move(next)});
  }
  auto missing = std::ranges::find(isNamed, false);
  if (missing != isNamed.end() && !rest.empty()) {
    const Variant& variant = variants[static_cast<size_t>(missing - isNamed.begin())];
    facts_[subject] = {variant.name, Columns(variant.payload.size())};
    for (Row& row : rest) row.columns = replaceColumn(row.columns, column, {});
    result.otherwise = decide(replaceColumn(columns, column, {}), std::move(rest));
  }
  facts_.erase(subject);
  join(result.cases, result.otherwise.get());
  return make(std::move(result));
}

// Variants that lead to the same arm in the same way share one case, as in A | B => x.
// Those that do the same as `otherwise` need none.
void DecisionBuilder::join(std::vector<SwitchVariant::Case>& cases, const Decision* otherwise) {
  const auto* rest = otherwise ? std::get_if<ChooseArm>(&otherwise->node) : nullptr;
  std::vector<SwitchVariant::Case> joined;
  for (SwitchVariant::Case& next : cases) {
    const auto* choice = std::get_if<ChooseArm>(&next.next->node);
    if (choice && rest && choice->isSame(*rest)) {
      forget(*choice);
      continue;
    }
    auto same = std::ranges::find_if(joined, [&](const SwitchVariant::Case& other) {
      const auto* first = std::get_if<ChooseArm>(&other.next->node);
      return choice && first && choice->isSame(*first);
    });
    if (same == joined.end()) {
      joined.push_back(std::move(next));
      continue;
    }
    forget(*choice);
    same->variants.push_back(next.variants[0]);
    same->values.clear();  // nobody uses them, or the two would not be the same
  }
  cases = std::move(joined);
}

void DecisionBuilder::forget(const ChooseArm& choice) {
  --timesChosen_[choice.arm];
  for (const auto& [variable, value] : choice.bindings) --uses_[value];
}

DecisionPtr DecisionBuilder::compareLiteral(const Columns& columns, Rows rows, size_t column) {
  Symbol* subject = columns[column];
  const Row& first = rows[0];
  const Literal wanted = first.columns[column]->literal;
  std::vector<Literal> literals{wanted};

  // In 'a' | 'b' | 'c' the rows of one arm follow each other. If they ask for nothing
  // else, one test does for all of them.
  const auto* isTrue = std::get_if<BoolLit>(&wanted);
  auto asksForNothingElse = [&](const Row& row) {
    return row.columns[column]->kind == Pattern::Kind::Literal &&
           std::ranges::count_if(row.columns, isAnything) + 1 == std::ssize(row.columns);
  };
  bool canJoin = !isTrue && !hasGuard_[first.arm] && asksForNothingElse(first);
  for (size_t same = 1; canJoin && same < rows.size(); ++same) {
    if (rows[same].arm != first.arm || !asksForNothingElse(rows[same])) break;
    const Pattern* pattern = rows[same].columns[column];
    bool isNew = std::ranges::none_of(
        literals, [&](const Literal& other) { return isSame(other, pattern->literal); });
    if (!isNew) continue;
    literals.push_back(pattern->literal);
    reached_.push_back(rows[same].source);
  }
  uses_[subject] += static_cast<int>(literals.size());

  Rows then, otherwise;
  for (const Row& row : rows) {
    const Pattern* pattern = row.columns[column];
    if (isAnything(pattern) || isSame(pattern->literal, wanted)) {
      then.push_back(row);
      then.back().columns = replaceColumn(row.columns, column, {});
    }
    if (isAnything(pattern) || std::ranges::none_of(literals, [&](const Literal& other) {
          return isSame(other, pattern->literal);
        })) {
      otherwise.push_back(row);
    }
  }
  auto name = [](bool value) { return std::string(value ? "true" : "false"); };
  // The column is gone in `then`. In `otherwise` other literals may still come, except
  // for a bool, where only one value is left.
  if (isTrue) facts_[subject] = {name(isTrue->value), {}};
  Columns fewer = replaceColumn(columns, column, {});
  DecisionPtr yes = decide(fewer, std::move(then));
  DecisionPtr no;
  if (isTrue) {
    facts_[subject] = {name(!isTrue->value), {}};
    for (Row& row : otherwise) row.columns = replaceColumn(row.columns, column, {});
    no = decide(fewer, std::move(otherwise));
  } else {
    no = decide(columns, std::move(otherwise));
  }
  facts_.erase(subject);
  return make(CompareLiteral{subject, std::move(literals), std::move(yes), std::move(no)});
}

// What is known about the value, written as a pattern.
std::string DecisionBuilder::example(const Symbol* symbol) const {
  auto found = facts_.find(symbol);
  if (!symbol || found == facts_.end()) return "_";
  const auto& [name, values] = found->second;
  if (values.empty()) return name;
  std::string text;
  for (const Symbol* value : values) text += (text.empty() ? "" : ", ") + example(value);
  return name + "(" + text + ")";
}

}  // namespace loonie
