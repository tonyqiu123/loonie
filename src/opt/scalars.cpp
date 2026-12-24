#include "opt/scalars.h"

#include <algorithm>
#include <compare>
#include <iterator>
#include <map>
#include <unordered_map>

#include "opt/dce.h"
#include "opt/mem2reg.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

using Users = std::vector<std::vector<Instr*>>;  // by Instr::id

Users findUsers(const ir::Function& function) {
  Users users(function.instrCount());
  for (const auto& block : function.blocks) {
    for (Instr* instr : block->instrs) {
      for (const Instr* arg : instr->args) users[arg->id].push_back(instr);
    }
  }
  return users;
}

// --- Objects that change ---
//
// If every read and write names the object itself, its contents can be local variables.
// mem2reg already knows how to find out which assignment a read sees.

bool canBeVariables(const Instr& object, const Users& users) {
  if (object.op != Op::NewStruct && object.op != Op::NewCell) return false;
  return std::ranges::all_of(users[object.id], [&](const Instr* user) {
    switch (user->op) {
      case Op::FieldGet:
      case Op::CellGet: return true;
      case Op::FieldSet:
      case Op::CellSet: return user->args[1] != &object;  // storing the object lets it out
      default: return false;
    }
  });
}

// Returns whether there were any.
bool turnIntoVariables(ir::Function& function) {
  Users users = findUsers(function);
  for (const auto& block : function.blocks) {
    std::vector<Instr*> old = std::move(block->instrs);
    block->instrs.clear();
    for (Instr* instr : old) {
      if (!canBeVariables(*instr, users)) {
        block->instrs.push_back(instr);
        continue;
      }
      auto first = static_cast<int64_t>(function.locals.size());
      for (Instr* content : instr->args) {
        auto local = static_cast<int64_t>(function.locals.size());
        function.locals.push_back({"", content->ty});
        function.append(block.get(), Op::LocalSet, Ty::Void, {content}, local, instr->loc);
      }
      // `imm` is the number of the field, and 0 for a cell.
      for (Instr* user : users[instr->id]) {
        bool isWrite = user->op == Op::FieldSet || user->op == Op::CellSet;
        user->op = isWrite ? Op::LocalSet : Op::LocalGet;
        user->args.erase(user->args.begin());
        user->imm += first;
        user->type = nullptr;
      }
    }
  }
  bool changed = !function.locals.empty();
  promoteLocals(function);
  return changed;
}

// --- Objects that merge ---
//
// An object that comes from different places, such as an Option that is Some or None,
// goes through a phi. If nothing writes to these objects, each value that is read from
// one gets a phi of its own instead.

bool isNull(const Instr* instr) { return instr->isConst() && instr->ty == Ty::Ref; }

// Where an object only passes through.
bool isPassage(const Instr* instr) {
  return (instr->op == Op::Phi && instr->ty == Ty::Ref) || instr->op == Op::Payload ||
         instr->op == Op::CheckNotNil;
}

// Everything is known about these, and they cost nothing, so other users do not matter.
bool isConstant(const Instr* instr) { return isNull(instr) || instr->op == Op::EmptyVariant; }

// What a read asks about an object.
struct Part {
  const Type* type = nullptr;  // for a field: of which struct or variant
  int64_t index = 0;           // the field, or one of these
  Ty ty = Ty::Void;
  auto operator<=>(const Part&) const = default;

  static constexpr int64_t kNumber = 0;  // the number of the variant is its first field
  static constexpr int64_t kIsNull = -1;
};

struct Read {
  Instr* object = nullptr;  // null if the instruction is no read
  Part part;
};

Read readOf(const Instr& instr) {
  switch (instr.op) {
    case Op::FieldGet:
    case Op::EnumGet: return {instr.args[0], {instr.type, instr.imm, instr.ty}};
    case Op::EnumNumber: return {instr.args[0], {nullptr, Part::kNumber, Ty::I64}};
    case Op::Eq:
      for (int side : {0, 1}) {
        if (!isNull(instr.args[1 - side])) continue;
        return {instr.args[side], {nullptr, Part::kIsNull, Ty::Bool}};
      }
      return {};
    default: return {};
  }
}

class Merged {
 public:
  explicit Merged(ir::Function& function)
      : function_(function), users_(findUsers(function)), replacements_(function) {}

  // Returns whether it has replaced anything.
  bool run() {
    findObjects();
    for (const auto& block : function_.blocks) {
      for (Instr* instr : block->instrs) {
        if (instr->op == Op::CheckNotNil && isObject_[instr->id]) {
          replacements_.replace(instr, instr->args[0]);  // or it would keep the object alive
        }
        Read read = readOf(*instr);
        if (!read.object || !isObject_[read.object->id]) continue;
        replacements_.replace(instr, valueOf(read.object, read.part));
      }
    }
    if (replacements_.empty()) return false;
    while (!unfinished_.empty()) {
      auto [phi, objects, part] = unfinished_.back();
      unfinished_.pop_back();
      for (const Instr* object : objects->args) phi->args.push_back(valueOf(object, part));
    }
    insertNew();
    replacements_.apply();
    return true;
  }

 private:
  // Starts with everything that could be an object, and drops what somebody uses in
  // another way or what merges with something that is no object.
  void findObjects() {
    isObject_.resize(function_.instrCount());
    std::vector<const Instr*> objects, dropped;
    for (const auto& block : function_.blocks) {
      for (const Instr* instr : block->instrs) {
        if (instr->op != Op::NewStruct && !isPassage(instr) && !isConstant(instr)) continue;
        isObject_[instr->id] = true;
        objects.push_back(instr);
      }
    }
    findNulls();
    auto isKept = [&](const Instr* object) {
      if (isConstant(object)) return true;
      if (object->op == Op::CheckNotNil && canBeNull_[object->args[0]->id]) return false;
      if (isPassage(object) && !std::ranges::all_of(object->args, [&](const Instr* arg) {
            return isObject_[arg->id];
          })) {
        return false;
      }
      return std::ranges::all_of(users_[object->id], [&](const Instr* user) {
        return isPassage(user) || readOf(*user).object == object;
      });
    };
    for (const Instr* object : objects) {
      if (!isKept(object)) dropped.push_back(object);
    }
    while (!dropped.empty()) {
      const Instr* object = dropped.back();
      dropped.pop_back();
      if (!isObject_[object->id] || isConstant(object)) continue;
      isObject_[object->id] = false;
      for (const Instr* user : users_[object->id]) {
        if (isPassage(user)) dropped.push_back(user);
      }
      if (isPassage(object)) dropped.insert(dropped.end(), object->args.begin(), object->args.end());
    }
  }

  void findNulls() {
    canBeNull_.resize(function_.instrCount());
    std::vector<const Instr*> work;
    for (const auto& block : function_.blocks) {
      std::ranges::copy_if(block->instrs, std::back_inserter(work), isNull);
    }
    while (!work.empty()) {
      const Instr* instr = work.back();
      work.pop_back();
      if (canBeNull_[instr->id]) continue;
      canBeNull_[instr->id] = true;
      std::ranges::copy_if(users_[instr->id], std::back_inserter(work),
                           [](const Instr* user) { return user->op == Op::Phi; });
    }
  }

  Instr* valueOf(const Instr* object, const Part& part) {
    while (object->op == Op::Payload || object->op == Op::CheckNotNil) object = object->args[0];
    if (object->op == Op::Phi) return phiFor(object, part);
    if (part.index == Part::kIsNull) return constant(Ty::Bool, isNull(object));
    bool hasPart = part.type ? object->type == part.type : !isNull(object);
    // Behind the test for another variant, the value is never used.
    return hasPart ? object->args[part.index] : constant(part.ty, 0);
  }

  Instr* phiFor(const Instr* objects, const Part& part) {
    auto [found, isNew] = phis_.try_emplace({objects->id, part});
    if (isNew) {
      Instr* phi = function_.create(Op::Phi, part.ty, {}, 0, objects->loc);
      phi->block = objects->block;
      newPhis_[objects->block].push_back(phi);
      unfinished_.push_back({phi, objects, part});  // phis in a loop need each other
      found->second = phi;
    }
    return found->second;
  }

  Instr* constant(Ty ty, int64_t bits) {
    Instr*& instr = constants_[{ty, bits}];
    if (!instr) {
      instr = function_.create(Op::Const, ty, {}, bits);
      instr->block = function_.entry();
    }
    return instr;
  }

  void insertNew() {
    for (auto& [block, phis] : newPhis_) {
      block->instrs.insert(block->instrs.begin(), phis.begin(), phis.end());
    }
    auto& entry = function_.entry()->instrs;
    auto afterPhis = std::ranges::find_if(entry, [](Instr* i) { return i->op != Op::Phi; });
    std::vector<Instr*> constants;
    for (auto& [key, instr] : constants_) constants.push_back(instr);
    entry.insert(afterPhis, constants.begin(), constants.end());
  }

  struct Unfinished {
    Instr* phi;
    const Instr* objects;  // the phi that it takes the place of
    Part part;
  };

  ir::Function& function_;
  Users users_;
  Replacements replacements_;
  std::vector<bool> isObject_;  // by Instr::id
  std::vector<bool> canBeNull_;  // the same, for constants and what they merge into
  std::map<std::pair<int, Part>, Instr*> phis_;  // by the id of the phi of the objects
  std::map<std::pair<Ty, int64_t>, Instr*> constants_;
  std::unordered_map<Block*, std::vector<Instr*>> newPhis_;
  std::vector<Unfinished> unfinished_;
};

}  // namespace

void replaceObjects(ir::Function& function) {
  bool changed = true;
  while (changed) {
    // An object inside of another one, or in a closure that nobody calls any more, is free
    // only when that one is gone.
    removeDeadInstructions(function);
    changed = turnIntoVariables(function);
    changed |= Merged(function).run();
  }
}

}  // namespace loonie::opt
