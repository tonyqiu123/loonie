#include "ir/ir.h"

#include <algorithm>
#include <unordered_set>

namespace loonie::ir {

std::string_view name(Op op) {
  constexpr std::string_view names[] = {
#define X(name, text, traits) text,
      LOONIE_IR_OPS(X)
#undef X
  };
  return names[static_cast<int>(op)];
}

unsigned traits(Op op) {
  constexpr unsigned all[] = {
#define X(name, text, traits) traits,
      LOONIE_IR_OPS(X)
#undef X
  };
  return all[static_cast<int>(op)];
}

std::string_view name(Ty ty) {
  constexpr std::string_view names[] = {"void", "i64", "f64", "bool", "ref"};
  return names[static_cast<int>(ty)];
}

Ty lowered(const Type* type) {
  switch (type->kind) {
    case Type::Kind::Void: return Ty::Void;
    case Type::Kind::Int:
    case Type::Kind::Char: return Ty::I64;
    case Type::Kind::Float: return Ty::F64;
    case Type::Kind::Bool: return Ty::Bool;
    default: return Ty::Ref;
  }
}

Function* Module::addFunction(std::string name) {
  functions.push_back(std::make_unique<Function>());
  Function* function = functions.back().get();
  function->module = this;
  function->name = std::move(name);
  function->index = static_cast<int>(functions.size()) - 1;
  return function;
}

int Module::typeIndex(const Type* type) {
  auto found = std::ranges::find(types, type);
  if (found == types.end()) found = types.insert(types.end(), type);
  return static_cast<int>(found - types.begin());
}

Block* Function::addBlock() {
  blocks.push_back(std::make_unique<Block>());
  blocks.back()->id = nextBlock_++;
  return blocks.back().get();
}

Instr* Function::create(Op op, Ty ty, std::vector<Instr*> args, int64_t imm, Loc loc) {
  pool_.push_back(std::make_unique<Instr>(
      Instr{.op = op, .ty = ty, .args = std::move(args), .imm = imm, .loc = loc}));
  pool_.back()->id = static_cast<int>(pool_.size()) - 1;
  return pool_.back().get();
}

Instr* Function::append(Block* block, Op op, Ty ty, std::vector<Instr*> args, int64_t imm,
                        Loc loc) {
  Instr* instr = create(op, ty, std::move(args), imm, loc);
  instr->block = block;
  block->instrs.push_back(instr);
  return instr;
}

void connect(Block* from, Block* to) {
  from->succs.push_back(to);
  to->preds.push_back(from);
}

void Function::removeUnreachable() {
  // Depth-first search with an explicit stack: a program can have very many blocks.
  std::vector<Block*> postorder;
  std::unordered_set<Block*> seen = {entry()};
  std::vector<std::pair<Block*, size_t>> stack = {{entry(), 0}};
  while (!stack.empty()) {
    auto& [block, next] = stack.back();
    if (next == block->succs.size()) {
      postorder.push_back(block);
      stack.pop_back();
      continue;
    }
    // The second successor first, so that the first one ends up right behind the block.
    Block* succ = block->succs[block->succs.size() - 1 - next++];
    if (seen.insert(succ).second) stack.push_back({succ, 0});
  }

  for (Block* block : postorder) {
    for (size_t i = block->preds.size(); i-- > 0;) {
      if (seen.contains(block->preds[i])) continue;
      block->preds.erase(block->preds.begin() + i);
      for (Instr* phi : block->instrs) {
        if (phi->op != Op::Phi) break;
        phi->args.erase(phi->args.begin() + i);
      }
    }
  }

  std::vector<std::unique_ptr<Block>> ordered;
  for (auto block = postorder.rbegin(); block != postorder.rend(); ++block) {
    auto owner = std::ranges::find(blocks, *block, &std::unique_ptr<Block>::get);
    ordered.push_back(std::move(*owner));
  }
  blocks = std::move(ordered);
}

}  // namespace loonie::ir
