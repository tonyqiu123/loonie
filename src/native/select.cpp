#include "native/select.h"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <unordered_map>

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
        } else if (!isUnused(*instr) && !isFolded(instr)) {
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

  bool isUnused(const Instr& instr) const {
    bool droppable = instr.has(ir::kPure | ir::kRead) || instr.op == Op::Param ||
                     instr.op == Op::Closure;
    return droppable && uses_[instr.id] == 0;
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
    if (isNew) {
      // The collector has no business with objects in the data section.
      bool isRef = instr->ty == Ty::Ref && instr->op != Op::String && instr->op != Op::StaticClosure;
      found->second = out_.newRegister(instr->ty == Ty::F64, isRef);
    }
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

  void divide(MOp op, const Instr& instr) {
    const Instr* divisor = instr.args[1];
    MInstr out{.op = op, .divisorIsNotMinusOne = divisor->isConst() && divisor->imm != -1};
    out.b = reg(divisor);
    const auto& [dividend, remainder] = target_.division;
    if (dividend == kNoReg) {
      out.a = reg(instr.args[0]);
      out.def = define(&instr);
      emit(std::move(out));
      return;
    }
    moveTo(dividend, instr.args[0]);
    out.uses = maskOf(dividend);
    out.clobbers = maskOf(dividend) | maskOf(remainder);
    emit(std::move(out));
    emit({.op = MOp::Move, .def = define(&instr), .a = op == MOp::Div ? dividend : remainder});
  }

  // Both processors use only the low 6 bits of a count in a register.
  void shift(MOp op, const Instr& instr) {
    const Instr* count = instr.args[1];
    MInstr out{.op = op, .def = define(&instr), .a = reg(instr.args[0])};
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
    emit({.op = op, .def = define(&instr), .a = a});
  }

  void guard(const Instr& instr, Reg a, Cond cond, Reg b, int64_t imm, Fn fail,
             int64_t failArgument = 0) {
    emit({.op = MOp::Guard, .a = a, .b = b, .imm = imm, .cond = cond, .fail = fail,
          .failArgument = failArgument, .position = position(instr)});
  }
  // A guard that compares its operand with zero.
  void guardZero(const Instr& instr, Cond cond, Fn fail) {
    guard(instr, reg(instr.args[0]), cond, kNoReg, 0, fail);
    passThrough(instr);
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
      case Op::StaticClosure:
        emit({.op = MOp::Address, .def = define(&instr),
              .symbol = std::format("loonie_closure_{}", instr.imm)});
        return;
      case Op::Closure:
        emit({.op = MOp::Move, .def = define(&instr), .a = target_.closure});
        return;
      case Op::Add: return binary(MOp::Add, instr);
      case Op::Sub: return binary(MOp::Sub, instr);
      case Op::Mul: return binary(MOp::Mul, instr);
      case Op::Div: return divide(MOp::Div, instr);
      case Op::Mod: return divide(MOp::Mod, instr);
      case Op::And: return binary(MOp::And, instr);
      case Op::Or: return binary(MOp::Or, instr);
      case Op::Xor: return binary(MOp::Xor, instr);
      case Op::Shl: return shift(MOp::Shl, instr);
      case Op::Sar: return shift(MOp::Sar, instr);
      case Op::Shr: return shift(MOp::Shr, instr);
      case Op::FAdd: return binary(MOp::FAdd, instr);
      case Op::FSub: return binary(MOp::FSub, instr);
      case Op::FMul: return binary(MOp::FMul, instr);
      case Op::FDiv: return binary(MOp::FDiv, instr);
      case Op::Neg: return unary(MOp::Neg, instr);
      case Op::FNeg: return unary(MOp::FNeg, instr);
      case Op::FSqrt: return unary(MOp::FSqrt, instr);
      case Op::IntToFloat: return unary(MOp::IntToFloat, instr);
      case Op::FloatToInt: return unary(MOp::FloatToInt, instr);
      case Op::FloatBits: return unary(MOp::FloatBits, instr);
      case Op::NewStruct:
      case Op::NewArray:
      case Op::NewClosure:
      case Op::NewCell: return create(instr);
      case Op::FieldGet: return load(instr, layout::kStructFields + instr.imm * layout::kWord);
      case Op::FieldSet:
        return store(reg(instr.args[0]), layout::kStructFields + instr.imm * layout::kWord,
                     instr.args[1]);
      case Op::Capture: return load(instr, layout::kClosureCaptures + instr.imm * layout::kWord);
      case Op::CellGet: return load(instr, layout::kCellValue);
      case Op::CellSet: return store(reg(instr.args[0]), layout::kCellValue, instr.args[1]);
      case Op::StringLen: return load(instr, layout::kStringLength);
      case Op::StringData: return load(instr, layout::kStringData);
      case Op::StringByte:
        emit({.op = MOp::LoadByte, .def = define(&instr), .a = reg(instr.args[1]),
              .b = reg(instr.args[2]), .keepAlive = {reg(instr.args[0])}});
        return;
      case Op::ArrayLen: return load(instr, layout::kArraySize);
      case Op::ArrayCapacity: return load(instr, layout::kArrayCapacity);
      case Op::ArrayData: return load(instr, layout::kArrayItems);
      case Op::ArraySetLen: return store(reg(instr.args[0]), layout::kArraySize, instr.args[1]);
      case Op::ItemGet: {
        MInstr out{.op = MOp::Load, .def = define(&instr)};
        item(out, instr);
        emit(std::move(out));
        return;
      }
      case Op::ItemSet: {
        MInstr out{.op = MOp::Store};
        item(out, instr);
        out.c = reg(instr.args[3]);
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
        guard(instr, reg(instr.args[0]), Cond::Below, kNoReg, 256, Fn::FailChar);
        return passThrough(instr);
      case Op::CheckNotEmpty: return guardZero(instr, Cond::NotEqual, Fn::FailEmpty);
      case Op::CheckNotNil:
        return guardZero(instr, Cond::NotEqual, instr.imm ? Fn::FailWriteNil : Fn::FailReadNil);
      case Op::CheckIndex: {
        // Compared without a sign, a negative index is a huge one.
        Reg index = reg(instr.args[0]);
        guard(instr, index, Cond::Below, reg(instr.args[1]), 0,
              instr.imm ? Fn::FailStringIndex : Fn::FailIndex);
        return passThrough(instr);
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
        guard(instr, value, Cond::FNotLess, low, 0, Fn::FailFits);
        return passThrough(instr);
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
    if (instr.ty != Ty::Void && uses_[instr.id] > 0) {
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
    emit({.op = MOp::Load, .def = define(&instr), .a = object, .imm = offset});
  }
  void store(Reg object, int64_t offset, const Instr* value) {
    emit({.op = MOp::Store, .a = object, .c = reg(value), .imm = offset});
  }

  // The address of an array item, from the operands (array, data, index).
  void item(MInstr& out, const Instr& instr) {
    const Instr* index = instr.args[2];
    out.a = reg(instr.args[1]);
    if (index->isConst() && index->imm < (1 << 20) &&
        target_.fitsImmediate(out.op, index->imm * layout::kWord)) {
      out.imm = index->imm * layout::kWord;
    } else {
      out.b = reg(index);
    }
    out.keepAlive.push_back(reg(instr.args[0]));
  }

  static int64_t global(const Instr& instr, int64_t offset) {
    return instr.imm * layout::kGlobalSize + offset;
  }

  // Makes an object and fills it in. Nothing can collect garbage between the two.
  void create(const Instr& instr) {
    Fn fn = Fn::NewCell;
    std::vector<int64_t> numbers;
    int64_t offset = 0;
    switch (instr.op) {
      case Op::NewStruct:
        fn = Fn::NewStruct;
        numbers = {instr.imm};
        offset = layout::kStructFields;
        break;
      case Op::NewArray:
        fn = Fn::NewArray;
        numbers = {static_cast<int64_t>(instr.args.size()), instr.type->element->isRef()};
        break;
      case Op::NewClosure:
        fn = Fn::NewClosure;
        emit({.op = MOp::Address, .def = target_.intArgs[0],
              .symbol = std::format("loonie_closure_{}", instr.imm)});
        offset = layout::kClosureCaptures;
        break;
      default:
        numbers = {instr.args[0]->ty == Ty::Ref};
        offset = layout::kCellValue;
        break;
    }
    MInstr call{.op = MOp::Call, .symbol = std::string(runtime::info(fn).symbol),
                .uses = maskOf(target_.intArgs[0]), .clobbers = target_.callerSaved,
                .collects = true, .position = position(instr)};
    for (size_t i = 0; i < numbers.size(); ++i) {
      emit({.op = MOp::MoveImm, .def = target_.intArgs[i], .imm = numbers[i]});
      call.uses |= maskOf(target_.intArgs[i]);
    }
    emit(std::move(call));
    Reg object = define(&instr);
    emit({.op = MOp::Move, .def = object, .a = target_.intResult});
    if (instr.op == Op::NewArray && !instr.args.empty()) {
      Reg items = out_.newRegister(false);
      emit({.op = MOp::Load, .def = items, .a = object, .imm = layout::kArrayItems});
      object = items;
    }
    for (size_t i = 0; i < instr.args.size(); ++i) {
      int64_t at = offset + static_cast<int64_t>(i) * layout::kWord;
      if (target_.fitsImmediate(MOp::Store, at)) {
        store(object, at, instr.args[i]);
      } else {  // a very long array literal
        Reg index = number(static_cast<int64_t>(i));
        emit({.op = MOp::Store, .a = object, .b = index, .c = reg(instr.args[i])});
      }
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
  // Copies of generic functions have names like "map<int, [string]>", and a lambda is "<lambda>".
  std::string name;
  for (char c : function.name) name += std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '.';
  return std::format("loonie_fn_{}_{}", function.index, name);
}

MFunction select(const ir::Function& function, const Target& target) {
  return Selector(function, target).run();
}

}  // namespace loonie::native
