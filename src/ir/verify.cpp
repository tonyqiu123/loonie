// The IR verifier. It runs after every pass in debug builds and in the tests, so a
// broken pass is caught where it happens and not three passes later.
#include <algorithm>
#include <format>
#include <unordered_map>

#include "ir/dominators.h"
#include "ir/ir.h"
#include "runtime/abi.h"

namespace loonie::ir {
namespace {

// Types of the operands and the result, written like in runtime/abi.h: i = I64,
// f = F64, b = Bool, r = Ref, v = Void, ? = any. p is a pair of floats, and F is one or the
// other, but the same everywhere. A result of 0 means that other rules apply.
struct Signature {
  std::string_view args;
  char result;
};

Signature signature(Op op) {
  switch (op) {
    case Op::Add:
    case Op::Sub:
    case Op::And:
    case Op::Or:
    case Op::Xor: return {"II", 'I'};
    case Op::Mul:
    case Op::Div:
    case Op::Mod:
    case Op::MulHigh:
    case Op::Shl:
    case Op::Sar:
    case Op::Shr: return {"ii", 'i'};
    case Op::Neg:
    case Op::CheckChar:
    case Op::CheckNonZero: return {"i", 'i'};
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FDiv: return {"FF", 'F'};
    case Op::FNeg:
    case Op::FSqrt: return {"F", 'F'};
    case Op::PairLt:
    case Op::PairLe:
    case Op::PairEq: return {"PP", 'm'};
    case Op::PairSelect: return {"mPP", 'P'};
    case Op::PairMax:
    case Op::PairMin: return {"PP", 'P'};
    case Op::BytesGet: return {"rii", 'B'};
    case Op::BytesOf: return {"i", 'B'};
    case Op::BytesEq:
    case Op::BytesLe:
    case Op::BytesAnd:
    case Op::BytesOr: return {"BB", 'B'};
    case Op::BytesNot: return {"B", 'B'};
    case Op::BytesCount: return {"B", 'i'};
    case Op::CheckFits: return {"f", 'f'};
    case Op::Lt:
    case Op::Le: return {"ii", 'b'};
    case Op::FLt:
    case Op::FLe:
    case Op::FEq: return {"ff", 'b'};
    case Op::Not: return {"b", 'b'};
    case Op::Select: return {"b??", '?'};
    case Op::IntToFloat: return {"i", 'f'};
    case Op::FloatToInt: return {"f", 'i'};
    case Op::Branch: return {"b", 'v'};
    case Op::FloatBits: return {"f", 'i'};
    case Op::StaticClosure:
    case Op::Closure: return {"", 'r'};
    case Op::EmptyVariant:
    case Op::ByteString: return {"i", 'r'};
    case Op::NewCell: return {"?", 'r'};
    case Op::Payload:
    case Op::FieldGet:
    case Op::EnumGet:
    case Op::Capture:
    case Op::CellGet: return {"r", '?'};
    case Op::FieldSet:
    case Op::CellSet: return {"r?", 'v'};
    case Op::EnumNumber:
    case Op::StringLen:
    case Op::StringData:
    case Op::BufferData:
    case Op::BufferCapacity:
    case Op::ArrayLen:
    case Op::ArrayCapacity:
    case Op::ArrayData: return {"r", 'i'};
    case Op::ArraySetLen: return {"ri", 'v'};
    case Op::CheckIndex: return {"ii", 'i'};
    case Op::CheckNotEmpty: return {"i", 'i'};
    case Op::StringByte: return {"rii", 'i'};
    case Op::StringPut: return {"riii", 'r'};
    case Op::ItemGet: return {"rii", '?'};
    case Op::ItemSet: return {"rii?", 'v'};
    case Op::CheckGlobal:
    case Op::CheckGlobalSet: return {"", 'v'};
    case Op::GlobalGet: return {"", '?'};
    case Op::GlobalSet:
    case Op::GlobalInit: return {"?", 'v'};
    default: return {"", '\0'};
  }
}

Ty pairOf(Ty ty) {
  return ty == Ty::F64 ? Ty::F64x2 : ty == Ty::I64 ? Ty::I64x2 : Ty::Void;
}

bool matches(char code, Ty ty) {
  switch (code) {
    case 'i': return ty == Ty::I64;
    case 'f': return ty == Ty::F64;
    case 'P': return ir::isPair(ty);
    case 'm': return ty == Ty::I64x2;
    case 'F': return ty == Ty::F64 || ty == Ty::F64x2;
    case 'I': return ty == Ty::I64 || ty == Ty::I64x2;
    case 'B': return ty == Ty::Bytes;
    case 'b': return ty == Ty::Bool;
    case 'r': return ty == Ty::Ref;
    case 'v': return ty == Ty::Void;
    default: return true;
  }
}

class Verifier {
 public:
  explicit Verifier(const Function& function) : function_(function) {}

  std::string run() {
    for (const auto& block : function_.blocks) checkShape(*block);
    if (problem_.empty()) checkDominance();
    return problem_;
  }

 private:
  void fail(const Block& block, const Instr* instr, std::string_view what) {
    if (!problem_.empty()) return;
    problem_ = std::format("{}, b{}{}: {}", function_.name, block.id,
                           instr ? std::format(", %{} {}", instr->id, name(instr->op)) : "", what);
  }

  void checkShape(const Block& block) {
    if (block.instrs.empty()) return fail(block, nullptr, "the block is empty");
    if (&block == function_.entry() && !block.preds.empty()) {
      fail(block, nullptr, "the entry has a predecessor");
    }
    for (const Block* succ : block.succs) {
      if (std::ranges::count(succ->preds, &block) != std::ranges::count(block.succs, succ)) {
        fail(block, nullptr, std::format("the edge to b{} is not known there", succ->id));
      }
    }
    bool phisAllowed = true;
    for (size_t i = 0; i < block.instrs.size(); ++i) {
      const Instr& instr = *block.instrs[i];
      bool last = i + 1 == block.instrs.size();
      if (instr.block != &block) fail(block, &instr, "it points to another block");
      if (instr.has(kTerminator) != last) fail(block, &instr, "a terminator must come last");
      if (instr.op != Op::Phi) phisAllowed = false;
      if (instr.op == Op::Phi && !phisAllowed) fail(block, &instr, "a phi must come first");
      checkOperands(block, instr);
    }
  }

  void checkOperands(const Block& block, const Instr& instr) {
    if (Signature want = signature(instr.op); want.result) {
      if (instr.args.size() != want.args.size()) return fail(block, &instr, "operand count");
      for (size_t i = 0; i < want.args.size(); ++i) {
        Ty ty = instr.args[i]->ty;
        bool isSame = (want.args[i] != 'F' && want.args[i] != 'I') || ty == instr.ty;
        if (!matches(want.args[i], ty) || !isSame) fail(block, &instr, "operand type");
      }
      if (!matches(want.result, instr.ty)) fail(block, &instr, "result type");
    }
    size_t succs = block.succs.size();
    switch (instr.op) {
      case Op::Phi:
        if (instr.args.size() != block.preds.size()) fail(block, &instr, "phi operand count");
        for (const Instr* arg : instr.args) {
          if (arg->ty != instr.ty) fail(block, &instr, "phi operand type");
        }
        break;
      case Op::Eq:
        if (instr.args.size() != 2 || instr.args[0]->ty != instr.args[1]->ty) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::Pair:
        if (instr.args.size() != 2 || instr.args[0]->ty != instr.args[1]->ty ||
            instr.ty != pairOf(instr.args[0]->ty)) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::PairLt:
      case Op::PairLe:
      case Op::PairEq:
      case Op::PairMax:
      case Op::PairMin:
        if (instr.args.size() != 2 || instr.args[0]->ty != instr.args[1]->ty) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::PairSelect:
        if (instr.args.size() != 3 || instr.args[1]->ty != instr.ty ||
            instr.args[2]->ty != instr.ty) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::Half:
      case Op::AddHalves:
        if (instr.args.size() != 1 || instr.args[0]->ty != pairOf(instr.ty)) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::Select:
        if (instr.args[1]->ty != instr.ty || instr.args[2]->ty != instr.ty) {
          fail(block, &instr, "operand type");
        }
        break;
      case Op::Call: {
        const Function& callee = *function_.module->functions[instr.imm];
        if (instr.args.size() != callee.params.size()) fail(block, &instr, "argument count");
        for (size_t i = 0; i < std::min(instr.args.size(), callee.params.size()); ++i) {
          if (instr.args[i]->ty != callee.params[i]) fail(block, &instr, "argument type");
        }
        if (instr.ty != callee.result) fail(block, &instr, "result type");
        break;
      }
      case Op::Runtime: {
        auto params = runtime::info(static_cast<runtime::Fn>(instr.imm)).params;
        if (instr.args.size() != params.size()) return fail(block, &instr, "argument count");
        for (size_t i = 0; i < params.size(); ++i) {
          Ty ty = instr.args[i]->ty == Ty::Bool ? Ty::I64 : instr.args[i]->ty;
          bool ok = params[i] == 'v' ? ty != Ty::F64 : matches(params[i], ty);
          if (!ok) fail(block, &instr, "argument type");
        }
        break;
      }
      case Op::NewStruct: {
        const auto& fields = instr.type->fields;
        if (instr.args.size() != fields.size()) return fail(block, &instr, "field count");
        for (size_t i = 0; i < fields.size(); ++i) {
          if (instr.args[i]->ty != lowered(fields[i].type)) fail(block, &instr, "field type");
        }
        break;
      }
      case Op::FieldGet:
      case Op::EnumGet:
      case Op::FieldSet: {
        const auto& fields = instr.type->fields;
        Ty value = instr.op == Op::FieldSet ? instr.args[1]->ty : instr.ty;
        bool isPair = value == Ty::F64x2;
        for (size_t i = instr.imm; i <= static_cast<size_t>(instr.imm + isPair); ++i) {
          bool ok = i < fields.size() && lowered(fields[i].type) == (isPair ? Ty::F64 : value);
          if (!ok) fail(block, &instr, "field type");
        }
        break;
      }
      case Op::CallClosure:
        if (instr.args.empty() || instr.args[0]->ty != Ty::Ref) fail(block, &instr, "callee");
        break;
      case Op::Return:
        if (instr.args.size() != (function_.result == Ty::Void ? 0 : 1) || succs != 0) {
          fail(block, &instr, "return");
        }
        break;
      case Op::Jump:
        if (succs != 1) fail(block, &instr, "successor count");
        break;
      case Op::Branch:
        if (succs != 2) fail(block, &instr, "successor count");
        break;
      case Op::Unreachable:
        if (succs != 0) fail(block, &instr, "successor count");
        break;
      default: break;
    }
  }

  void checkDominance() {
    Dominators dominators(function_);
    std::unordered_map<const Instr*, int> order;  // position inside its block
    for (const auto& block : function_.blocks) {
      int position = 0;
      for (const Instr* instr : block->instrs) order[instr] = position++;
    }
    for (const auto& block : function_.blocks) {
      for (const Instr* instr : block->instrs) {
        for (size_t i = 0; i < instr->args.size(); ++i) {
          const Instr* arg = instr->args[i];
          if (!order.contains(arg)) {
            fail(*block, instr, std::format("%{} is in no block", arg->id));
            continue;
          }
          bool ok;
          if (instr->op == Op::Phi) {
            // A phi reads its operand at the end of the matching predecessor.
            ok = dominators.dominates(arg->block, block->preds[i]);
          } else if (arg->block == block.get()) {
            ok = order[arg] < order[instr];
          } else {
            ok = dominators.dominates(arg->block, block.get());
          }
          if (!ok) fail(*block, instr, std::format("%{} does not dominate this use", arg->id));
        }
      }
    }
  }

  const Function& function_;
  std::string problem_;
};

}  // namespace

std::string verify(const Module& module) {
  for (const auto& function : module.functions) {
    if (std::string problem = Verifier(*function).run(); !problem.empty()) return problem;
  }
  return "";
}

}  // namespace loonie::ir
