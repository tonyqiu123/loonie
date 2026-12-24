#include "native/select.h"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <unordered_map>

#include "ir/loops.h"

namespace loonie::native {
namespace {

using ir::Instr;
using ir::Op;
using ir::Ty;
using runtime::Fn;

class Selector {
 public:
  Selector(const ir::Function& function, const Target& target)
      : source_(function), target_(target) {
    out_.source = &function;
    out_.symbol = symbolOf(function);
  }

  MFunction run() {
    countUses();
    layOutBlocks();
    for (const auto& block : source_.blocks) {
      block_ = &out_.blocks[number_.at(block.get())];
      for (const Instr* instr : block->instrs) {
        if (instr->op == Op::Phi) {
          block_->phis.push_back({define(instr), std::vector<Reg>(instr->args.size())});
        } else if (!isFolded(instr)) {
          select(*instr);
        }
      }
    }
    for (const auto& block : source_.blocks) fillPhis(*block);
    setLoopDepths();
    return std::move(out_);
  }

 private:
  // --- Setup ---

  void countUses() {
    uses_.resize(source_.instrCount());
    for (const auto& block : source_.blocks) {
      for (const Instr* instr : block->instrs) {
        for (const Instr* arg : instr->args) ++uses_[arg->id];
      }
    }
  }

  // Numbers the blocks, and puts an empty block on every edge from a block with
  // several successors to a block with several predecessors. The register allocator
  // needs a place on each edge for moves. Blocks that stay empty cost nothing: the
  // emitter jumps past them.
  void layOutBlocks() {
    for (const auto& block : source_.blocks) {
      number_[block.get()] = static_cast<int>(out_.blocks.size());
      out_.blocks.emplace_back();
      if (block->succs.size() < 2) continue;
      for (size_t i = 0; i < block->succs.size(); ++i) {
        if (block->succs[i]->preds.size() < 2) continue;
        edges_[{block.get(), i}] = static_cast<int>(out_.blocks.size());
        out_.blocks.emplace_back();
      }
    }
    for (const auto& block : source_.blocks) {
      int from = number_.at(block.get());
      for (size_t i = 0; i < block->succs.size(); ++i) {
        int to = number_.at(block->succs[i]);
        if (auto edge = edges_.find({block.get(), i}); edge != edges_.end()) {
          MBlock& middle = out_.blocks[edge->second];
          middle.preds = {from};
          middle.succs = {to};
          middle.instrs.push_back({.op = MOp::Jump, .target = to});
          out_.blocks[from].succs.push_back(edge->second);
        } else {
          out_.blocks[from].succs.push_back(to);
        }
      }
    }
    // Predecessors in the order of the IR, which is the order of the phi operands.
    for (const auto& block : source_.blocks) {
      MBlock& to = out_.blocks[number_.at(block.get())];
      std::unordered_map<const ir::Block*, size_t> seen;
      for (const ir::Block* pred : block->preds) {
        // A block can be the same predecessor twice, once per edge.
        size_t& skip = seen[pred];
        for (size_t i = skip; i < pred->succs.size(); ++i) {
          if (pred->succs[i] != block.get()) continue;
          skip = i + 1;
          auto edge = edges_.find({pred, i});
          to.preds.push_back(edge != edges_.end() ? edge->second : number_.at(pred));
          break;
        }
      }
    }
  }

  void fillPhis(const ir::Block& block) {
    MBlock& to = out_.blocks[number_.at(&block)];
    for (size_t i = 0; i < to.phis.size(); ++i) {
      const Instr& phi = *block.instrs[i];
      for (size_t p = 0; p < phi.args.size(); ++p) {
        const Instr* arg = phi.args[p];
        if (!arg->isConst()) {
          to.phis[i].args[p] = reg(arg);
          continue;
        }
        // Load the constant at the end of the predecessor.
        MBlock& from = out_.blocks[to.preds[p]];
        Reg temporary = newRegister(arg->ty);
        from.instrs.insert(from.instrs.end() - 1,
                           {.op = MOp::MoveImm, .def = temporary, .imm = arg->imm});
        to.phis[i].args[p] = temporary;
      }
    }
  }

  void setLoopDepths() {
    ir::Loops loops(source_, ir::Dominators(source_));
    for (const auto& block : source_.blocks) {
      out_.blocks[number_.at(block.get())].loopDepth = loops.depth(block.get());
    }
    // The extra block on an edge is only in the loops that both ends are in.
    for (const auto& [edge, number] : edges_) {
      out_.blocks[number].loopDepth =
          std::min(loops.depth(edge.first), loops.depth(edge.first->succs[edge.second]));
    }
  }

  // --- Values ---

  Reg newRegister(Ty ty) { return out_.newRegister(ty == Ty::F64, ty == Ty::Ref); }

  // The register that an instruction writes. Uses can come first, in phis.
  Reg define(const Instr* instr) {
    auto [found, isNew] = registers_.try_emplace(instr, kNoReg);
    if (isNew) found->second = newRegister(instr->ty);
    return found->second;
  }

  Reg reg(const Instr* instr) {
    if (!instr->isConst()) return define(instr);
    Reg temporary = newRegister(instr->ty);
    emit({.op = MOp::MoveImm, .def = temporary, .imm = instr->imm});
    return temporary;
  }

  MInstr& emit(MInstr instr) {
    block_->instrs.push_back(std::move(instr));
    return block_->instrs.back();
  }

  int position(const Instr& instr) {
    out_.positions.push_back({instr.loc, instr.inlinedAt});
    return static_cast<int>(out_.positions.size()) - 1;
  }

  // --- Comparisons ---

  static bool isComparison(const Instr* instr) {
    switch (instr->op) {
      case Op::Lt:
      case Op::Le:
      case Op::Eq:
      case Op::FLt:
      case Op::FLe:
      case Op::FEq:
      case Op::Not: return true;
      default: return false;
    }
  }

  // A comparison with one use, right in front of the branch that uses it, becomes a
  // part of the branch.
  bool isFolded(const Instr* instr) {
    if (!isComparison(instr) || uses_[instr->id] != 1) return false;
    const auto& instrs = instr->block->instrs;
    auto next = std::ranges::find(instrs, instr) + 1;
    if ((*next)->op == Op::Branch) return (*next)->args[0] == instr;
    return (*next)->op == Op::Not && (*next)->args[0] == instr && isFolded(*next);
  }

  // Fills in the condition and the operands of a Set or Branch for a bool value.
  void compare(MInstr& out, const Instr* value) {
    bool flip = false;
    while (value->op == Op::Not && (isFolded(value) || out.op == MOp::Set)) {
      flip = !flip;
      value = value->args[0];
    }
    bool isRoot = out.op == MOp::Set && out.def == define(value);
    if (!isComparison(value) || value->op == Op::Not || !(isRoot || isFolded(value))) {
      out.a = reg(value);
      out.imm = 0;
      out.cond = flip ? Cond::Equal : Cond::NotEqual;
      return;
    }
    const Instr* a = value->args[0];
    const Instr* b = value->args[1];
    switch (value->op) {
      case Op::Lt: out.cond = Cond::Less; break;
      case Op::Le: out.cond = Cond::LessEqual; break;
      case Op::Eq: out.cond = Cond::Equal; break;
      case Op::FLt: out.cond = Cond::FLess; break;
      case Op::FLe: out.cond = Cond::FLessEqual; break;
      default: out.cond = Cond::FEqual; break;
    }
    if (a->isConst() && !b->isConst() && a->ty != Ty::F64) {
      std::swap(a, b);
      if (out.cond == Cond::Less) out.cond = Cond::Greater;
      if (out.cond == Cond::LessEqual) out.cond = Cond::GreaterEqual;
    }
    if (flip) out.cond = negate(out.cond);
    out.a = reg(a);
    if (b->isConst() && b->ty != Ty::F64 && target_.fitsImmediate(MOp::Set, b->imm)) {
      out.imm = b->imm;
    } else {
      out.b = reg(b);
    }
  }

  // --- Instructions ---

  void binary(MOp op, const Instr& instr) {
    const Instr* a = instr.args[0];
    const Instr* b = instr.args[1];
    bool swaps = op == MOp::Add || op == MOp::Mul || op == MOp::And || op == MOp::Or ||
                 op == MOp::Xor;
    if (swaps && a->isConst()) std::swap(a, b);
    MInstr out{.op = op, .def = define(&instr), .a = reg(a)};
    if (b->isConst() && target_.fitsImmediate(op, b->imm)) {
      out.imm = b->imm;
    } else {
      out.b = reg(b);
    }
    emit(std::move(out));
  }

  void unary(MOp op, const Instr& instr) {
    Reg a = reg(instr.args[0]);
    emit({.op = op, .def = define(&instr), .a = a});
  }

  void guard(const Instr& instr, Cond cond, Reg b, int64_t imm, Fn fail) {
    emit({.op = MOp::Guard, .a = reg(instr.args[0]), .b = b, .imm = imm, .cond = cond,
          .fail = fail, .position = position(instr)});
  }

  // A guard's result is its operand. The two usually end up in the same register, and
  // then this move disappears.
  void passThrough(const Instr& instr) {
    if (uses_[instr.id] == 0) return;
    Reg a = reg(instr.args[0]);
    emit({.op = MOp::Move, .def = define(&instr), .a = a});
  }

  void select(const Instr& instr) {
    switch (instr.op) {
      case Op::Param: return parameter(instr);
      case Op::Const: return;  // loaded where it is used
      case Op::String:
        emit({.op = MOp::Address, .def = define(&instr),
              .symbol = std::format("loonie_string_{}", instr.imm)});
        return;
      case Op::Add: return binary(MOp::Add, instr);
      case Op::Sub: return binary(MOp::Sub, instr);
      case Op::Mul: return binary(MOp::Mul, instr);
      case Op::Div: return binary(MOp::Div, instr);
      case Op::Mod: return binary(MOp::Mod, instr);
      case Op::FAdd: return binary(MOp::FAdd, instr);
      case Op::FSub: return binary(MOp::FSub, instr);
      case Op::FMul: return binary(MOp::FMul, instr);
      case Op::FDiv: return binary(MOp::FDiv, instr);
      case Op::Neg: return unary(MOp::Neg, instr);
      case Op::FNeg: return unary(MOp::FNeg, instr);
      case Op::FSqrt: return unary(MOp::FSqrt, instr);
      case Op::IntToFloat: return unary(MOp::IntToFloat, instr);
      case Op::FloatToInt: return unary(MOp::FloatToInt, instr);
      case Op::Lt:
      case Op::Le:
      case Op::Eq:
      case Op::FLt:
      case Op::FLe:
      case Op::FEq:
      case Op::Not: {
        MInstr out{.op = MOp::Set, .def = define(&instr)};
        compare(out, &instr);
        emit(std::move(out));
        return;
      }
      case Op::CheckNonZero:
        guard(instr, Cond::NotEqual, kNoReg, 0, Fn::FailZero);
        return passThrough(instr);
      case Op::CheckFits: {
        // -2^63 <= x < 2^63, and not NaN.
        Reg low = out_.newRegister(true);
        Reg high = out_.newRegister(true);
        emit({.op = MOp::MoveImm, .def = low, .imm = std::bit_cast<int64_t>(-0x1p63)});
        emit({.op = MOp::MoveImm, .def = high, .imm = std::bit_cast<int64_t>(0x1p63)});
        Reg value = reg(instr.args[0]);
        emit({.op = MOp::Guard, .a = value, .b = high, .cond = Cond::FLess,
              .fail = Fn::FailFits, .position = position(instr)});
        // `low <= value` would put the value second, but the failure needs it first.
        emit({.op = MOp::Guard, .a = value, .b = low, .cond = Cond::FNotLess,
              .fail = Fn::FailFits, .position = position(instr)});
        return passThrough(instr);
      }
      case Op::Call: {
        const ir::Function& callee = *source_.module->functions[instr.imm];
        return call(instr, symbolOf(callee), true);
      }
      case Op::Runtime: {
        const runtime::FnInfo& fn = runtime::info(static_cast<Fn>(instr.imm));
        return call(instr, std::string(fn.symbol), fn.mayCollect);
      }
      case Op::Jump:
        emit({.op = MOp::Jump, .target = block_->succs[0]});
        return;
      case Op::Branch: {
        MInstr out{.op = MOp::Branch, .target = block_->succs[0], .otherwise = block_->succs[1]};
        compare(out, instr.args[0]);
        emit(std::move(out));
        return;
      }
      case Op::Return: {
        MInstr out{.op = MOp::Return};
        if (!instr.args.empty()) {
          Reg result = instr.args[0]->ty == Ty::F64 ? target_.floatResult : target_.intResult;
          moveTo(result, instr.args[0]);
          out.uses = maskOf(result);
        }
        emit(std::move(out));
        return;
      }
      case Op::Unreachable: emit({.op = MOp::Trap}); return;
      case Op::Phi:
      case Op::LocalGet:
      case Op::LocalSet: break;
    }
    throw std::logic_error(std::format("cannot select {}", ir::name(instr.op)));
  }

  // --- Calls ---

  void moveTo(Reg real, const Instr* value) {
    if (value->isConst()) {
      emit({.op = MOp::MoveImm, .def = real, .imm = value->imm});
    } else {
      emit({.op = MOp::Move, .def = real, .a = reg(value)});
    }
  }

  // Finds the place of each argument, in order: the next register of its kind, or
  // else the next word on the stack.
  class ArgPlaces {
   public:
    explicit ArgPlaces(const Target& target) : target_(target) {}
    // Returns a register, or kNoReg and sets `word`.
    Reg next(bool isFloat, int& word) {
      const auto& registers = isFloat ? target_.floatArgs : target_.intArgs;
      size_t& used = isFloat ? floats_ : ints_;
      if (used < registers.size()) return registers[used++];
      word = words_++;
      return kNoReg;
    }
    int words() const { return words_; }

   private:
    const Target& target_;
    size_t ints_ = 0, floats_ = 0;
    int words_ = 0;
  };

  void parameter(const Instr& instr) {
    ArgPlaces places(target_);
    int word = 0;
    Reg real = kNoReg;
    for (int i = 0; i <= instr.imm; ++i) real = places.next(source_.params[i] == Ty::F64, word);
    if (real == kNoReg) {
      emit({.op = MOp::LoadIncoming, .def = define(&instr), .imm = word});
    } else {
      emit({.op = MOp::Move, .def = define(&instr), .a = real});
    }
  }

  void call(const Instr& instr, std::string symbol, bool collects) {
    MInstr out{.op = MOp::Call, .symbol = std::move(symbol), .clobbers = target_.callerSaved,
               .collects = collects, .position = position(instr)};
    // Arguments on the stack first: loading them could need a register that already
    // holds an argument.
    ArgPlaces places(target_);
    std::vector<std::pair<Reg, const Instr*>> inRegisters;
    for (const Instr* arg : instr.args) {
      int word = 0;
      Reg real = places.next(arg->ty == Ty::F64, word);
      if (real == kNoReg) {
        emit({.op = MOp::StoreOutgoing, .a = reg(arg), .imm = word});
      } else {
        inRegisters.push_back({real, arg});
        out.uses |= maskOf(real);
      }
    }
    out_.outgoingWords = std::max(out_.outgoingWords, places.words());
    for (auto [real, arg] : inRegisters) moveTo(real, arg);
    emit(std::move(out));
    if (instr.ty != Ty::Void && uses_[instr.id] > 0) {
      Reg result = instr.ty == Ty::F64 ? target_.floatResult : target_.intResult;
      emit({.op = MOp::Move, .def = define(&instr), .a = result});
    }
  }

  const ir::Function& source_;
  const Target& target_;
  MFunction out_;
  MBlock* block_ = nullptr;
  std::vector<int> uses_;  // by Instr::id
  std::unordered_map<const ir::Block*, int> number_;
  struct EdgeHash {
    size_t operator()(const std::pair<const ir::Block*, size_t>& edge) const {
      return std::hash<const void*>()(edge.first) * 2 + edge.second;
    }
  };
  std::unordered_map<std::pair<const ir::Block*, size_t>, int, EdgeHash> edges_;
  std::unordered_map<const Instr*, Reg> registers_;
};

}  // namespace

std::string symbolOf(const ir::Function& function) {
  // Function names are plain identifiers, except "<lambda>".
  std::string name;
  for (char c : function.name) name += c == '<' || c == '>' ? '.' : c;
  return std::format("loonie_fn_{}_{}", function.index, name);
}

MFunction select(const ir::Function& function, const Target& target) {
  return Selector(function, target).run();
}

}  // namespace loonie::native
