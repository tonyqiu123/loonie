#include "opt/gvn.h"

#include <algorithm>
#include <unordered_map>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/memory.h"
#include "opt/rewrite.h"
#include "opt/simplify.h"
#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

// Arrays longer than this do not have their items tracked one by one.
constexpr size_t kMaxTrackedItems = 16;

// Two instructions with equal keys compute the same value: the opcode, what it needs
// to know, the operands, and for a read the version of the memory it looks at.
struct Key {
  std::vector<int64_t> parts;
  bool operator==(const Key&) const = default;
};

struct KeyHash {
  size_t operator()(const Key& key) const {
    uint64_t hash = 0;
    for (int64_t part : key.parts) hash = (hash ^ static_cast<uint64_t>(part)) * 0x9e3779b97f4a7c15;
    return static_cast<size_t>(hash ^ hash >> 32);
  }
};

class Numbering {
 public:
  explicit Numbering(ir::Function& function)
      : function_(function),
        dominators_(function),
        loops_(function, dominators_),
        kinds_(function),
        replacements_(function) {}

  void run() {
    findWritesInLoops();
    // Reverse postorder, so everything that dominates a block has been seen before it.
    for (auto& block : function_.blocks) number(block.get());
    replacements_.apply();
  }

 private:
  // One value that is known, and the block from which on it is.
  struct Known {
    Instr* value;
    const Block* since;
  };
  // A number for the state of each kind of memory. Equal numbers mean equal contents.
  using Versions = std::vector<int>;

  // --- Memory ---

  void findWritesInLoops() {
    for (const auto& loop : loops_.all()) {
      auto& written = writtenIn_[loop->header];
      written.resize(kinds_.count());
      for (const Block* block : loop->blocks) {
        for (const Instr* instr : block->instrs) {
          for (int kind = 0; kind < kinds_.count(); ++kind) {
            if (kinds_.mayWrite(*instr, kind)) written[kind] = true;
          }
        }
      }
    }
  }

  Versions versionsAtStart(const Block* block) {
    Versions out(kinds_.count(), 0);
    auto written = writtenIn_.find(block);
    bool first = true;
    std::vector<bool> differs(kinds_.count());
    for (const Block* pred : block->preds) {
      auto end = versionsAtEnd_.find(pred);
      if (end == versionsAtEnd_.end()) continue;  // the way back in a loop, looked at below
      for (int kind = 0; kind < kinds_.count(); ++kind) {
        if (first) out[kind] = end->second[kind];
        if (out[kind] != end->second[kind]) differs[kind] = true;
      }
      first = false;
    }
    for (int kind = 0; kind < kinds_.count(); ++kind) {
      bool changesInLoop = written != writtenIn_.end() && written->second[kind];
      if (differs[kind] || changesInLoop) out[kind] = nextVersion_++;
    }
    return out;
  }

  // --- Keys ---

  Key keyOf(const Instr& instr, const Versions& versions) const {
    int64_t imm = instr.imm;
    size_t args = instr.args.size();
    Op op = instr.op;
    // The message of a failing check does not matter if it cannot fail the second time.
    if (op == Op::CheckIndex) imm = 0;
    if (op == Op::CheckGlobalSet) op = Op::CheckGlobal;
    Key key{{static_cast<int64_t>(op), static_cast<int64_t>(instr.ty), imm,
             reinterpret_cast<intptr_t>(instr.type)}};
    // Phis in different blocks choose at different times.
    if (op == Op::Phi) key.parts.push_back(instr.block->id);
    int kind = kinds_.of(instr);
    if (kind >= 0) key.parts.push_back(versions[kind]);
    for (size_t i = 0; i < args; ++i) {
      // The address of the items follows from the array.
      if (op == Op::ItemGet && i == 1) continue;
      addOperand(key, instr.args[i]);
    }
    return key;
  }

  // Constants are compared by value, everything else by identity.
  static void addOperand(Key& key, const Instr* arg) {
    if (arg->isConst()) {
      key.parts.push_back(-1 - static_cast<int64_t>(arg->ty));
      key.parts.push_back(arg->imm);
    } else {
      key.parts.push_back(arg->id);
    }
  }

  Instr* find(const Key& key, const Block* block) const {
    auto entry = known_.find(key);
    if (entry == known_.end()) return nullptr;
    for (auto known = entry->second.rbegin(); known != entry->second.rend(); ++known) {
      if (dominators_.dominates(known->since, block)) return known->value;
    }
    return nullptr;
  }

  void remember(const Key& key, Instr* value, const Block* since) {
    known_[key].push_back({value, since});
  }

  // Remembers what an instruction of this form would return.
  void remember(Instr form, Instr* value, const Block* since, const Versions& versions) {
    form.block = const_cast<Block*>(since);
    if (form.has(ir::kRead) && kinds_.of(form) < 0) return;  // nobody reads that
    remember(keyOf(form, versions), value, since);
  }

  // --- The walk ---

  void number(Block* block) {
    Versions versions = versionsAtStart(block);
    learnFromBranch(block, versions);
    std::vector<Instr*> old = std::move(block->instrs);
    block->instrs.clear();
    auto makeConst = [&](Ty ty, int64_t bits) {
      return function_.append(block, Op::Const, ty, {}, bits);
    };
    for (Instr* instr : old) {
      for (Instr*& arg : instr->args) {
        if (arg) arg = replacements_.find(arg);
      }
      Instr* same = simplify(*instr, makeConst);
      if (!same) same = readString(*instr, makeConst);
      if (!same && instr->op == Op::Phi) same = findTwin(*instr, block->instrs);
      if (same) {
        replacements_.replace(instr, replacements_.find(same));
        continue;
      }
      orderOperands(*instr);
      if (instr->has(ir::kPure | ir::kGuard | ir::kRead) || instr->op == Op::Phi) {
        Key key = keyOf(*instr, versions);
        if (Instr* before = find(key, block)) {
          replacements_.replace(instr, before);
          continue;
        }
        remember(key, instr, block);
      }
      block->instrs.push_back(instr);
      if (instr->has(ir::kWrite | ir::kCall)) {
        for (int kind = 0; kind < kinds_.count(); ++kind) {
          if (kinds_.mayWrite(*instr, kind)) versions[kind] = nextVersion_++;
        }
      }
      learnFromEffect(*instr, versions, makeConst);
    }
    versionsAtEnd_[block] = std::move(versions);
  }

  // Finds another phi of the block that always has the same value, like a second counter of a
  // loop. That is so if both start alike, and if each round does the same to both.
  static Instr* findTwin(const Instr& phi, const std::vector<Instr*>& before) {
    for (Instr* other : before) {
      if (other->op != Op::Phi || other->ty != phi.ty) continue;
      bool areEqual = true;
      for (size_t i = 0; areEqual && i < phi.args.size(); ++i) {
        areEqual = isEqual(phi.args[i], other->args[i], phi, *other);
      }
      if (areEqual) return other;
    }
    return nullptr;
  }

  // Whether two values are the same if these two phis are.
  static bool isEqual(const Instr* a, const Instr* b, const Instr& phi, const Instr& other,
                      int depth = 3) {
    if (a == b || (a == &phi && b == &other)) return true;
    if (a->op != b->op || a->ty != b->ty || a->imm != b->imm || a->type != b->type) return false;
    if (a->isConst()) return true;
    if (!a->has(ir::kPure) || a->op == Op::Phi || depth == 0) return false;
    return std::ranges::equal(a->args, b->args, [&](const Instr* x, const Instr* y) {
      return isEqual(x, y, phi, other, depth - 1);
    });
  }

  // Constant strings are known at compile time.
  Instr* readString(const Instr& instr, const MakeConst& makeConst) const {
    bool compares = instr.op == Op::Runtime &&
                    static_cast<runtime::Fn>(instr.imm) == runtime::Fn::StringEqual;
    if (!compares && instr.op != Op::StringLen && instr.op != Op::StringByte) return nullptr;
    if (instr.args[0]->op != Op::String) return nullptr;
    const std::vector<std::string>& strings = function_.module->strings;
    const std::string& text = strings[instr.args[0]->imm];
    if (compares) {
      const Instr* other = instr.args[1];
      if (other->op != Op::String) return nullptr;
      return makeConst(Ty::I64, text == strings[other->imm] ? 1 : 0);
    }
    if (instr.op == Op::StringLen) return makeConst(Ty::I64, std::ssize(text));
    const Instr* index = instr.args[2];
    // An index out of range is behind a check that fails.
    if (!index->isConst() || index->imm < 0 || index->imm >= std::ssize(text)) return nullptr;
    return makeConst(Ty::I64, static_cast<unsigned char>(text[index->imm]));
  }

  static void orderOperands(Instr& instr) {
    bool swaps = instr.op == Op::And || instr.op == Op::Or || instr.op == Op::Xor ||
                 instr.op == Op::Add || instr.op == Op::Mul || instr.op == Op::FAdd ||
                 instr.op == Op::FMul || instr.op == Op::Eq || instr.op == Op::FEq;
    if (swaps && !instr.args[1]->isConst() && instr.args[0]->id > instr.args[1]->id) {
      std::swap(instr.args[0], instr.args[1]);
    }
  }

  // What a write or a new object tells about later reads.
  void learnFromEffect(const Instr& instr, const Versions& versions, const MakeConst& makeConst) {
    Instr* object = const_cast<Instr*>(&instr);
    const Block* block = instr.block;
    auto learn = [&](Op read, std::vector<Instr*> args, int64_t imm, const Type* type,
                     Instr* value) {
      remember({.op = read, .ty = value->ty, .args = std::move(args), .imm = imm, .type = type},
               value, block, versions);
    };
    switch (instr.op) {
      case Op::FieldSet:
        learn(Op::FieldGet, {instr.args[0]}, instr.imm, instr.type, instr.args[1]);
        break;
      case Op::CellSet: learn(Op::CellGet, {instr.args[0]}, 0, instr.type, instr.args[1]); break;
      case Op::ItemSet:
        learn(Op::ItemGet, {instr.args[0], instr.args[1], instr.args[2]}, 0, instr.type,
              instr.args[3]);
        break;
      case Op::ArraySetLen:
        learn(Op::ArrayLen, {instr.args[0]}, 0, nullptr, instr.args[1]);
        break;
      case Op::GlobalInit: learn(Op::CheckGlobal, {}, instr.imm, nullptr, object); [[fallthrough]];
      case Op::GlobalSet: learn(Op::GlobalGet, {}, instr.imm, nullptr, instr.args[0]); break;
      case Op::NewCell: learn(Op::CellGet, {object}, 0, instr.type, instr.args[0]); break;
      case Op::NewStruct:
        for (size_t i = 0; i < instr.args.size(); ++i) {
          learn(Op::FieldGet, {object}, static_cast<int64_t>(i), instr.type, instr.args[i]);
        }
        break;
      case Op::NewArray:
        learn(Op::ArrayLen, {object}, 0, nullptr, makeConst(Ty::I64, std::ssize(instr.args)));
        if (instr.args.size() > kMaxTrackedItems) break;
        for (size_t i = 0; i < instr.args.size(); ++i) {
          Instr* index = makeConst(Ty::I64, static_cast<int64_t>(i));
          learn(Op::ItemGet, {object, nullptr, index}, 0, instr.type->element, instr.args[i]);
        }
        break;
      case Op::Runtime:
        if (static_cast<runtime::Fn>(instr.imm) == runtime::Fn::FilledArray) {
          learn(Op::ArrayLen, {object}, 0, nullptr, instr.args[1]);
        }
        break;
      default: break;
    }
  }

  // In a block that is only reached if a test came out one way, checks that ask the
  // same again are done.
  void learnFromBranch(const Block* block, const Versions& versions) {
    if (block->preds.size() != 1) return;
    const Block* pred = block->preds[0];
    const Instr* branch = pred->instrs.back();
    if (branch->op != Op::Branch || pred->succs[0] == pred->succs[1]) return;
    bool outcome = pred->succs[0] == block;
    const Instr* condition = branch->args[0];
    while (condition->op == Op::Not) {
      condition = condition->args[0];
      outcome = !outcome;
    }
    if (condition->op != Op::Eq || outcome) return;
    for (int side : {0, 1}) {
      Instr* value = condition->args[side];
      const Instr* other = condition->args[1 - side];
      if (value->ty != Ty::I64 || !other->isConst() || other->imm != 0) continue;
      remember({.op = Op::CheckNonZero, .ty = Ty::I64, .args = {value}}, value, block, versions);
    }
  }

  ir::Function& function_;
  ir::Dominators dominators_;
  ir::Loops loops_;
  MemoryKinds kinds_;
  Replacements replacements_;
  int nextVersion_ = 1;
  std::unordered_map<Key, std::vector<Known>, KeyHash> known_;
  std::unordered_map<const Block*, std::vector<bool>> writtenIn_;  // by loop header
  std::unordered_map<const Block*, Versions> versionsAtEnd_;
};

}  // namespace

void numberValues(ir::Function& function) { Numbering(function).run(); }

}  // namespace loonie::opt
