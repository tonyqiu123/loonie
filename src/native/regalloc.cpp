#include "native/regalloc.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "native/coalesce.h"
#include "native/dead_moves.h"
#include "native/early_exit.h"
#include "native/intervals.h"

namespace loonie::native {
namespace {

// Where a value is: in a real register or a stack slot. A constant can also be nowhere, and is
// computed again where it is needed.
struct Place {
  enum class Kind { Register, Slot, Constant };
  Kind kind = Kind::Register;
  int number = kNoReg;  // of the register, the slot, or the constant

  static Place slot(int number) { return {Kind::Slot, number}; }
  static Place inRegister(Reg reg) { return {Kind::Register, reg}; }
  bool isRegister() const { return kind == Kind::Register; }
  bool isSlot() const { return kind == Kind::Slot; }
  bool operator==(const Place&) const = default;
};

struct PlaceMove {
  Place to, from;
  bool isFloat;
  bool isPair;
};

class Allocator {
 public:
  Allocator(MFunction& function, const Target& target)
      : function_(function), target_(target), live_(analyzeLiveness(function)) {}

  void run() {
    // Reading a register that nothing has written would be a silent wrong result.
    if (!live_.liveIn[0].empty()) {
      throw std::logic_error(function_.symbol + ": a value is used before it is defined");
    }
    collectHints();
    findConstants();
    findValuesInStackMaps();
    isAlwaysStored_ = needsSlot_;
    scan();
    assignSlots();
    chooseLateStores();
    rewrite();
  }

 private:
  static size_t index(Reg reg) { return reg - kFirstVirtual; }

  // --- Preparation ---

  // Registers that would save a move if a value got the same one.
  void collectHints() {
    hints_.resize(live_.values.size());
    auto link = [&](Reg a, Reg b) {
      if (isVirtual(a)) hints_[index(a)].push_back(b);
      if (isVirtual(b)) hints_[index(b)].push_back(a);
    };
    for (const MBlock& block : function_.blocks) {
      for (const MPhi& phi : block.phis) {
        for (Reg arg : phi.args) link(phi.def, arg);
      }
      for (const MInstr& instr : block.instrs) {
        // With a shifted operand it is a `lea`, whose result can be anywhere.
        bool same = instr.op == MOp::Move ||
                    (target_.resultIsFirstOperand && instr.op != MOp::Select &&
                     !instr.bIsShifted &&
                     instr.def != kNoReg && instr.a != kNoReg &&
                     function_.floatRegister(instr.def) == function_.floatRegister(instr.a));
        if (same) link(instr.def, instr.a);
        if (instr.op == MOp::Select) link(instr.def, instr.d);
      }
    }
  }

  // Numbers and addresses that are the same whenever they are computed. To compute one again
  // takes about as long as to load it from a slot, and there is nothing to store. (In a textbook
  // this is called rematerialization.)
  void findConstants() {
    std::vector<int> definitions(live_.values.size());
    constants_.resize(live_.values.size());
    for (const MBlock& block : function_.blocks) {
      for (const MPhi& phi : block.phis) ++definitions[index(phi.def)];
      for (const MInstr& instr : block.instrs) {
        if (!isVirtual(instr.def)) continue;
        size_t i = index(instr.def);
        ++definitions[i];
        // The collector has to find a reference in a slot, even if it is null.
        bool isConstant = instr.op == MOp::MoveImm || instr.op == MOp::Address;
        if (isConstant && !function_.isRef[i]) constants_[i] = instr;
      }
    }
    for (size_t i = 0; i < constants_.size(); ++i) {
      if (definitions[i] > 1) constants_[i].reset();
    }
  }

  bool isConstant(Reg reg) const { return isVirtual(reg) && constants_[index(reg)].has_value(); }

  // A reference that is alive during a call that may collect garbage must be in its
  // slot, where the collector finds it. It can be in a register as well, because
  // objects do not move.
  void findValuesInStackMaps() {
    needsSlot_.resize(live_.values.size());
    forEachCollectingCall([&](MInstr& call, int position) {
      forEachReferenceDuring(call, position, [&](size_t i) { needsSlot_[i] = true; });
    });
  }

  // References that are used after the call, or that the call itself keeps alive.
  template <typename F>
  void forEachReferenceDuring(const MInstr& call, int position, F body) const {
    for (size_t i = 0; i < live_.values.size(); ++i) {
      if (function_.isRef[i] && live_.values[i].covers(position + 1)) body(i);
    }
    for (Reg reg : call.keepAlive) {
      if (!isConstant(reg) && !live_.values[index(reg)].covers(position + 1)) body(index(reg));
    }
  }

  template <typename F>
  void forEachCollectingCall(F body) {
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      int position = live_.blockStart[b];
      for (MInstr& instr : function_.blocks[b].instrs) {
        position += 2;
        if (instr.collects) body(instr, position);
      }
    }
  }

  // --- The scan ---

  // Of those that start at the same place, the constants come last: they can do without.
  struct StartsLater {
    const Allocator& allocator;
    bool operator()(const Interval* a, const Interval* b) const {
      auto key = [&](const Interval* i) {
        return std::tuple(i->start(), allocator.isConstant(i->reg), i->reg);
      };
      return key(a) > key(b);
    }
  };

  void scan() {
    pieces_.resize(live_.values.size());
    for (Interval& value : live_.values) {
      if (value.ranges.empty()) continue;
      add(value);
    }
    while (!unhandled_.empty()) {
      Interval* current = unhandled_.top();
      unhandled_.pop();
      retire(current->start());
      if (canWait(*current)) {
        spill(current);
        continue;
      }
      endAtOnlyUse(current);
      if (!takeFreeRegister(current)) takeBusyRegister(current);
      if (current->assigned != kNoReg) active_.push_back(current);
    }
  }

  // A constant needs no register before its next use, or the start of the loop with that use.
  // Its definition does not count: it writes nothing.
  bool canWait(const Interval& piece) const {
    if (!isConstant(piece.reg)) return false;
    int start = piece.start();
    int use = piece.nextUse(start + start % 2);
    if (use == kNever) return true;
    int later = splitPosition(piece, start, use);
    return later > start && depthAt(piece, later) <= depthAt(piece, start);
  }

  // Right after its last use a constant does not need the register anymore. From there on it
  // can only get back to that use by a way on which it is computed again.
  void endAtOnlyUse(Interval* piece) {
    int start = piece->start();
    bool isOnlyUse = piece->uses.size() == 1 && piece->uses[0] == start;
    if (isConstant(piece->reg) && isOnlyUse && piece->end() > start + 1) {
      keep(split(piece, start + 1));
    }
  }

  void add(Interval interval) { unhandled_.push(keep(std::move(interval))); }

  void retire(int position) {
    std::erase_if(active_, [&](Interval* i) { return i->end() <= position; });
  }

  bool isFloat(const Interval* interval) const { return function_.floatRegister(interval->reg); }

  std::vector<Reg> candidates(const Interval* interval) const {
    std::vector<Reg> out;
    // A function that has to keep a register for its caller only keeps the first half on
    // arm64, so a pair would not survive a call there.
    bool isPair = function_.holdsPair(interval->reg);
    auto fits = [&](Reg reg) { return !isPair || (target_.callerSaved & maskOf(reg)); };
    // Hints first, then the target's own order.
    for (Reg hint : hints_[index(interval->reg)]) {
      Reg real = isVirtual(hint) ? lastRegister(hint) : hint;
      bool isKnown = real != kNoReg && std::ranges::count(target_.allocatable, real);
      if (isKnown && fits(real)) out.push_back(real);
    }
    for (Reg reg : target_.allocatable) {
      if ((reg >= kFirstFloat) == isFloat(interval) && fits(reg)) out.push_back(reg);
    }
    return out;
  }

  Reg lastRegister(Reg value) const {
    const auto& pieces = pieces_[index(value)];
    for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece) {
      if ((*piece)->assigned != kNoReg) return (*piece)->assigned;
    }
    return kNoReg;
  }

  // Looks for a register that nobody needs for all of `current`, or at least for its
  // first part. Then the rest is split off and gets another chance later.
  bool takeFreeRegister(Interval* current) {
    std::vector<int> freeUntil(kFirstVirtual, kNever);
    for (const Interval* other : active_) {
      int overlap = firstOverlap(other->ranges, current->ranges);
      freeUntil[other->assigned] = std::min(freeUntil[other->assigned], overlap);
    }
    Reg best = kNoReg;
    int bestUntil = -1;
    for (Reg reg : candidates(current)) {
      int until = std::min(freeUntil[reg], firstOverlap(live_.fixed[reg], current->ranges));
      if (until >= current->end()) until = kNever;
      if (until > bestUntil) {
        best = reg;
        bestUntil = until;
      }
    }
    if (bestUntil != kNever) {
      int at = splitPosition(*current, current->start(), bestUntil);
      // Not worth it if the register is gone before the value is used.
      if (at <= current->start() || current->nextUse(current->start() + 1) >= at) return false;
      add(split(current, at));
    }
    current->assigned = best;
    return true;
  }

  // Every register is busy: the value that is needed last has to go to its slot.
  void takeBusyRegister(Interval* current) {
    int start = current->start();
    std::vector<int> nextUse(kFirstVirtual, kNever);
    for (const Interval* other : active_) {
      if (firstOverlap(other->ranges, current->ranges) == kNever) continue;
      int& next = nextUse[other->assigned];
      // One that begins right here cannot be split any more.
      next = std::min(next, other->start() == start ? start : nextNeed(*other, start));
    }
    Reg best = kNoReg;
    int bestUse = -1;
    int bestFixed = kNever;
    for (Reg reg : candidates(current)) {
      int fixed = firstOverlap(live_.fixed[reg], current->ranges);
      int use = std::min(nextUse[reg], fixed);
      if (use > bestUse) {
        best = reg;
        bestUse = use;
        bestFixed = fixed;
      }
    }
    int firstUse = nextNeed(*current, start);
    if (bestUse <= firstUse || splitPosition(*current, start, bestFixed) <= start) {
      return spill(current);
    }
    if (bestFixed != kNever) add(split(current, splitPosition(*current, start, bestFixed)));
    current->assigned = best;
    for (Interval* other : std::vector(active_)) {
      if (other->assigned != best) continue;
      int overlap = firstOverlap(other->ranges, current->ranges);
      if (overlap == kNever) continue;
      Interval rest = split(other, start);
      if (rest.start() > start) {
        add(std::move(rest));  // it was not needed here anyway
      } else {
        leaveEarly(other);
        spill(keep(std::move(rest)));
      }
    }
    retire(start);
  }

  // From when on `piece` has to be in a register again. A value that loses its register is
  // stored and loaded, but a constant is only computed once more. So it stands back behind all
  // values, except in a loop further inside.
  int nextNeed(const Interval& piece, int position) const {
    if (!isConstant(piece.reg)) return nextRead(piece, position);
    int use = piece.nextUse(position);
    auto depthOf = [&](int at) { return function_.blocks[blockAt(at)].loopDepth; };
    return use == kNever || depthOf(use) <= depthOf(position) ? kNever : use;
  }

  // The next use as the program gets there: a loop goes on to its end, then once more from its
  // start, and only then to what comes behind it. The result counts all positions on that way.
  int nextRead(const Interval& piece, int position) const {
    int use = piece.nextUse(position);
    const Interval& value = live_.values[index(piece.reg)];
    int rounds = 0;  // the lengths of the loops that have none
    int block = blockAt(position);
    for (int depth = function_.blocks[block].loopDepth; depth > 0; --depth) {
      int first = block, last = block;
      auto isInLoop = [&](size_t b) {
        return b < function_.blocks.size() && function_.blocks[b].loopDepth >= depth;
      };
      while (isInLoop(first - 1)) --first;
      while (isInLoop(last + 1)) ++last;
      int start = live_.blockStart[first], end = live_.blockStart[last + 1];
      if (use < end) return rounds + use;
      int early = value.nextUse(start);
      if (early < position) return rounds + end + early - start;
      rounds += end - start;
    }
    return use == kNever ? kNever - 1 : rounds + use;
  }

  // `piece` has to give up its register at its end. If that is in a loop that does not use
  // it, the value would come back to the register at the end of every round. Its slot is
  // up to date all the time, so it can just as well leave in front of the loop.
  void leaveEarly(Interval* piece) {
    auto next = std::ranges::lower_bound(piece->uses, piece->end());
    int lastUse = next == piece->uses.begin() ? piece->start() : *std::prev(next);
    int at = splitPosition(*piece, lastUse, piece->end());
    if (at > lastUse && at < piece->end()) keep(split(piece, at));
  }

  // Adds a piece that has been dealt with already.
  Interval* keep(Interval piece) {
    auto& pieces = pieces_[index(piece.reg)];
    pieces.push_back(std::make_unique<Interval>(std::move(piece)));
    return pieces.back().get();
  }

  // `piece` stays in its slot. A read right at its start takes the value from there,
  // through a scratch register. From shortly before the next use on, the value gets
  // another chance to be in a register.
  void spill(Interval* piece) {
    if (!isConstant(piece->reg)) needsSlot_[index(piece->reg)] = true;
    for (int use = piece->nextUse(piece->start()); use != kNever; use = piece->nextUse(use + 1)) {
      int at = splitPosition(*piece, piece->start(), use);
      if (at <= piece->start()) continue;
      add(split(piece, at));
      return;
    }
  }

  // The best place for a split of `piece` in (after, before]: outside of as many loops as
  // possible, and there as late as possible. Moves go in front of an instruction, so the result
  // is even.
  int splitPosition(const Interval& piece, int after, int before) const {
    if (before == kNever) return kNever;
    int best = before & ~1;
    int depth = depthAt(piece, best);
    for (int b = blockAt(best); b > blockAt(after) && depth > 0; --b) {
      int here = depthAt(piece, live_.blockStart[b], depth);
      if (here >= depth) continue;
      best = live_.blockStart[b];
      depth = here;
    }
    return best;
  }

  // How many loops the moves of a split at `position` would be in. At the start of a block,
  // they are on all ways down across that line. The block itself may not be on any of them: one
  // that returns can lie in the middle of a loop, and the loop jumps over it. Stops at `enough`.
  int depthAt(const Interval& piece, int position, int enough = kNever) const {
    const std::vector<MBlock>& blocks = function_.blocks;
    int line = blockAt(position);
    if (position != live_.blockStart[line]) return blocks[line].loopDepth;
    int depth = 0;
    for (size_t b = line; b < blocks.size() && live_.blockStart[b] < piece.end(); ++b) {
      if (!piece.covers(live_.blockStart[b])) continue;
      for (int pred : blocks[b].preds) {
        int inBoth = std::min(blocks[pred].loopDepth, blocks[b].loopDepth);
        if (pred < line) depth = std::max(depth, inBoth);
      }
      if (depth >= enough) break;
    }
    return depth;
  }

  int blockAt(int position) const {
    auto after = std::ranges::upper_bound(live_.blockStart, position);
    return std::min(static_cast<int>(after - live_.blockStart.begin()) - 1,
                    static_cast<int>(function_.blocks.size()) - 1);
  }

  // Cuts `interval` at a position inside of it and returns the second part.
  static Interval split(Interval* interval, int at) {
    Interval rest{.reg = interval->reg, .ranges = {}, .uses = {}};
    std::vector<Range> before;
    for (Range range : interval->ranges) {
      if (range.from < at) before.push_back({range.from, std::min(range.to, at)});
      if (range.to > at) rest.ranges.push_back({std::max(range.from, at), range.to});
    }
    interval->ranges = std::move(before);
    auto firstMoved = std::ranges::lower_bound(interval->uses, at);
    rest.uses.assign(firstMoved, interval->uses.end());
    interval->uses.erase(firstMoved, interval->uses.end());
    return rest;
  }

  // --- Slots ---

  // Values whose lives do not overlap can share a slot. Pairs need two in a row, and get
  // them behind all others, so that no slot is ever half of something.
  void assignSlots() {
    slot_.assign(live_.values.size(), -1);
    std::vector<size_t> order;
    for (size_t i = 0; i < live_.values.size(); ++i) {
      if (needsSlot_[i]) order.push_back(i);
    }
    std::ranges::sort(order, {}, [&](size_t i) { return live_.values[i].start(); });
    std::vector<std::vector<size_t>> singleOwners, pairOwners;  // by slot
    for (size_t i : order) {
      auto& owners = function_.isPair[i] ? pairOwners : singleOwners;
      auto isFree = [&](const std::vector<size_t>& others) {
        return std::ranges::all_of(others, [&](size_t other) {
          return firstOverlap(live_.values[i].ranges, live_.values[other].ranges) == kNever;
        });
      };
      auto found = std::ranges::find_if(owners, isFree);
      if (found == owners.end()) found = owners.insert(owners.end(), std::vector<size_t>());
      slot_[i] = static_cast<int>(found - owners.begin());
      found->push_back(i);
    }
    int singles = static_cast<int>(singleOwners.size());
    for (size_t i : order) {
      if (function_.isPair[i]) slot_[i] = singles + 2 * slot_[i];
    }
    function_.firstVariable = singles + 2 * static_cast<int>(pairOwners.size());
    int variables = static_cast<int>(function_.variableIsRef.size());
    function_.slotCount = function_.firstVariable + variables;
    forEachCollectingCall([&](MInstr& instr, int position) {
      std::vector<int> slots;
      // Even if the program does not need the object anymore: a debugger may show it.
      for (int i = 0; i < variables; ++i) {
        if (function_.variableIsRef[i]) slots.push_back(function_.firstVariable + i);
      }
      forEachReferenceDuring(instr, position, [&](size_t i) { slots.push_back(slot_[i]); });
      instr.stackMap = static_cast<int>(function_.stackMaps.size());
      function_.stackMaps.push_back(std::move(slots));
    });
  }

  // --- Stores ---

  // Normally the slot of a value is written wherever the value is defined, and is up to date
  // from then on. But if that is in a loop, and the value leaves its register only where code
  // seldom runs, then it is cheaper to store it there. This adds up what both would cost.
  void chooseLateStores() {
    size_t count = live_.values.size();
    storedLate_.assign(count, false);
    std::vector<int64_t> early(count), late(count);
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      const MBlock& block = function_.blocks[b];
      int position = live_.blockStart[b];
      auto define = [&](Reg reg, int at, int64_t cost) {
        if (isVirtual(reg) && placeAt(reg, at).isRegister()) early[index(reg)] += cost;
      };
      for (int pred : block.preds) {
        int64_t cost = costAt(std::min(block.loopDepth, function_.blocks[pred].loopDepth));
        int end = live_.blockStart[pred + 1] - 1;
        for (const MPhi& phi : block.phis) define(phi.def, position, cost);
        for (Reg reg : live_.liveIn[b]) {
          bool leaves = needsSlot_[index(reg)] && placeAt(reg, position).isSlot() &&
                        placeAt(reg, end).isRegister();
          if (leaves) late[index(reg)] += cost;
        }
      }
      for (const MInstr& instr : block.instrs) {
        position += 2;
        define(instr.def, position + 1, costAt(block.loopDepth));
      }
    }
    forEachChange([&](const Interval& before, const Interval& after) {
      if (before.assigned == kNoReg || after.assigned != kNoReg) return;
      size_t i = index(after.reg);
      late[i] += costAt(function_.blocks[blockAt(after.start())].loopDepth);
      // The store has to be in front of an instruction. If the value comes to its register
      // at the very same place, it is not there yet.
      if (before.start() >= storePosition(after)) isAlwaysStored_[i] = true;
    });
    for (size_t i = 0; i < count; ++i) {
      storedLate_[i] = needsSlot_[i] && !isAlwaysStored_[i] && late[i] < early[i];
    }
  }
  static int64_t costAt(int loopDepth) { return int64_t{1} << 3 * std::min(loopDepth, 10); }
  static int storePosition(const Interval& piece) { return piece.start() & ~1; }

  // Calls `body` with two pieces for every place in the middle of a block where a value goes
  // from the first one to the second. At the start of a block, `connectBlocks` does the rest.
  template <typename F>
  void forEachChange(F body) {
    for (auto& pieces : pieces_) {
      std::ranges::sort(pieces, {}, [](const auto& piece) { return piece->start(); });
      for (size_t i = 1; i < pieces.size(); ++i) {
        const Interval& before = *pieces[i - 1];
        const Interval& after = *pieces[i];
        if (before.end() != after.start()) continue;
        if (!std::ranges::binary_search(live_.blockStart, after.start())) body(before, after);
      }
    }
  }

  // --- Putting the result into the code ---

  Place placeAt(Reg reg, int position) const {
    if (!isVirtual(reg)) return Place::inRegister(reg);
    for (const auto& piece : pieces_[index(reg)]) {
      if (piece->covers(position)) return placeOf(*piece);
    }
    return home(reg);
  }

  Place placeOf(const Interval& piece) const {
    return piece.assigned != kNoReg ? Place::inRegister(piece.assigned) : home(piece.reg);
  }

  // Where a value is while it has no register.
  Place home(Reg reg) const {
    int i = static_cast<int>(index(reg));
    return isConstant(reg) ? Place{Place::Kind::Constant, i} : Place::slot(slot_[i]);
  }

  PlaceMove moveOf(Reg value, Place to, Place from) const {
    return {to, from, function_.floatRegister(value), function_.holdsPair(value)};
  }

  void rewrite() {
    // Moves where a value changes its place in the middle of a block.
    std::vector<std::pair<int, PlaceMove>> changes;
    forEachChange([&](const Interval& before, const Interval& after) {
      PlaceMove move = moveOf(after.reg, placeOf(after), placeOf(before));
      if (after.assigned != kNoReg) {
        changes.push_back({after.start(), move});
      } else if (storedLate_[index(after.reg)]) {
        changes.push_back({storePosition(after), move});
      }
    });
    std::ranges::sort(changes, {}, [](const auto& change) { return change.first; });

    auto change = changes.begin();
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      std::vector<MInstr> old = std::exchange(function_.blocks[b].instrs, {});
      output_ = &function_.blocks[b].instrs;
      int position = live_.blockStart[b];
      for (MInstr& instr : old) {
        position += 2;
        std::vector<PlaceMove> moves;
        for (; change != changes.end() && change->first <= position; ++change) {
          moves.push_back(change->second);
        }
        emitMoves(std::move(moves));
        rewrite(std::move(instr), position);
      }
    }
    connectBlocks();
  }

  void rewrite(MInstr instr, int position) {
    // A constant is computed where its register begins, and that is seldom here: see canWait.
    if (isConstant(instr.def) && !placeAt(instr.def, position + 1).isRegister()) return;
    int scratch = 0;
    int floatScratch = 0;
    std::vector<std::pair<Reg, Reg>> loaded;  // operands that have been loaded, and where to
    auto read = [&](Reg& reg) {
      if (reg == kNoReg) return;
      for (auto [value, real] : loaded) {
        if (value == reg) {
          reg = real;
          return;
        }
      }
      Reg value = reg;
      Place place = placeAt(reg, position);
      if (place.isRegister()) {
        reg = place.number;
        return;
      }
      reg = function_.floatRegister(reg) ? target_.floatScratch[floatScratch++]
                                         : target_.scratch[scratch++];
      emitMove(moveOf(value, Place::inRegister(reg), place));
      loaded.push_back({value, reg});
    };
    Reg def = instr.def;
    Place to = def == kNoReg ? Place{} : placeAt(def, position + 1);
    if (instr.op == MOp::Move) {
      std::vector<PlaceMove> moves = {moveOf(def, to, placeAt(instr.a, position))};
      if (to.isRegister() && isStoredEarly(def)) {
        moves.push_back(moveOf(def, home(def), moves[0].from));
      }
      return emitMoves(std::move(moves));
    }
    if (instr.op == MOp::Select && !hasEnoughScratch(instr, position)) {
      // The comparison on its own first. Then only its result is needed.
      MInstr set{.op = MOp::Set, .a = instr.a, .b = instr.b, .imm = instr.imm,
                 .cond = instr.cond, .from = instr.from};
      read(set.a);
      read(set.b);
      set.def = instr.a = target_.scratch[0];
      output_->push_back(std::move(set));
      instr.b = kNoReg;
      instr.imm = 0;
      instr.cond = Cond::NotEqual;
      loaded.clear();
      scratch = 1;
      floatScratch = 0;
    }
    read(instr.a);
    read(instr.b);
    read(instr.c);
    read(instr.d);
    if (def != kNoReg) {
      Reg helper = function_.floatRegister(def) ? target_.floatScratch[0] : target_.scratch[0];
      instr.def = to.isRegister() ? to.number : helper;
    }
    Reg result = instr.def;
    output_->push_back(std::move(instr));
    if (to.isSlot() || isStoredEarly(def)) {
      output_->push_back({.op = MOp::StoreSlot, .a = result, .imm = slot_[index(def)],
                          .isPair = function_.holdsPair(def)});
    }
  }

  bool isStoredEarly(Reg reg) const {
    return isVirtual(reg) && needsSlot_[index(reg)] && !storedLate_[index(reg)];
  }

  // Whether all operands that are not in registers can be in scratch registers together.
  bool hasEnoughScratch(const MInstr& instr, int position) const {
    std::set<Reg> integers, floats;
    for (Reg reg : {instr.a, instr.b, instr.c, instr.d}) {
      if (!isVirtual(reg) || placeAt(reg, position).isRegister()) continue;
      (function_.floatRegister(reg) ? floats : integers).insert(reg);
    }
    size_t floatScratch = std::ranges::count_if(target_.floatScratch,
                                                [](Reg reg) { return reg != kNoReg; });
    return integers.size() <= target_.scratch.size() && floats.size() <= floatScratch;
  }

  // Phis, and values that are in one place at the end of a block and in another one
  // at the start of the next.
  void connectBlocks() {
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      MBlock& block = function_.blocks[b];
      int start = live_.blockStart[b];
      for (size_t p = 0; p < block.preds.size(); ++p) {
        int pred = block.preds[p];
        int end = live_.blockStart[pred + 1] - 1;
        std::vector<PlaceMove> moves;
        for (Reg reg : live_.liveIn[b]) {
          Place to = placeAt(reg, start);
          if (!to.isRegister() && !storedLate_[index(reg)]) continue;  // it is up to date
          moves.push_back(moveOf(reg, to, placeAt(reg, end)));
        }
        for (const MPhi& phi : block.phis) {
          Place from = placeAt(phi.args[p], end);
          Place to = placeAt(phi.def, start);
          moves.push_back(moveOf(phi.def, to, from));
          // If it is the same value, its slot is up to date.
          if (to.isRegister() && isStoredEarly(phi.def) && phi.args[p] != phi.def) {
            moves.push_back(moveOf(phi.def, home(phi.def), from));
          }
        }
        // Edges have been split, so one of the two blocks belongs to this edge alone.
        std::vector<MInstr> code;
        output_ = &code;
        emitMoves(std::move(moves));
        if (function_.blocks[pred].succs.size() == 1) {
          auto& instrs = function_.blocks[pred].instrs;
          instrs.insert(instrs.end() - 1, code.begin(), code.end());
        } else {
          block.instrs.insert(block.instrs.begin(), code.begin(), code.end());
        }
      }
      block.phis.clear();
    }
  }

  // Does several moves "at the same time": no move may overwrite a place that another
  // one still has to read.
  void emitMoves(std::vector<PlaceMove> moves) {
    std::erase_if(moves, [](const PlaceMove& move) { return move.to == move.from; });
    while (!moves.empty()) {
      auto ready = std::ranges::find_if(moves, [&](const PlaceMove& move) {
        return std::ranges::none_of(
            moves, [&](const PlaceMove& other) { return other.from == move.to; });
      });
      if (ready != moves.end()) {
        emitMove(*ready);
        moves.erase(ready);
        continue;
      }
      // Only cycles are left. Free one place by moving its value to a scratch
      // register. The other scratch register is for moves between slots.
      Place blocked = moves.front().to;
      bool asFloat = false;
      bool asPair = false;
      for (const PlaceMove& move : moves) {
        if (move.from != blocked) continue;
        asFloat = move.isFloat;
        asPair |= move.isPair;
      }
      Place helper = Place::inRegister(asFloat ? target_.floatScratch[1] : target_.scratch[1]);
      emitMove({helper, blocked, asFloat, asPair});
      for (PlaceMove& move : moves) {
        if (move.from == blocked) move.from = helper;
      }
    }
  }

  void emitMove(const PlaceMove& move) {
    if (!move.to.isRegister() && !move.from.isRegister()) {
      Place helper =
          Place::inRegister(move.isFloat ? target_.floatScratch[0] : target_.scratch[0]);
      emitMove({helper, move.from, move.isFloat, move.isPair});
      emitMove({move.to, helper, move.isFloat, move.isPair});
      return;
    }
    if (move.from.kind == Place::Kind::Constant) {
      output_->push_back(*constants_[move.from.number]);
      output_->back().def = move.to.number;
      return;
    }
    MInstr out{.op = MOp::Move, .isPair = move.isPair};
    if (move.to.isSlot()) {
      out.op = MOp::StoreSlot;
      out.imm = move.to.number;
    } else {
      out.def = move.to.number;
    }
    if (move.from.isSlot()) {
      out.op = MOp::LoadSlot;
      out.imm = move.from.number;
    } else {
      out.a = move.from.number;
    }
    output_->push_back(std::move(out));
  }

  MFunction& function_;
  const Target& target_;
  Liveness live_;
  std::vector<std::vector<Reg>> hints_;  // by value
  std::vector<std::optional<MInstr>> constants_;  // by value: how to compute it, if it is one
  std::vector<bool> needsSlot_;          // by value
  std::vector<bool> isAlwaysStored_;     // by value. Its slot has to be up to date all the time
  std::vector<bool> storedLate_;         // by value. Its slot is written when it leaves
  std::vector<int> slot_;                // by value, or -1
  std::vector<std::vector<std::unique_ptr<Interval>>> pieces_;  // by value
  std::priority_queue<Interval*, std::vector<Interval*>, StartsLater> unhandled_{{*this}};
  std::vector<Interval*> active_;        // have a register and end after the current position
  std::vector<MInstr>* output_ = nullptr;
};

// The registers that the function has to save for its caller, because it writes them.
RegMask findSavedRegisters(const MFunction& function, const Target& target) {
  RegMask allocatable = 0;
  RegMask written = 0;
  for (Reg reg : target.allocatable) allocatable |= maskOf(reg);
  for (const MBlock& block : function.blocks) {
    for (const MInstr& instr : block.instrs) {
      if (instr.def != kNoReg) written |= maskOf(instr.def);
    }
  }
  return written & allocatable & ~target.callerSaved;
}

}  // namespace

void allocateRegisters(MFunction& function, const Target& target) {
  separateEarlyExit(function);
  coalescePhis(function, target);
  Allocator(function, target).run();
  removeDeadMoves(function);
  function.savedRegisters = findSavedRegisters(function, target);
  checkEarlyExit(function);
}

}  // namespace loonie::native
