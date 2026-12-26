#include "native/select.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "ir/loops.h"
#include "native/layout.h"

namespace loonie::native {
namespace {

using ir::Instr;
using ir::Op;
using ir::Ty;
using runtime::Fn;

class Selector {
 public:
  Selector(const ir::Function& function, const Target& target)
      : source_(function), target_(target), loops_(function, ir::Dominators(function)) {
    out_.source = &function;
    out_.symbol = symbolOf(function);
  }

  MFunction run() {
    for (const ir::Local& local : source_.locals) {
      out_.variableIsRef.push_back(local.ty == Ty::Ref);
    }
    findUsers();
    layOutBlocks();
    for (const auto& block : source_.blocks) {
      current_ = block.get();
      block_ = &out_.blocks[number_.at(block.get())];
      addresses_.clear();
      for (const Instr* instr : block->instrs) {
        if (instr->op == Op::Phi) {
          block_->phis.push_back({define(instr), std::vector<Reg>(instr->args.size())});
        } else if (!isUnused(*instr) && !isFolded(instr)) {
          from_ = {instr->loc, instr->inlinedAt};
          bool isInput = instr->op == Op::Param || instr->op == Op::Closure;
          if (!isInput && block == source_.blocks[0]) clearVariables();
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

  // The collector looks at them even before they have a value. Runs once, as soon as the
  // parameters are safe.
  void clearVariables() {
    if (std::exchange(areCleared_, true) || out_.variableIsRef.empty()) return;
    Reg zero = newRegister(Ty::I64);
    emit({.op = MOp::MoveImm, .def = zero, .imm = 0});
    for (size_t i = 0; i < out_.variableIsRef.size(); ++i) {
      emit({.op = MOp::StoreVariable, .a = zero, .imm = static_cast<int64_t>(i)});
    }
  }

  void findUsers() {
    users_.resize(source_.instrCount());
    for (const auto& block : source_.blocks) {
      for (const Instr* instr : block->instrs) {
        for (size_t i = 0; i < instr->args.size(); ++i) {
          const Instr* arg = instr->args[i];
          users_[arg->id].push_back(instr);
        }
      }
    }
    for (const auto& block : source_.blocks) {
      for (const Instr* instr : block->instrs) {
        for (size_t i = 0; i < instr->args.size(); ++i) {
          const Instr* arg = instr->args[i];
          if (instr->op == Op::Phi) {
            if (isSharedConstant(arg, block->preds[i])) shared_.insert(arg);
          } else if (arg->isConst()) {
            shareConstant(arg, instr);
          }
        }
      }
    }
  }

  // The code of a folded comparison is at the branches that it decides, and those can be
  // in a loop that the comparison itself is not in. It is the same with a folded pair. And if a sum
  // needs the pair, so that it is not folded, a product still takes the constant itself.
  void shareConstant(const Instr* constant, const Instr* user) {
    bool isElsewhere = (isComparison(user) || user->op == Op::Pair) && isFolded(user);
    for (const Instr* next : users_[user->id]) {
      if (isElsewhere || singleFactor(*next) == user) shareConstant(constant, next);
    }
    if (!isElsewhere && isSharedConstant(constant, user->block)) shared_.insert(constant);
  }

  // Constants are loaded where they are used, which keeps registers free. One that takes
  // several instructions is loaded once in front of a loop that uses it.
  bool isSharedConstant(const Instr* instr, const ir::Block* use) const {
    return instr->isConst() && !target_.isCheap(instr->imm, instr->ty == Ty::F64) &&
           loops_.depth(use) > loops_.depth(instr->block);
  }

  // Whether this use can take the register. A constant that nobody has found worth one is loaded
  // where it is used.
  bool hasRegister(const Instr* constant, const ir::Block* use) const {
    return shared_.contains(constant) && isSharedConstant(constant, use);
  }

  bool isUnused(const Instr& instr) const {
    bool droppable = instr.has(ir::kPure | ir::kRead) || instr.op == Op::Param ||
                     instr.op == Op::Closure;
    return droppable && users_[instr.id].empty();
  }

  // Rare code, and everything that can only be reached through it. The blocks are in reverse
  // postorder, so a predecessor that comes later is at the end of a loop.
  void findRareBlocks() {
    std::unordered_set<const ir::Block*> often;
    for (const auto& block : source_.blocks) {
      bool isReached = block.get() == source_.entry() ||
                       std::ranges::any_of(block->preds, [&](const ir::Block* pred) {
                         return often.contains(pred);
                       });
      bool isRare = block->isRare || block->terminator()->op == Op::Unreachable;
      (isReached && !isRare ? often : rare_).insert(block.get());
    }
  }

  // Numbers the blocks, and puts an empty block on every edge from a block with
  // several successors to a block with several predecessors. The register allocator
  // needs a place on each edge for moves. Blocks that stay empty cost nothing: the
  // emitter jumps past them.
  //
  // Rare blocks come last, so that the others do not have to jump around them. A value is
  // still defined in front of all of its uses, as rare code can only define it for rare code.
  void layOutBlocks() {
    findRareBlocks();
    for (bool isRare : {false, true}) {
      for (const auto& block : source_.blocks) {
        if (rare_.contains(block.get()) == isRare) {
          number_[block.get()] = static_cast<int>(out_.blocks.size());
          out_.blocks.emplace_back();
        }
        if (block->succs.size() < 2) continue;
        for (size_t i = 0; i < block->succs.size(); ++i) {
          const ir::Block* succ = block->succs[i];
          if (succ->preds.size() < 2 || isRareEdge(block.get(), succ) != isRare) continue;
          edges_[{block.get(), i}] = static_cast<int>(out_.blocks.size());
          out_.blocks.emplace_back();
        }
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

  bool isRareEdge(const ir::Block* from, const ir::Block* to) const {
    return rare_.contains(from) || rare_.contains(to);
  }

  void fillPhis(const ir::Block& block) {
    MBlock& to = out_.blocks[number_.at(&block)];
    for (size_t i = 0; i < to.phis.size(); ++i) {
      const Instr& phi = *block.instrs[i];
      for (size_t p = 0; p < phi.args.size(); ++p) {
        const Instr* arg = phi.args[p];
        if (!arg->isConst() || hasRegister(arg, block.preds[p])) {
          to.phis[i].args[p] = define(arg);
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

  // They tell where a move costs the least. In rare code it costs as little as outside of all
  // loops.
  void setLoopDepths() {
    for (const auto& block : source_.blocks) {
      if (rare_.contains(block.get())) continue;
      out_.blocks[number_.at(block.get())].loopDepth = loops_.depth(block.get());
    }
    // The extra block on an edge is only in the loops that both ends are in.
    for (const auto& [edge, number] : edges_) {
      const ir::Block* to = edge.first->succs[edge.second];
      if (isRareEdge(edge.first, to)) continue;
      out_.blocks[number].loopDepth = std::min(loops_.depth(edge.first), loops_.depth(to));
    }
  }

  // --- Values ---

  Reg newRegister(Ty ty) {
    return out_.newRegister(ty == Ty::F64, ty == Ty::Ref, ir::isPair(ty) || ty == Ty::Bytes);
  }

  // The register that an instruction writes. Uses can come first, in phis.
  Reg define(const Instr* instr) {
    auto [found, isNew] = registers_.try_emplace(instr, kNoReg);
    if (isNew) {
      // The collector has no business with objects in the data section.
      bool isConstant = instr->op == Op::String || instr->op == Op::ByteString ||
                        instr->op == Op::StaticClosure || instr->op == Op::EmptyVariant;
      found->second = isConstant ? out_.newRegister(false, false) : newRegister(instr->ty);
    }
    return found->second;
  }

  Reg reg(const Instr* instr) {
    if (!instr->isConst() || hasRegister(instr, current_)) return define(instr);
    Reg temporary = newRegister(instr->ty);
    emit({.op = MOp::MoveImm, .def = temporary, .imm = instr->imm});
    return temporary;
  }

  MInstr& emit(MInstr instr) {
    block_->instrs.push_back(std::move(instr));
    block_->instrs.back().from = from_;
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

  // A comparison that only decides branches and selects becomes a part of them. Comparing twice is
  // cheaper than turning the result into a bool and testing that.
  bool isFolded(const Instr* instr) const {
    const auto& users = users_[instr->id];
    if (instr->op == Op::Mul || isSmallShift(*instr)) {
      return users.size() == 1 && innerOperand(*users[0]) == instr;
    }
    if (instr->op == Op::Add) {
      if (isInAddress(*instr)) return true;
      if (users.size() != 1 || users[0]->op != Op::Select) return false;
      int next = nextOperand(*users[0]);
      return next && users[0]->args[next] == instr;
    }
    if (instr->op == Op::Pair) {
      return std::ranges::all_of(
          users, [&](const Instr* user) { return singleFactor(*user) == instr; });
    }
    return isComparison(instr) && std::ranges::all_of(users, [&](const Instr* user) {
      return user->op == Op::Branch || (user->op == Op::Not && isFolded(user)) ||
             (user->op == Op::Select && user->args[1] != instr && user->args[2] != instr);
    });
  }

  // Whether only the addresses of items need this sum, and can add its constant themselves. On
  // x86-64 each address has room for one. On arm64 that is so only for pairs, see address().
  bool isInAddress(const Instr& sum) const {
    if (sum.op != Op::Add || !sum.args[1]->isConst()) return false;
    int64_t distance = sum.args[1]->imm;
    if (distance < -(1 << 20) || distance > (1 << 20) || users_[sum.id].empty()) return false;
    return std::ranges::all_of(users_[sum.id], [&](const Instr* user) {
      bool isAccess = user->op == Op::ItemGet || user->op == Op::ItemSet ||
                      user->op == Op::StringByte || user->op == Op::BytesGet;
      if (!isAccess) return false;
      bool isStore = user->op == Op::ItemSet;
      bool isPair = ir::isPair(isStore ? user->args[3]->ty : user->ty);
      return user->args[2] == &sum && !(isStore && user->args[3] == &sum) &&
             (isPair || target_.arch == Target::Arch::X64);
    });
  }

  // arm64 can multiply or shift one operand of an addition and similar instructions on
  // the way, and x86-64 can shift one of an addition. Returns that operand, if nothing else
  // needs its value.
  const Instr* innerOperand(const Instr& instr) const {
    bool isArm = target_.arch == Target::Arch::Arm64;
    bool isSum = instr.op == Op::Add || (isArm && instr.op == Op::Sub);
    bool isBitwise = instr.op == Op::And || instr.op == Op::Or || instr.op == Op::Xor;
    if (!isSum && !(isArm && isBitwise)) return nullptr;
    for (int i : {1, 0}) {
      const Instr* operand = instr.args[i];
      if (i == 0 && instr.op == Op::Sub) break;
      if (instr.args[1 - i]->isConst() || operand->block != instr.block) continue;
      if (users_[operand->id].size() != 1) continue;
      if (isSmallShift(*operand)) return operand;
      if (isArm && isSum && operand->op == Op::Mul && !scaleOf(*operand)) return operand;
    }
    return nullptr;
  }

  // arm64 can also add 1 to one of the two values that a select chooses from. Returns which
  // operand that is, or 0.
  int nextOperand(const Instr& select) const {
    if (target_.arch != Target::Arch::Arm64) return 0;
    for (int i : {2, 1}) {
      const Instr* operand = select.args[i];
      if (operand->op != Op::Add || operand->block != select.block) continue;
      const Instr* by = operand->args[1];
      if (by->isConst() && by->imm == 1 && users_[operand->id].size() == 1) return i;
    }
    return 0;
  }

  // arm64 can multiply both halves of a pair by one single float. Returns the operand that
  // would otherwise hold it twice.
  const Instr* singleFactor(const Instr& instr) const {
    if (target_.arch != Target::Arch::Arm64 || instr.op != Op::FMul) return nullptr;
    auto isTwice = [](const Instr* operand) {
      return operand->op == Op::Pair && operand->args[0] == operand->args[1];
    };
    if (isTwice(instr.args[0]) == isTwice(instr.args[1])) return nullptr;
    return instr.args[isTwice(instr.args[1])];
  }
  void multiply(const Instr& instr) {
    const Instr* twice = singleFactor(instr);
    if (!twice) return binary(MOp::FMul, instr);
    const Instr* other = instr.args[instr.args[0] == twice];
    emit({.op = MOp::FMul, .def = define(&instr), .a = reg(other), .b = reg(twice->args[0]),
          .isPair = true, .bIsSingle = true});
  }

  // Shifts to the left by up to 4 cost nothing on arm64, but others make the instruction
  // slower. On x86-64 no others are possible.
  int mostShifted() const { return target_.arch == Target::Arch::Arm64 ? 4 : 3; }

  bool isSmallShift(const Instr& instr) const {
    return instr.op == Op::Shl && instr.args[1]->isConst() &&
           (instr.args[1]->imm & 63) <= mostShifted();
  }

  // x * 9 is x + (x << 3), which is one instruction, too, and a faster one.
  // Returns the 3, or 0 if this is no such multiplication.
  int scaleOf(const Instr& instr) const {
    if (instr.op != Op::Mul || !instr.args[1]->isConst()) return 0;
    for (int shift = 1; shift <= mostShifted(); ++shift) {
      if (instr.args[1]->imm == (1 << shift) + 1) return shift;
    }
    return 0;
  }

  static MOp shiftOp(Op op) {
    return op == Op::Shl ? MOp::Shl : op == Op::Sar ? MOp::Sar : MOp::Shr;
  }

  bool withInnerOperand(const Instr& instr, MOp op) {
    const Instr* inner = innerOperand(instr);
    if (!inner) return false;
    const Instr* other = instr.args[instr.args[1] == inner ? 0 : 1];
    if (inner->op == Op::Mul) {
      emit({.op = op == MOp::Add ? MOp::MulAdd : MOp::MulSub, .def = define(&instr),
            .a = reg(inner->args[0]), .b = reg(inner->args[1]), .c = reg(other)});
    } else {
      emit({.op = op, .def = define(&instr), .a = reg(other), .b = reg(inner->args[0]),
            .imm = inner->args[1]->imm & 63, .bIsShifted = true});
    }
    return true;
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
    bool isPair = ir::isPair(instr.ty);
    if (!isPair && withInnerOperand(instr, op)) return;
    const Instr* a = instr.args[0];
    const Instr* b = instr.args[1];
    bool swaps = op == MOp::Add || op == MOp::Mul || op == MOp::And || op == MOp::Or ||
                 op == MOp::Xor;
    if (swaps && a->isConst()) std::swap(a, b);
    MInstr out{.op = op, .def = define(&instr), .a = reg(a), .isPair = isPair};
    if (b->isConst() && target_.fitsImmediate(op, b->imm)) {
      out.imm = b->imm;
    } else {
      out.b = reg(b);
    }
    emit(std::move(out));
  }

  void makePair(const Instr& instr) {
    const Instr *first = instr.args[0], *second = instr.args[1];
    bool isTwice = first == second;
    // To write 0 to a register for floats clears all of it.
    if (isTwice && first->isConst() && first->imm == 0) {
      emit({.op = MOp::MoveImm, .def = define(&instr)});
      return;
    }
    Reg a = reg(first);
    emit({.op = MOp::Pair, .def = define(&instr), .a = a, .b = isTwice ? a : reg(second)});
  }

  // Division, and multiplication with a 128-bit result. See Target::wide.
  void wide(MOp op, const Instr& instr) {
    const Instr* second = instr.args[1];
    MInstr out{.op = op, .divisorIsNotMinusOne = second->isConst() && second->imm != -1};
    out.b = reg(second);
    const auto& [low, high] = target_.wide;
    if (low == kNoReg) {
      out.a = reg(instr.args[0]);
      out.def = define(&instr);
      emit(std::move(out));
      return;
    }
    moveTo(low, instr.args[0]);
    out.uses = maskOf(low);
    out.clobbers = maskOf(low) | maskOf(high);
    emit(std::move(out));
    emit({.op = MOp::Move, .def = define(&instr), .a = op == MOp::Div ? low : high});
  }

  // Both processors use only the low 6 bits of a count in a register.
  void shift(const Instr& instr) {
    const Instr* count = instr.args[1];
    MInstr out{.op = shiftOp(instr.op), .def = define(&instr), .a = reg(instr.args[0])};
    if (count->isConst()) {
      out.imm = count->imm & 63;
    } else if (target_.shiftCount != kNoReg) {
      moveTo(out.b = target_.shiftCount, count);
    } else {
      out.b = reg(count);
    }
    emit(std::move(out));
  }

  void unary(MOp op, const Instr& instr) {
    Reg a = reg(instr.args[0]);
    emit({.op = op, .def = define(&instr), .a = a, .isPair = ir::isPair(instr.ty)});
  }

  // Comparisons of both halves, with the condition for ints or that for floats.
  void pairs(MOp op, const Instr& instr, Cond ofInts, Cond ofFloats) {
    Cond cond = instr.args[0]->ty == Ty::I64x2 ? ofInts : ofFloats;
    Reg a = reg(instr.args[0]), b = reg(instr.args[1]);
    emit({.op = op, .def = define(&instr), .a = a, .b = b, .isPair = true, .cond = cond});
  }

  void guard(const Instr& instr, Reg a, Cond cond, Reg b, int64_t imm, Fn fail,
             int64_t failArgument = 0) {
    emit({.op = MOp::Guard, .a = a, .b = b, .imm = imm, .cond = cond, .fail = fail,
          .failArgument = failArgument, .position = position(instr)});
  }
  // A guard that compares its operand with zero.
  void guardZero(const Instr& instr, Cond cond, Fn fail) {
    guard(instr, reg(instr.args[0]), cond, kNoReg, 0, fail);
  }

  void select(const Instr& instr) {
    switch (instr.op) {
      case Op::Param: return parameter(instr);
      case Op::Const:
        if (shared_.contains(&instr)) {
          emit({.op = MOp::MoveImm, .def = define(&instr), .imm = instr.imm});
        }
        return;
      case Op::String:
        emit({.op = MOp::Address, .def = define(&instr),
              .symbol = std::format("loonie_string_{}", instr.imm)});
        return;
      case Op::StaticClosure:
        emit({.op = MOp::Address, .def = define(&instr),
              .symbol = std::format("loonie_closure_{}", instr.imm)});
        return;
      case Op::EmptyVariant:
        emit({.op = MOp::Address, .def = define(&instr),
              .symbol = std::format("loonie_empty_variant_{}", instr.imm)});
        return;
      case Op::Closure:
        emit({.op = MOp::Move, .def = define(&instr), .a = target_.closure});
        return;
      case Op::Add: return binary(MOp::Add, instr);
      case Op::Sub: return binary(MOp::Sub, instr);
      case Op::Mul:
        if (int shift = scaleOf(instr)) {
          Reg x = reg(instr.args[0]);
          emit({.op = MOp::Add, .def = define(&instr), .a = x, .b = x, .imm = shift,
                .bIsShifted = true});
          return;
        }
        return binary(MOp::Mul, instr);
      case Op::Div: return wide(MOp::Div, instr);
      case Op::Mod: return wide(MOp::Mod, instr);
      case Op::MulHigh: return wide(MOp::MulHigh, instr);
      case Op::And: return binary(MOp::And, instr);
      case Op::Or: return binary(MOp::Or, instr);
      case Op::Xor: return binary(MOp::Xor, instr);
      case Op::Shl: return shift(instr);
      case Op::Sar: return shift(instr);
      case Op::Shr: return shift(instr);
      case Op::FAdd: return binary(MOp::FAdd, instr);
      case Op::FSub: return binary(MOp::FSub, instr);
      case Op::FMul: return multiply(instr);
      case Op::FDiv: return binary(MOp::FDiv, instr);
      case Op::Neg: return unary(MOp::Neg, instr);
      case Op::FNeg: return unary(MOp::FNeg, instr);
      case Op::FSqrt: return unary(MOp::FSqrt, instr);
      case Op::Pair: return makePair(instr);
      case Op::Half: {
        MOp first = instr.ty == Ty::F64 ? MOp::Move : MOp::FloatBits;
        return unary(instr.imm == 0 ? first : MOp::SecondHalf, instr);
      }
      case Op::AddHalves: return unary(MOp::AddHalves, instr);
      case Op::PairLt: return pairs(MOp::PairCompare, instr, Cond::Less, Cond::FLess);
      case Op::PairLe: return pairs(MOp::PairCompare, instr, Cond::LessEqual, Cond::FLessEqual);
      case Op::PairEq: return pairs(MOp::PairCompare, instr, Cond::Equal, Cond::FEqual);
      case Op::PairMax: return pairs(MOp::PairMax, instr, Cond::Less, Cond::FLess);
      case Op::PairMin: return pairs(MOp::PairMin, instr, Cond::Less, Cond::FLess);
      case Op::PairSelect: {
        Reg mask = reg(instr.args[0]), yes = reg(instr.args[1]), no = reg(instr.args[2]);
        if (target_.arch == Target::Arch::Arm64) {
          emit({.op = MOp::PairSelect, .def = define(&instr), .a = mask, .b = yes, .c = no,
                .isPair = true});
          return;
        }
        // Flips the bits of `no` that are different in `yes`, but only where the mask is set.
        Reg change = newRegister(instr.ty), flips = newRegister(instr.ty);
        emit({.op = MOp::Xor, .def = change, .a = yes, .b = no, .isPair = true});
        emit({.op = MOp::And, .def = flips, .a = change, .b = mask, .isPair = true});
        emit({.op = MOp::Xor, .def = define(&instr), .a = flips, .b = no, .isPair = true});
        return;
      }
      case Op::BytesGet: {
        MInstr out{.op = MOp::LoadBytes, .def = define(&instr)};
        item(out, instr);
        emit(std::move(out));
        return;
      }
      case Op::BytesOf: return unary(MOp::BytesOf, instr);
      case Op::BytesEq: return binary(MOp::BytesEq, instr);
      case Op::BytesLe: return binary(MOp::BytesLe, instr);
      case Op::BytesAnd: return binary(MOp::BytesAnd, instr);
      case Op::BytesOr: return binary(MOp::BytesOr, instr);
      case Op::BytesNot: return unary(MOp::BytesNot, instr);
      case Op::BytesCount: return unary(MOp::BytesCount, instr);
      case Op::IntToFloat: return unary(MOp::IntToFloat, instr);
      case Op::FloatToInt: return unary(MOp::FloatToInt, instr);
      case Op::FloatBits: return unary(MOp::FloatBits, instr);
      case Op::NewStruct: return newStruct(instr);
      case Op::NewArray: return newArray(instr);
      case Op::NewClosure: return newClosure(instr);
      case Op::NewCell: return newCell(instr);
      case Op::EnumNumber: return load(instr, layout::kStructFields);
      case Op::FieldGet:
      case Op::EnumGet: return load(instr, layout::kStructFields + instr.imm * layout::kWord);
      case Op::FieldSet:
        return store(reg(instr.args[0]), layout::kStructFields + instr.imm * layout::kWord,
                     instr.args[1]);
      case Op::Capture: return load(instr, layout::kClosureCaptures + instr.imm * layout::kWord);
      case Op::CellGet: return load(instr, layout::kCellValue);
      case Op::CellSet: return store(reg(instr.args[0]), layout::kCellValue, instr.args[1]);
      case Op::StringLen: return load(instr, layout::kStringLength);
      case Op::StringData: return load(instr, layout::kStringData);
      case Op::ByteString: {
        Reg strings = out_.newRegister(false);
        Reg offset = out_.newRegister(false);
        emit({.op = MOp::Address, .def = strings, .symbol = "loonie_byte_strings"});
        emit({.op = MOp::Shl, .def = offset, .a = reg(instr.args[0]),
              .imm = std::countr_zero(static_cast<uint64_t>(layout::kStringSize))});
        emit({.op = MOp::Add, .def = define(&instr), .a = strings, .b = offset});
        return;
      }
      case Op::BufferData:
        emit({.op = MOp::Add, .def = define(&instr), .a = reg(instr.args[0]),
              .imm = layout::kBufferBytes});
        return;
      case Op::BufferCapacity: return load(instr, layout::kBufferCapacity);
      case Op::StringPut: {
        MInstr out{.op = MOp::StoreByte};
        item(out, instr);
        content(out, instr.args[3]);
        emit(std::move(out));
        return;
      }
      case Op::ArrayLen: return load(instr, layout::kArraySize);
      case Op::ArrayCapacity: return load(instr, layout::kArrayCapacity);
      case Op::ArrayData: return load(instr, layout::kArrayItems);
      case Op::ArraySetLen: return store(reg(instr.args[0]), layout::kArraySize, instr.args[1]);
      case Op::StringByte:
      case Op::ItemGet: {
        bool isByte = instr.op == Op::StringByte || instr.type->itemKind() == ItemKind::Byte;
        MInstr out{.op = isByte ? MOp::LoadByte : MOp::Load, .def = define(&instr),
                   .isPair = ir::isPair(instr.ty)};
        item(out, instr);
        emit(std::move(out));
        return;
      }
      case Op::ItemSet: {
        bool isByte = instr.type->itemKind() == ItemKind::Byte;
        MInstr out{.op = isByte ? MOp::StoreByte : MOp::Store,
                   .isPair = ir::isPair(instr.args[3]->ty)};
        item(out, instr);
        content(out, instr.args[3]);
        emit(std::move(out));
        return;
      }
      case Op::GlobalGet:
        emit({.op = MOp::LoadStatic, .def = define(&instr),
              .imm = global(instr, layout::kGlobalValue), .symbol = "loonie_globals"});
        return;
      case Op::GlobalSet:
      case Op::GlobalInit:
        emit({.op = MOp::StoreStatic, .a = reg(instr.args[0]),
              .imm = global(instr, layout::kGlobalValue), .symbol = "loonie_globals"});
        if (instr.op == Op::GlobalInit) {
          emit({.op = MOp::StoreStatic, .a = number(1),
                .imm = global(instr, layout::kGlobalIsSet), .symbol = "loonie_globals"});
        }
        return;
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
      case Op::CheckNonZero: return guardZero(instr, Cond::NotEqual, Fn::FailZero);
      case Op::CheckChar:
        return guard(instr, reg(instr.args[0]), Cond::Below, kNoReg, 256, Fn::FailChar);
      case Op::CheckNotEmpty: return guardZero(instr, Cond::NotEqual, Fn::FailEmpty);
      case Op::CheckIndex: {
        // Compared without a sign, a negative index is a huge one.
        Reg index = reg(instr.args[0]);
        return guard(instr, index, Cond::Below, reg(instr.args[1]), 0,
                     instr.imm ? Fn::FailStringIndex : Fn::FailIndex);
      }
      case Op::CheckGlobal:
      case Op::CheckGlobalSet: {
        Reg isSet = out_.newRegister(false);
        emit({.op = MOp::LoadStatic, .def = isSet, .imm = global(instr, layout::kGlobalIsSet),
              .symbol = "loonie_globals"});
        return guard(instr, isSet, Cond::NotEqual, kNoReg, 0,
                     instr.op == Op::CheckGlobal ? Fn::FailGlobal : Fn::FailGlobalSet, instr.imm);
      }
      case Op::CheckFits: {
        // -2^63 <= x < 2^63, and not NaN.
        Reg low = out_.newRegister(true);
        Reg high = out_.newRegister(true);
        emit({.op = MOp::MoveImm, .def = low, .imm = std::bit_cast<int64_t>(-0x1p63)});
        emit({.op = MOp::MoveImm, .def = high, .imm = std::bit_cast<int64_t>(0x1p63)});
        Reg value = reg(instr.args[0]);
        guard(instr, value, Cond::FLess, high, 0, Fn::FailFits);
        // `low <= value` would put the value second, but the failure needs it first.
        return guard(instr, value, Cond::FNotLess, low, 0, Fn::FailFits);
      }
      case Op::Call: {
        const ir::Function& callee = *source_.module->functions[instr.imm];
        return call(instr, {.op = MOp::Call, .symbol = symbolOf(callee), .collects = true},
                    instr.args);
      }
      case Op::Runtime: {
        const runtime::FnInfo& fn = runtime::info(static_cast<Fn>(instr.imm));
        MInstr out{.op = MOp::Call, .symbol = std::string(fn.symbol), .collects = fn.mayCollect()};
        for (const Instr* arg : instr.args) {
          if (fn.mayCollect() && arg->ty == Ty::Ref && !arg->isConst()) {
            out.keepAlive.push_back(reg(arg));
          }
        }
        return call(instr, std::move(out), instr.args);
      }
      case Op::CallClosure: {
        MInstr out{.op = MOp::Call, .a = out_.newRegister(false), .collects = true};
        Reg closure = reg(instr.args[0]);
        emit({.op = MOp::Load, .def = out.a, .a = closure, .imm = layout::kClosureCode});
        out.uses = maskOf(target_.closure);
        return call(instr, std::move(out), {instr.args.begin() + 1, instr.args.end()},
                    instr.args[0]);
      }
      case Op::Jump:
        emit({.op = MOp::Jump, .target = block_->succs[0]});
        return;
      case Op::Select: {
        MInstr out{.op = MOp::Select};
        compare(out, instr.args[0]);
        const Instr* yes = instr.args[1];
        const Instr* no = instr.args[2];
        if (int next = nextOperand(instr)) {
          if (next == 1) {
            std::swap(yes, no);
            out.cond = negate(out.cond);
          }
          no = no->args[0];
          out.takesNext = true;
        }
        out.c = reg(yes);
        out.d = reg(no);
        out.def = define(&instr);
        emit(std::move(out));
        return;
      }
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
      case Op::LocalSet:  // still there for debuggers
        emit({.op = MOp::StoreVariable, .a = reg(instr.args[0]), .imm = instr.imm});
        return;
      case Op::Phi:
      case Op::Payload:  // bypassed, like the checks
      case Op::LocalGet: break;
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

  // Completes and emits a call. `out` says what to call.
  void call(const Instr& instr, MInstr out, const std::vector<Instr*>& args,
            const Instr* closure = nullptr) {
    out.clobbers = target_.callerSaved;
    out.position = position(instr);
    // Arguments on the stack first: loading them could need a register that already
    // holds an argument.
    ArgPlaces places(target_);
    std::vector<std::pair<Reg, const Instr*>> inRegisters;
    for (const Instr* arg : args) {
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
    if (closure) moveTo(target_.closure, closure);
    emit(std::move(out));
    if (instr.ty != Ty::Void && !users_[instr.id].empty()) {
      Reg result = instr.ty == Ty::F64 ? target_.floatResult : target_.intResult;
      emit({.op = MOp::Move, .def = define(&instr), .a = result});
    }
  }

  // --- Memory ---

  Reg number(int64_t n) {
    Reg temporary = out_.newRegister(false);
    emit({.op = MOp::MoveImm, .def = temporary, .imm = n});
    return temporary;
  }

  void load(const Instr& instr, int64_t offset) {
    Reg object = reg(instr.args[0]);
    emit({.op = MOp::Load, .def = define(&instr), .a = object, .imm = offset,
          .isPair = ir::isPair(instr.ty)});
  }
  void store(Reg object, int64_t offset, const Instr* value, MOp op = MOp::Store) {
    MInstr out{.op = op, .a = object, .imm = offset, .isPair = value->ty == Ty::F64x2};
    content(out, value);
    emit(std::move(out));
  }
  // What a store writes.
  void content(MInstr& out, const Instr* value) {
    if (value->isConst() && target_.canStore(value->imm)) {
      out.constant = value->imm;
    } else {
      out.c = reg(value);
    }
  }

  // The address of an item, from the operands (array or string, data, index). The parts of the
  // index that are known all go into one number, and `out.imm` is set in one place only. What is
  // left out here is no error, but another item.
  void item(MInstr& out, const Instr& instr) {
    const Instr* index = instr.args[2];
    bool isByte = out.op != MOp::Load && out.op != MOp::Store;
    int64_t size = isByte ? 1 : layout::kWord;
    int64_t known = 0;  // in items
    if (isInAddress(*index)) {
      known = index->args[1]->imm;
      index = index->args[0];
    }
    // A late pass can leave a sum of two constants.
    constexpr int64_t kFar = 1 << 20;
    if (index->isConst() && -kFar < index->imm && index->imm < kFar &&
        target_.fitsImmediate(out.op, (known + index->imm) * size)) {
      known += index->imm;
      index = nullptr;
    }
    out.a = reg(instr.args[1]);
    if (index && out.isPair && target_.arch == Target::Arch::Arm64) {
      out.a = address(instr.args[1], index);
    } else if (index) {
      out.b = reg(index);
    }
    out.imm = known * size;
    out.keepAlive.push_back(reg(instr.args[0]));
  }

  // Where an item is. With an index in a register, arm64 has no room for a constant in a load,
  // so the block computes this once for all items that are near.
  Reg address(const Instr* data, const Instr* index) {
    auto [found, isNew] = addresses_.try_emplace({data, index}, kNoReg);
    if (isNew) {
      found->second = out_.newRegister(false);
      emit({.op = MOp::Add, .def = found->second, .a = reg(data), .b = reg(index), .imm = 3,
            .bIsShifted = true});
    }
    return found->second;
  }

  static int64_t global(const Instr& instr, int64_t offset) {
    return instr.imm * layout::kGlobalSize + offset;
  }

  // --- New objects ---
  //
  // They are filled in at once, so the collector never sees one that is not complete.

  void newStruct(const Instr& instr) {
    Reg object = allocate(instr, layout::kStructFields, layout::kStructHeader);
    Reg type = out_.newRegister(false);
    emit({.op = MOp::LoadStatic, .def = type, .imm = instr.imm * layout::kWord,
          .symbol = "loonie_type_pointers"});
    emit({.op = MOp::Store, .a = object, .c = type, .imm = layout::kStructType});
    fill(object, layout::kStructFields, instr.args);
  }

  void newClosure(const Instr& instr) {
    Reg object = allocate(instr, layout::kClosureCaptures, layout::kClosureHeader);
    storeAddress(object, layout::kClosureCode, symbolOf(*source_.module->functions[instr.imm]));
    storeAddress(object, layout::kClosureShape, std::format("loonie_shape_{}", instr.imm));
    fill(object, layout::kClosureCaptures, instr.args);
  }

  void newCell(const Instr& instr) {
    ItemKind kind = instr.args[0]->ty == Ty::Ref ? ItemKind::Ref : ItemKind::Word;
    fill(allocate(instr, layout::kCellValue, header(layout::kCellHeader, kind)),
         layout::kCellValue, instr.args);
  }

  void newArray(const Instr& instr) {
    ItemKind kind = instr.type->element->itemKind();
    int64_t length = std::ssize(instr.args);
    int64_t itemSize = kind == ItemKind::Byte ? 1 : layout::kWord;
    MOp op = kind == ItemKind::Byte ? MOp::StoreByte : MOp::Store;
    int64_t bytes = layout::cellSize(length * itemSize);  // so there may be room for a few more
    if (layout::kArrayBehind + bytes > layout::kLargestCell) {
      Reg object = newObject(instr, Fn::NewArray, length, static_cast<int64_t>(kind));
      Reg items = out_.newRegister(false);
      emit({.op = MOp::Load, .def = items, .a = object, .imm = layout::kArrayItems});
      return fill(items, 0, instr.args, op);
    }
    Reg object =
        allocateBytes(instr, layout::kArrayBehind + bytes, header(layout::kArrayHeader, kind));
    if (length == 0) {
      storeNumber(object, layout::kArrayItems, 0);
    } else {
      Reg items = out_.newRegister(false);
      emit({.op = MOp::Add, .def = items, .a = object, .imm = layout::kArrayBehind});
      emit({.op = MOp::Store, .a = object, .c = items, .imm = layout::kArrayItems});
    }
    storeNumber(object, layout::kArraySize, length);
    storeNumber(object, layout::kArrayCapacity, bytes / itemSize);
    fill(object, layout::kArrayBehind, instr.args, op);
  }

  static int64_t header(int64_t kind, ItemKind items) {
    return kind | static_cast<int64_t>(items) * layout::kItemKind;
  }

  // An object with `offset` bytes of its own and one word for each argument.
  Reg allocate(const Instr& instr, int64_t offset, int64_t header) {
    return allocateBytes(instr, offset + std::ssize(instr.args) * layout::kWord, header);
  }
  Reg allocateBytes(const Instr& instr, int64_t bytes, int64_t header) {
    if (bytes > layout::kLargestCell) return newObject(instr, Fn::Allocate, bytes, header);
    emit({.op = MOp::Allocate, .imm = bytes, .constant = header, .clobbers = target_.callerSaved,
          .collects = true, .position = position(instr)});
    return result(instr);
  }

  Reg newObject(const Instr& instr, Fn fn, int64_t first, int64_t second) {
    emit({.op = MOp::MoveImm, .def = target_.intArgs[0], .imm = first});
    emit({.op = MOp::MoveImm, .def = target_.intArgs[1], .imm = second});
    emit({.op = MOp::Call, .symbol = std::string(runtime::info(fn).symbol),
          .uses = maskOf(target_.intArgs[0]) | maskOf(target_.intArgs[1]),
          .clobbers = target_.callerSaved, .collects = true, .position = position(instr)});
    return result(instr);
  }
  Reg result(const Instr& instr) {
    emit({.op = MOp::Move, .def = define(&instr), .a = target_.intResult});
    return define(&instr);
  }

  void storeNumber(Reg object, int64_t offset, int64_t n) {
    MInstr out{.op = MOp::Store, .a = object, .imm = offset};
    if (target_.canStore(n)) {
      out.constant = n;
    } else {
      out.c = number(n);
    }
    emit(std::move(out));
  }

  void storeAddress(Reg object, int64_t offset, std::string symbol) {
    Reg address = out_.newRegister(false);
    emit({.op = MOp::Address, .def = address, .symbol = std::move(symbol)});
    emit({.op = MOp::Store, .a = object, .c = address, .imm = offset});
  }

  void fill(Reg object, int64_t offset, const std::vector<Instr*>& values,
            MOp op = MOp::Store) {
    int64_t size = op == MOp::StoreByte ? 1 : layout::kWord;
    for (size_t i = 0; i < values.size(); ++i) {
      int64_t at = offset + static_cast<int64_t>(i) * size;
      if (target_.fitsImmediate(op, at)) {
        store(object, at, values[i], op);
      } else {  // a very long array literal or closure
        emit({.op = op, .a = object, .b = number(at / size), .c = reg(values[i])});
      }
    }
  }

  const ir::Function& source_;
  const Target& target_;
  MFunction out_;
  ir::Loops loops_;
  const ir::Block* current_ = nullptr;
  MBlock* block_ = nullptr;
  Position from_;  // of the instruction that is being selected
  bool areCleared_ = false;  // see clearVariables()
  std::vector<std::vector<const Instr*>> users_;  // by Instr::id
  std::unordered_set<const Instr*> shared_;       // constants that get a register
  std::unordered_set<const ir::Block*> rare_;
  std::unordered_map<const ir::Block*, int> number_;
  struct EdgeHash {
    size_t operator()(const std::pair<const ir::Block*, size_t>& edge) const {
      return std::hash<const void*>()(edge.first) * 2 + edge.second;
    }
  };
  std::unordered_map<std::pair<const ir::Block*, size_t>, int, EdgeHash> edges_;
  std::unordered_map<const Instr*, Reg> registers_;
  std::map<std::pair<const Instr*, const Instr*>, Reg> addresses_;  // see address()
};

}  // namespace

std::string symbolOf(const ir::Function& function) {
  // Copies of generic functions have names like "map<int, [string]>", and a lambda is "<lambda>".
  std::string name;
  for (char c : function.name) {
    name += std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '.';
  }
  return std::format("loonie_fn_{}_{}", function.index, name);
}

MFunction select(const ir::Function& function, const Target& target) {
  return Selector(function, target).run();
}

}  // namespace loonie::native
