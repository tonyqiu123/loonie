#include "opt/strings.h"

#include <algorithm>
#include <ranges>
#include <unordered_map>
#include <unordered_set>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/mem2reg.h"
#include "opt/nulls.h"
#include "opt/rewrite.h"
#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Loop;
using ir::Op;
using ir::Ty;
using runtime::Fn;

using Users = std::vector<std::vector<Instr*>>;  // by Instr::id

bool isCall(const Instr* instr, Fn fn) {
  return instr->op == Op::Runtime && static_cast<Fn>(instr->imm) == fn;
}
bool isConcat(const Instr* instr) { return isCall(instr, Fn::StringConcat); }

// Reads that work on the parts of a string as well.
bool isRead(const Instr* instr) {
  return instr->op == Op::StringLen || instr->op == Op::StringData || instr->op == Op::StringByte;
}

struct Use {
  Instr* user;
  Instr* version;
};

// One string variable of a loop: the phi at the start of the loop, and everything that
// becomes its next value, through appends and other phis. These are its versions.
//
// An append writes into bytes that older versions share. That is right only if nobody
// appends to an older version later. So at every point of the loop there is one current
// version, and only that one may be used.
class Variable {
 public:
  Variable(const ir::Dominators& dominators, const ir::Loops& loops, const Loop& loop,
           const Users& users, const std::unordered_set<const Instr*>& strings, Instr* first)
      : dominators_(dominators), loops_(loops), loop_(loop), users_(users) {
    add(first);
    for (size_t i = 0; i < versions.size(); ++i) {
      for (Instr* user : users[versions[i]->id]) {
        if (!isInLoop(user->block)) continue;
        bool isAppend = isConcat(user) && user->args[0] == versions[i];
        bool isMerge = user->op == Op::Phi && strings.contains(user);
        if (isAppend || isMerge) add(user);
      }
    }
  }

  // Only reads what the loop looks like, so the caller may ask for any phi.
  bool canBeBuilt(const ir::Function& function, const Nulls& nulls) {
    if (std::ranges::none_of(versions, isConcat) || mayStartWithout(nulls)) return false;
    for (const auto& block : function.blocks) {
      if (isInLoop(block.get())) blocks.push_back(block.get());
    }
    return std::ranges::all_of(blocks, [&](Block* b) { return followVersions(*b); }) &&
           std::ranges::all_of(blocks, [&](Block* b) { return isSettled(*b); }) &&
           std::ranges::all_of(handedOver, [&](const Use& use) { return isLastUse(use); });
  }

  bool isVersion(const Instr* instr) const { return isVersion_.contains(instr); }
  bool isInLoop(const Block* block) const { return loops_.contains(&loop_, block); }
  // The version that is current where control leaves `block`, or null.
  Instr* atEnd(const Block* block) const { return atEnd_.at(block); }

  std::vector<Instr*> versions;
  std::vector<Block*> blocks;   // of the loop, in reverse postorder
  std::vector<Use> handedOver;  // inside of the loop, to somebody who needs a real string

 private:
  void add(Instr* version) {
    if (isVersion_.insert(version).second) versions.push_back(version);
  }

  // Whether there may be no string yet where one gets into the loop. Its parts are read there.
  bool mayStartWithout(const Nulls& nulls) const {
    return std::ranges::any_of(versions, [&](const Instr* version) {
      return version->op == Op::Phi && std::ranges::any_of(version->args, [&](const Instr* arg) {
               return !isVersion(arg) && nulls.isEverNull(arg);
             });
    });
  }

  std::vector<Instr*> phisOf(const Block& block) const {
    std::vector<Instr*> out;
    for (Instr* instr : block.instrs) {
      if (instr->op == Op::Phi && isVersion(instr)) out.push_back(instr);
    }
    return out;
  }

  // Goes through the block with the current version. Returns false if another one is used.
  bool followVersions(Block& block) {
    Instr* current = nullptr;
    if (std::vector<Instr*> phis = phisOf(block); !phis.empty()) {
      if (phis.size() > 1) return false;
      current = phis[0];
    } else {
      // isSettled() looks at the ways that come from further down.
      std::vector<Instr*> arriving;
      for (const Block* pred : block.preds) {
        if (atEnd_.contains(pred)) arriving.push_back(atEnd_[pred]);
      }
      bool agree = std::ranges::all_of(arriving, [&](Instr* v) { return v == arriving[0]; });
      if (agree && !arriving.empty()) current = arriving[0];
    }
    atStart_[&block] = current;
    for (Instr* instr : block.instrs) {
      if (instr->op == Op::Phi) continue;
      for (size_t i = 0; i < instr->args.size(); ++i) {
        if (!isVersion(instr->args[i])) continue;
        if (instr->args[i] != current) return false;
        if (isRead(instr) || (isVersion(instr) && i == 0)) continue;
        if (isVersion(instr)) return false;  // text + text
        handedOver.push_back({instr, current});
      }
      if (isVersion(instr)) current = instr;
    }
    atEnd_[&block] = current;
    return true;
  }

  bool isSettled(const Block& block) {
    Instr* current = atEnd_[&block];
    for (Block* succ : block.succs) {
      // With two edges between the same blocks, a phi could not tell them apart.
      if (std::ranges::count(block.succs, succ) != 1) return false;
      bool isInside = isInLoop(succ);
      if (isInside && phisOf(*succ).empty() && atStart_[succ] && atStart_[succ] != current) {
        return false;
      }
      auto edge = std::ranges::find(succ->preds, &block) - succ->preds.begin();
      for (Instr* phi : succ->instrs) {
        if (phi->op != Op::Phi) break;
        if (!isVersion(phi->args[edge])) continue;
        if (phi->args[edge] != current) return false;
        if (isInside && !isVersion(phi)) handedOver.push_back({phi, current});
      }
      if (isInside) continue;
      // What is used behind the loop and could come from here has to be current here.
      for (const Instr* version : versions) {
        if (version == current || !dominators_.dominates(version->block, &block)) continue;
        for (const Instr* user : users_[version->id]) {
          if (user->op != Op::Phi && !isInLoop(user->block)) return false;
          if (user->op == Op::Phi && usesBehindLoop(*user, version)) return false;
        }
      }
    }
    return true;
  }

  // Whether the phi reads the version at the end of a block behind the loop.
  bool usesBehindLoop(const Instr& phi, const Instr* version) const {
    for (size_t i = 0; i < phi.args.size(); ++i) {
      if (phi.args[i] == version && !isInLoop(phi.block->preds[i])) return true;
    }
    return false;
  }

  // Whether nobody uses the version after it was handed over. Then it costs no more to make
  // the string now than it did to make one with every append, and nobody adds to the bytes
  // of a string that others can see.
  bool isLastUse(const Use& use) const {
    const Instr* version = use.version;
    std::vector<const Block*> from;
    if (use.user->op == Op::Phi) {
      for (size_t i = 0; i < use.user->args.size(); ++i) {
        if (use.user->args[i] == version) from.push_back(use.user->block->preds[i]);
      }
    } else {
      from.push_back(use.user->block);
    }
    if (from.size() != 1) return false;
    const Block* block = from[0];

    std::unordered_set<const Block*> later;
    std::vector<const Block*> pending(block->succs.begin(), block->succs.end());
    while (!pending.empty()) {
      const Block* next = pending.back();
      pending.pop_back();
      // Where the version is made, it is a new one.
      if (next == version->block || !later.insert(next).second) continue;
      pending.insert(pending.end(), next->succs.begin(), next->succs.end());
    }
    for (const Instr* user : users_[version->id]) {
      if (user == use.user) continue;
      if (user->op == Op::Phi) {
        for (size_t i = 0; i < user->args.size(); ++i) {
          const Block* pred = user->block->preds[i];
          if (user->args[i] == version && (pred == block || later.contains(pred))) return false;
        }
      } else if (later.contains(user->block)) {
        return false;
      } else if (user->block == block && isVersion(user)) {
        return false;
      }
    }
    return true;
  }

  const ir::Dominators& dominators_;
  const ir::Loops& loops_;
  const Loop& loop_;
  const Users& users_;
  std::unordered_set<const Instr*> isVersion_;
  std::unordered_map<const Block*, Instr*> atStart_, atEnd_;  // the current version
};

// What several variables have in common that are replaced after one look at the function.
struct Round {
  Replacements replacements;
  std::unordered_set<const Instr*> removed;
  // Strings that have got new users, which the lists of users do not know.
  std::unordered_set<const Instr*> reused;
};

// Replaces the versions of a variable by their parts.
class Builder {
 public:
  Builder(ir::Function& function, const Variable& variable, const Users& users, Round& round)
      : function_(function), variable_(variable), round_(round) {
    for (Instr* version : variable.versions) {
      for (Instr* user : users[version->id]) {
        if (!variable.isInLoop(user->block)) {
          behindLoop_.push_back({user, version});
        } else if (isRead(user)) {
          reads_.push_back({user, version});
        }
      }
    }
    for (Block* block : variable.blocks) {
      for (Instr* instr : block->instrs) {
        if (!isConcat(instr) || !variable.isVersion(instr)) continue;
        appends_.push_back({instr, {}});
        collectPieces(users, instr, instr->args[1], appends_.back().pieces);
      }
    }
  }

  void run() {
    std::vector<Exit> exits = splitExits();
    for (Instr* version : variable_.versions) {
      if (version->op != Op::Phi) continue;
      auto phi = [&](Ty ty) {
        Instr* part = function_.create(Op::Phi, ty);
        insert(version->block, 0, part);
        return part;
      };
      parts_[version] = {phi(Ty::Ref), phi(Ty::I64), phi(Ty::I64), phi(Ty::I64)};
    }
    for (const Append& append : appends_) build(append);
    for (Instr* version : variable_.versions) {
      if (version->op == Op::Phi) merge(*version);
    }
    for (const Use& use : reads_) read(use.user, parts_.at(use.version));
    handOver();
    leaveLoop(exits);
    round_.removed.insert(variable_.versions.begin(), variable_.versions.end());
  }

 private:
  struct Parts {
    Instr* owner;   // the object that the bytes belong to
    Instr* data;    // their address
    Instr* length;
    Instr* room;    // the length that the string can reach without moving
  };
  struct Append {
    Instr* concat;
    std::vector<Instr*> pieces;
  };
  struct Exit {
    Block* block;  // on the way out of the loop
    Instr* version;
  };

  // The parts of a string that is made only to be appended can go in one after the other.
  void collectPieces(const Users& users, const Instr* user, Instr* piece,
                     std::vector<Instr*>& out) {
    bool isTemporary = isConcat(piece) && !variable_.isVersion(piece) &&
                       piece->block == user->block && users[piece->id].size() == 1;
    if (!isTemporary) return out.push_back(piece);
    for (Instr* part : piece->args) collectPieces(users, piece, part, out);
  }

  static void insert(Block* block, size_t at, Instr* instr) {
    instr->block = block;
    block->instrs.insert(block->instrs.begin() + static_cast<ptrdiff_t>(at), instr);
  }
  static void insertAtEnd(Block* block, Instr* instr) {
    insert(block, block->instrs.size() - 1, instr);
  }

  // Gives every way out of the loop a block of its own.
  std::vector<Exit> splitExits() {
    std::vector<Exit> exits;
    for (Block* from : variable_.blocks) {
      for (Block* to : std::vector(from->succs)) {
        if (variable_.isInLoop(to)) continue;
        auto edge = std::ranges::find(to->preds, from) - to->preds.begin();
        std::vector<Instr*> values;
        for (Instr* phi : to->instrs) {
          if (phi->op != Op::Phi) break;
          values.push_back(phi->args[edge]);
        }
        Block* between = function_.addBlock();
        redirect(from, to, between, [](const Instr*) { return nullptr; });
        function_.append(between, Op::Jump, Ty::Void);
        connect(between, to);
        for (size_t i = 0; i < values.size(); ++i) to->instrs[i]->args.push_back(values[i]);
        exits.push_back({between, variable_.atEnd(from)});
      }
    }
    return exits;
  }

  // The parts of a version, or of a string that comes from somewhere else. That one has no
  // room yet. Its first append looks for some.
  Parts partsOf(Instr* string, Block* block) {
    if (auto found = parts_.find(string); found != parts_.end()) return found->second;
    round_.reused.insert(string);
    auto part = [&](Op op) {
      Instr* instr = function_.create(op, Ty::I64, {string}, 0, string->loc);
      insertAtEnd(block, instr);
      return instr;
    };
    Instr* length = part(Op::StringLen);
    return {string, part(Op::StringData), length, length};
  }

  void merge(const Instr& version) {
    const Parts parts = parts_.at(&version);
    for (size_t i = 0; i < version.args.size(); ++i) {
      Parts from = partsOf(version.args[i], version.block->preds[i]);
      parts.owner->args.push_back(from.owner);
      parts.data->args.push_back(from.data);
      parts.length->args.push_back(from.length);
      parts.room->args.push_back(from.room);
    }
  }

  // --- Appending ---

  Instr* emit(Op op, Ty ty, std::vector<Instr*> args, int64_t imm = 0) {
    Instr* instr = function_.append(output_, op, ty, std::move(args), imm, at_->loc);
    instr->inlinedAt = at_->inlinedAt;
    return instr;
  }
  Instr* call(Fn fn, std::vector<Instr*> args) {
    return emit(Op::Runtime, Ty::Ref, std::move(args), static_cast<int64_t>(fn));
  }

  void build(const Append& append) {
    at_ = append.concat;
    output_ = append.concat->block;
    auto position = std::ranges::find(output_->instrs, append.concat);
    Block* after = splitAt(function_, output_, position - output_->instrs.begin());

    Parts parts = parts_.at(append.concat->args[0]);
    for (Instr* piece : append.pieces) add(parts, piece);
    parts_[append.concat] = parts;
    emit(Op::Jump, Ty::Void, {});
    connect(output_, after);
  }

  void add(Parts& parts, Instr* piece) {
    round_.reused.insert(piece);
    Instr* byte = onlyByte(*piece);
    Instr* added = byte ? emit(Op::Const, Ty::I64, {}, 1) : emit(Op::StringLen, Ty::I64, {piece});
    // For one byte, the old length tells whether there is room. The new one can wait until the
    // old one has done its last work, and then both can have the same register.
    Instr* length = byte ? nullptr : emit(Op::Add, Ty::I64, {parts.length, added});
    emit(Op::Branch, Ty::Void, {byte ? emit(Op::Lt, Ty::Bool, {parts.length, parts.room})
                                     : emit(Op::Le, Ty::Bool, {length, parts.room})});
    Block* before = output_;
    Block* grow = function_.addBlock();
    Block* fits = function_.addBlock();
    grow->isRare = true;
    connect(before, fits);
    connect(before, grow);

    output_ = grow;
    Instr* buffer = call(Fn::StringGrow, {parts.owner, parts.data, parts.length, added});
    Instr* data = emit(Op::BufferData, Ty::I64, {buffer});
    Instr* room = emit(Op::BufferCapacity, Ty::I64, {buffer});
    emit(Op::Jump, Ty::Void, {});
    connect(grow, fits);

    output_ = fits;
    parts.owner = emit(Op::Phi, Ty::Ref, {parts.owner, buffer});
    parts.data = emit(Op::Phi, Ty::I64, {parts.data, data});
    parts.room = emit(Op::Phi, Ty::I64, {parts.room, room});
    // Both return the owner. Whoever reads the new bytes uses that result, so no pass can
    // move the read in front of the write.
    std::vector<Instr*> args = {parts.owner, parts.data, parts.length, byte ? byte : piece};
    parts.owner = byte ? emit(Op::StringPut, Ty::Ref, args) : call(Fn::StringFill, args);
    parts.length = byte ? emit(Op::Add, Ty::I64, {parts.length, added}) : length;
  }

  // The byte of a string that has only one, or null.
  Instr* onlyByte(const Instr& piece) {
    if (piece.op == Op::ByteString) return piece.args[0];
    if (piece.op != Op::String) return nullptr;
    const std::string& text = function_.module->strings[piece.imm];
    if (text.size() != 1) return nullptr;
    return emit(Op::Const, Ty::I64, {}, static_cast<unsigned char>(text[0]));
  }

  // --- Using the result ---

  void read(Instr* user, const Parts& parts) {
    if (user->op == Op::StringLen) round_.replacements.replace(user, parts.length);
    if (user->op == Op::StringData) round_.replacements.replace(user, parts.data);
    if (user->op == Op::StringByte) user->args[0] = parts.owner;
  }

  Instr* finish(const Instr* version, const Instr* user) {
    const Parts& parts = parts_.at(version);
    Instr* string = function_.create(Op::Runtime, Ty::Ref, {parts.owner, parts.data, parts.length},
                                     static_cast<int64_t>(Fn::StringFinish), user->loc);
    string->inlinedAt = user->inlinedAt;
    return string;
  }

  void handOver() {
    std::unordered_map<const Block*, Instr*> made;  // several users in a block share one
    for (const Use& use : variable_.handedOver) {
      if (use.user->op == Op::Phi) {
        for (size_t i = 0; i < use.user->args.size(); ++i) {
          if (use.user->args[i] != use.version) continue;
          Instr* string = finish(use.version, use.user);
          insertAtEnd(use.user->block->preds[i], string);
          use.user->args[i] = string;
        }
        continue;
      }
      Instr*& string = made[use.user->block];
      if (!string) {
        string = finish(use.version, use.user);
        auto& instrs = use.user->block->instrs;
        insert(use.user->block, std::ranges::find(instrs, use.user) - instrs.begin(), string);
      }
      std::ranges::replace(use.user->args, use.version, string);
    }
  }

  // Every way out makes the string of its version, and mem2reg merges them where they meet.
  // Those that nobody needs are dead code.
  void leaveLoop(const std::vector<Exit>& exits) {
    std::unordered_map<const Instr*, int64_t> locals;
    for (const Use& use : behindLoop_) {
      if (locals.contains(use.version)) continue;
      auto local = static_cast<int64_t>(function_.locals.size());
      locals[use.version] = local;
      function_.locals.push_back({"", Ty::Ref});
      for (const Exit& exit : exits) {
        if (exit.version != use.version) continue;
        Instr* string = finish(use.version, use.version);
        insertAtEnd(exit.block, string);
        insertAtEnd(exit.block, function_.create(Op::LocalSet, Ty::Void, {string}, local));
      }
    }
    for (const Use& use : behindLoop_) {
      auto get = [&] {
        return function_.create(Op::LocalGet, Ty::Ref, {}, locals[use.version], use.user->loc);
      };
      std::vector<Instr*>& args = use.user->args;
      if (use.user->op == Op::Phi) {
        for (size_t i = 0; i < args.size(); ++i) {
          if (args[i] != use.version) continue;
          args[i] = get();
          insertAtEnd(use.user->block->preds[i], args[i]);
        }
      } else if (std::ranges::count(args, use.version) > 0) {
        Instr* string = get();
        auto& instrs = use.user->block->instrs;
        insert(use.user->block, std::ranges::find(instrs, use.user) - instrs.begin(), string);
        std::ranges::replace(args, use.version, string);
      }
    }
  }

  ir::Function& function_;
  const Variable& variable_;
  std::vector<Append> appends_;  // each comes after what it appends to
  std::vector<Use> reads_, behindLoop_;
  std::unordered_map<const Instr*, Parts> parts_;  // by version
  Round& round_;
  Block* output_ = nullptr;     // where emit() adds instructions
  const Instr* at_ = nullptr;   // the source position for them
};

Users findUsers(const ir::Function& function) {
  Users users(function.instrCount());
  for (const auto& block : function.blocks) {
    for (Instr* instr : block->instrs) {
      for (const Instr* arg : instr->args) {
        std::vector<Instr*>& list = users[arg->id];
        if (list.empty() || list.back() != instr) list.push_back(instr);
      }
    }
  }
  return users;
}

// References have no language type here. But what a string operation reads is a string, and
// so is everything that a phi merges into one.
std::unordered_set<const Instr*> findStrings(const ir::Function& function) {
  std::unordered_set<const Instr*> strings;
  std::vector<const Instr*> pending;
  auto add = [&](const Instr* instr) {
    if (strings.insert(instr).second && instr->op == Op::Phi) pending.push_back(instr);
  };
  for (const auto& block : function.blocks) {
    for (const Instr* instr : block->instrs) {
      if (isConcat(instr) || isRead(instr)) add(instr->args[0]);
    }
  }
  while (!pending.empty()) {
    const Instr* phi = pending.back();
    pending.pop_back();
    std::ranges::for_each(phi->args, add);
  }
  return strings;
}

// Returns whether there was anything to build.
bool buildSome(ir::Function& function) {
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  Nulls nulls(function, dominators);
  Users users = findUsers(function);
  std::unordered_set<const Instr*> strings = findStrings(function);
  Round round{Replacements(function), {}, {}};
  std::vector<const Loop*> done;
  // The outer loops first: a string that lives there is best kept in parts all the time.
  for (const auto& loop : loops.all() | std::views::reverse) {
    // Building changes the blocks of a loop, so everything else there has to wait.
    bool hasChanged = std::ranges::any_of(done, [&](const Loop* other) {
      return loops.contains(other, loop->header) || loops.contains(loop.get(), other->header);
    });
    if (hasChanged) continue;
    for (Instr* phi : loop->header->instrs) {
      if (phi->op != Op::Phi || !strings.contains(phi)) continue;
      Variable variable(dominators, loops, *loop, users, strings, phi);
      auto isReused = [&](const Instr* version) { return round.reused.contains(version); };
      if (std::ranges::any_of(variable.versions, isReused)) continue;
      if (!variable.canBeBuilt(function, nulls)) continue;
      Builder(function, variable, users, round).run();
      done.push_back(loop.get());
      break;
    }
  }
  if (done.empty()) return false;
  round.replacements.apply();
  for (const auto& block : function.blocks) {
    std::erase_if(block->instrs, [&](const Instr* i) { return round.removed.contains(i); });
  }
  function.removeUnreachable();
  promoteLocals(function);
  return true;
}

}  // namespace

void buildStrings(ir::Function& function) {
  bool hasConcat = std::ranges::any_of(function.blocks, [](const auto& block) {
    return std::ranges::any_of(block->instrs, isConcat);
  });
  if (!hasConcat) return;
  function.removeUnreachable();
  while (buildSome(function)) {
  }
}

}  // namespace loonie::opt
