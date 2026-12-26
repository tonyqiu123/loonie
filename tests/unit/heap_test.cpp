#include "heap.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <random>
#include <set>
#include <utility>

#include "test.h"

using namespace loonie;

namespace {

// A heap whose roots are simply a list.
struct Fixture {
  std::vector<Object*> roots;
  Heap heap{[this] {
              for (Object* root : roots) heap.mark(root);
            },
            {}};

  // Long enough to get a buffer of its own: `length` times 'a', and then 'b'.
  StringObject* inBuffer(size_t length) {
    return heap.newConcat(heap.newString(std::string(length, 'a')), heap.oneByte('b'));
  }
};

}  // namespace

TEST(heap_frees_what_no_root_reaches) {
  Fixture f;
  f.roots.push_back(f.heap.newString("kept"));
  f.heap.newString("lost");
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);
  CHECK_EQ(static_cast<StringObject*>(f.roots[0])->view(), "kept");
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 2u);
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_follows_references) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(ItemKind::Ref);
  f.roots.push_back(array);
  f.heap.push(array, Value::ofRef(f.heap.newString("item")));
  CellObject* cell = f.heap.newCell(Value::ofRef(f.heap.newString("in a cell")), true);
  f.heap.push(array, Value::ofRef(cell));
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 0u);
}

TEST(heap_does_not_mistake_numbers_for_references) {
  Fixture f;
  ArrayObject* numbers = f.heap.newArray(ItemKind::Word);
  f.roots.push_back(numbers);
  // The number has the same bits as a pointer to an object that is garbage.
  StringObject* garbage = f.heap.newString("garbage");
  f.heap.push(numbers, Value::ofInt(static_cast<int64_t>(Value::ofRef(garbage).bits())));
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);
}

TEST(heap_frees_cycles) {
  TypeTable types;
  Type* node = types.declared(Type::Kind::Struct, "Node", {}, 0, {});
  node->fields = {{"next", node}};
  node->refFields = {0};
  Fixture f;
  StructObject* a = f.heap.newStruct(node);
  a->fields()[0] = Value();
  f.roots.push_back(a);
  StructObject* b = f.heap.newStruct(node);
  b->fields()[0] = Value::ofRef(a);
  a->fields()[0] = Value::ofRef(b);
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 0u);
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 2u);
}

TEST(heap_marks_long_lists_without_recursion) {
  Fixture f;
  f.roots.push_back(nullptr);
  for (int i = 0; i < 300000; ++i) {
    f.roots[0] = f.heap.newCell(Value::ofRef(f.roots[0]), true);
  }
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 0u);
}

TEST(heap_counts_array_growth) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(ItemKind::Word);
  f.roots.push_back(array);
  size_t before = f.heap.stats().bytes;
  for (int i = 0; i < 1000; ++i) f.heap.push(array, Value::ofInt(i));
  CHECK(f.heap.stats().bytes - before >= 8000);
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_appends_in_place) {
  Fixture f;
  StringObject* text = f.heap.newString(std::string(100, 'a'));
  f.roots.push_back(text);
  StringObject* longer = f.heap.newConcat(text, f.heap.oneByte('b'));
  f.roots.push_back(longer);
  CHECK(longer->data != text->data);  // `text` has no buffer, so this was a copy

  StringObject* longest = f.heap.newConcat(longer, f.heap.oneByte('c'));
  CHECK(longest->data == longer->data);
  CHECK_EQ(longer->view(), std::string(100, 'a') + "b");
  CHECK_EQ(longest->view(), std::string(100, 'a') + "bc");
}

TEST(heap_copies_when_two_strings_grow_from_one) {
  Fixture f;
  StringObject* base = f.inBuffer(100);
  StringObject* first = f.heap.newConcat(base, f.heap.oneByte('1'));
  StringObject* second = f.heap.newConcat(base, f.heap.oneByte('2'));
  CHECK(first->data == base->data);
  CHECK(second->data != base->data);
  CHECK_EQ(first->view().back(), '1');
  CHECK_EQ(second->view().back(), '2');
  CHECK_EQ(base->length, 101);
}

TEST(heap_appends_a_string_to_itself) {
  Fixture f;
  StringObject* text = f.inBuffer(99);
  StringObject* twice = f.heap.newConcat(text, text);
  CHECK_EQ(twice->view(), std::string(99, 'a') + "b" + std::string(99, 'a') + "b");
}

TEST(heap_keeps_a_buffer_while_a_string_uses_it) {
  Fixture f;
  StringObject* text = f.inBuffer(100);
  f.roots.push_back(text);
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);  // the 100 bytes on the left
  CHECK_EQ(text->view(), std::string(100, 'a') + "b");
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 3u);
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_builds_a_long_string_in_linear_space) {
  Fixture f;
  f.roots.push_back(f.heap.newString(""));
  for (int i = 0; i < 100000; ++i) {
    f.roots[0] = f.heap.newConcat(static_cast<StringObject*>(f.roots[0]), f.heap.oneByte('x'));
  }
  CHECK_EQ(static_cast<StringObject*>(f.roots[0])->length, 100000);
  // Without shared buffers this would have taken 5 GB in total.
  CHECK(f.heap.stats().peakBytes < 3000000);
}

TEST(heap_copies_a_short_slice) {
  Fixture f;
  StringObject* text = f.heap.newString(std::string(100, 'a') + "bcd");
  StringObject* end = f.heap.newSlice(text, 100, 103);
  f.roots.push_back(end);
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);  // `text`, which nobody needs any more
  CHECK_EQ(end->view(), "bcd");
  CHECK(f.heap.newSlice(end, 0, 3) == end);
  CHECK(f.heap.newSlice(end, 1, 2) == f.heap.oneByte('c'));
}

TEST(heap_shares_the_bytes_of_a_long_slice) {
  Fixture f;
  StringObject* text = f.heap.newString(std::string(100, 'a') + std::string(100, 'b'));
  StringObject* part = f.heap.newSlice(text, 50, 150);
  StringObject* inner = f.heap.newSlice(part, 10, 90);
  CHECK(inner->data == text->data + 60);
  f.roots.push_back(inner);
  f.heap.collect();
  // `inner` keeps the owner of the bytes, and not the slice it was made from.
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);
  CHECK_EQ(inner->view(), std::string(40, 'a') + std::string(40, 'b'));
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_never_appends_into_the_text_behind_a_slice) {
  Fixture f;
  StringObject* text = f.inBuffer(100);
  StringObject* start = f.heap.newSlice(text, 0, 80);
  StringObject* longer = f.heap.newConcat(start, f.heap.oneByte('c'));
  CHECK_EQ(longer->view(), std::string(80, 'a') + "c");
  CHECK_EQ(text->view(), std::string(100, 'a') + "b");
  // A slice that ends where the buffer ends can go on there.
  StringObject* end = f.heap.newSlice(text, 20, 101);
  CHECK(f.heap.newConcat(end, f.heap.oneByte('d'))->data == end->data);
  CHECK_EQ(text->length, 101);
}

TEST(heap_copies_a_slice_of_an_array) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(ItemKind::Word);
  f.roots.push_back(array);
  for (int i = 0; i < 10; ++i) f.heap.push(array, Value::ofInt(i));
  ArrayObject* slice = f.heap.newSlice(array, 2, 5);
  slice->items[0] = Value::ofInt(99);
  CHECK_EQ(slice->size, 3);
  CHECK_EQ(array->items[2].asInt(), 2);
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

// Objects of all sizes that refer to each other at random, checked against a copy of
// the graph. A cell that is freed too early gets overwritten by a later object, which
// shows in its number or its links.
TEST(heap_keeps_exactly_what_is_reachable) {
  std::mt19937 random(1);
  auto below = [&](size_t n) { return static_cast<size_t>(random() % n); };
  TypeTable types;
  std::vector<Type*> layouts;  // a number, two references, and some more numbers
  for (int words = 3; words <= 90; words += 7) {
    std::string name = "Node" + std::to_string(words);
    Type* type = layouts.emplace_back(types.declared(Type::Kind::Struct, name, {}, words, {}));
    type->fields.assign(words, {"number", types.intType});
    type->fields[1].type = type->fields[2].type = type;
    type->refFields = {1, 2};
  }

  struct Node {
    StructObject* object;
    Node* links[2];
    bool seen;
  };
  Fixture f;
  std::vector<std::unique_ptr<Node>> nodes;
  std::vector<Node*> roots(20, nullptr);
  for (int round = 0; round < 40; ++round) {
    for (int i = 0; i < 1500; ++i) {
      const Type* type = layouts[below(layouts.size())];
      auto node = std::make_unique<Node>(Node{f.heap.newStruct(type), {}, false});
      size_t words = type->fields.size();
      for (size_t w = 0; w < words; ++w) {
        node->object->fields()[w] = Value::ofInt(reinterpret_cast<intptr_t>(node.get()));
      }
      for (Node*& link : node->links) {
        link = roots[below(roots.size())];
        node->object->fields()[&link - node->links + 1] =
            Value::ofRef(link ? link->object : nullptr);
      }
      Node*& root = roots[below(roots.size())];
      root = below(8) == 0 ? nullptr : node.get();
      nodes.push_back(std::move(node));

      f.roots.clear();
      for (Node* kept : roots) f.roots.push_back(kept ? kept->object : nullptr);
    }
    f.heap.collect();

    std::vector<Node*> work = roots;
    size_t reachable = 0;
    bool intact = true;
    while (!work.empty()) {
      Node* node = work.back();
      work.pop_back();
      if (!node || std::exchange(node->seen, true)) continue;
      ++reachable;
      Value* fields = node->object->fields();
      for (size_t w = 0; w < node->object->type->fields.size(); ++w) {
        if (w == 1 || w == 2) {
          Node* link = node->links[w - 1];
          intact &= fields[w].asRef() == (link ? link->object : nullptr);
          work.push_back(link);
        } else {
          intact &= fields[w].asInt() == reinterpret_cast<intptr_t>(node);
        }
      }
    }
    CHECK(intact);
    std::erase_if(nodes, [](const auto& node) { return !std::exchange(node->seen, false); });
    CHECK_EQ(nodes.size(), reachable);
    CHECK_EQ(f.heap.stats().objectsFreed, 1500u * (round + 1) - reachable);
  }
}

TEST(heap_uses_freed_cells_again) {
  Fixture f;
  for (int i = 0; i < 1000000; ++i) f.heap.newCell(Value::ofInt(i), false);
  // 16 MB in total, of which nothing stays alive.
  CHECK(f.heap.stats().collections > 0);
  CHECK(f.heap.stats().peakBytes <= 2 << 20);
}

// Blocks can come from the system in groups, and only a whole group can go back.
TEST(heap_gives_back_whole_groups_of_blocks) {
  BlockPool pool;
  std::vector<CellBlock*> blocks;
  for (int i = 0; i < 200; ++i) {
    blocks.push_back(pool.take(16));
    std::memset(blocks.back()->begin(), i, blocks.back()->end() - blocks.back()->begin());
  }
  CHECK(pool.size() >= 200);
  std::shuffle(blocks.begin(), blocks.end(), std::mt19937(1));
  std::vector<CellBlock*> kept(blocks.begin(), blocks.begin() + 3);
  std::vector<char> contents;
  for (CellBlock* block : kept) contents.push_back(*block->begin());
  for (size_t i = kept.size(); i < blocks.size(); ++i) pool.put(blocks[i]);

  pool.shrink(100);
  CHECK(pool.size() >= 103);
  CHECK(pool.size() < 103 + 32);
  pool.shrink(0);
  CHECK(pool.size() <= 3 * 32);
  for (size_t i = 0; i < kept.size(); ++i) {
    CHECK(std::all_of(kept[i]->begin(), kept[i]->end(), [&](char c) { return c == contents[i]; }));
    pool.put(kept[i]);
  }
  pool.shrink(0);
  CHECK_EQ(pool.size(), 0u);
}

TEST(heap_reads_its_limit) {
  CHECK_EQ(Heap::parseLimit("16").value_or(0), size_t{16} << 20);
  for (const char* wrong : {"", "0", "-1", "abc", "16MB", " 16", "1.5", "99999999999999999999",
                            "17592186044416"}) {
    CHECK(!Heap::parseLimit(wrong));
  }
}

TEST(heap_collects_less_often_with_more_alive) {
  auto collectionsWith = [](int alive) {
    Fixture f;
    for (int i = 0; i < alive; ++i) f.roots.push_back(f.heap.newCell(Value::ofInt(i), false));
    f.heap.collect();
    size_t before = f.heap.stats().collections;
    for (int i = 0; i < 4000000; ++i) f.heap.newCell(Value::ofInt(i), false);  // 64 MB
    return f.heap.stats().collections - before;
  };
  CHECK(collectionsWith(0) > 50);         // one for every MB
  CHECK_EQ(collectionsWith(500000), 2u);  // 8 MB are alive, so one for every 24 MB
}

TEST(heap_gives_large_objects_memory_of_their_own) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(ItemKind::Word);
  f.roots.push_back(array);
  for (int i = 0; i < 100000; ++i) f.heap.push(array, Value::ofInt(i));
  f.heap.collect();
  CHECK(array->items && ItemsObject::of(array->items)->place == Object::Place::Large);
  bool intact = true;
  for (int i = 0; i < 100000; ++i) intact &= array->items[i].asInt() == i;
  CHECK(intact);
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_puts_items_behind_their_array) {
  Fixture f;
  auto isIntact = [](ArrayObject* array, int length) {
    for (int i = 0; i < length; ++i) {
      if (array->get(i).asInt() != (i * 7 + length) % 100) return false;
    }
    return true;
  };
  for (ItemKind kind : {ItemKind::Word, ItemKind::Byte}) {
    for (int length : {1, 2, 3, 15, 16, 17, 59, 60, 61, 500, 512, 4096, 4097, 5000}) {
      ArrayObject* array = f.heap.newArray(kind, length);
      for (int i = 0; i < length; ++i) array->set(i, Value::ofInt((i * 7 + length) % 100));
      f.roots.push_back(array);
    }
  }
  // Rounds of collections, with new objects in between that would overwrite freed memory.
  for (int round = 0; round < 3; ++round) {
    f.heap.collect();
    for (int i = 0; i < 1000; ++i) f.heap.newArray(ItemKind::Byte, i)->setAll(Value::ofInt(0));
    for (Object* root : f.roots) {
      auto* array = static_cast<ArrayObject*>(root);
      size_t bytes = array->size * array->itemSize();
      if (round == 0) {
        CHECK_EQ(array->holdsItems(), bytes <= 4096);
        CHECK(!array->holdsItems() || reinterpret_cast<uintptr_t>(array->items) % 16 == 0);
      }
      CHECK(isIntact(array, static_cast<int>(array->size)));
    }
  }
  // They move out when the array grows.
  for (Object* root : f.roots) {
    auto* array = static_cast<ArrayObject*>(root);
    int length = static_cast<int>(array->size);
    while (array->size < array->capacity) f.heap.push(array, Value::ofInt(0));
    f.heap.push(array, Value::ofInt(1));
    CHECK(!array->holdsItems());
    CHECK(isIntact(array, length));
  }
  f.heap.collect();
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_gives_arrays_room_in_few_sizes) {
  for (ItemKind kind : {ItemKind::Word, ItemKind::Byte}) {
    Fixture f;
    std::set<int64_t> small;
    for (int64_t expected : {1, 2, 3, 4, 5, 7, 8, 11, 12, 20, 23, 24, 40, 47, 60, 100, 500, 512}) {
      ArrayObject* array = f.heap.newArray(kind);
      f.roots.push_back(array);
      f.heap.grow(array, expected);
      CHECK(array->capacity >= expected);
      if (ItemsObject::of(array->items)->place == Object::Place::Large) {
        size_t unused = (array->capacity - expected) * array->itemSize();
        CHECK(unused < 16);  // only what is there anyway
      } else {
        small.insert(array->capacity);
      }
    }
    // Every size takes a block of its own, so there are not many: 5, 11, 23 and 47 words, and one
    // more where the next one would not be small any more.
    CHECK(small.size() <= 6);
    // It has at least twice the room of before, even if fewer items are expected.
    for (Object* root : f.roots) {
      auto* array = static_cast<ArrayObject*>(root);
      int64_t before = array->capacity;
      while (array->size < before) f.heap.push(array, Value::ofInt(1));
      f.heap.grow(array, 1);
      CHECK(array->capacity >= 2 * before);
    }
  }
}

TEST(heap_aligns_the_items_of_long_arrays) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(ItemKind::Word);
  f.roots.push_back(array);
  int large = 0;
  bool aligned = true;
  for (int i = 0; i < 100000; ++i) {
    f.heap.push(array, Value::ofInt(i));
    if (ItemsObject::of(array->items)->place != Object::Place::Large) continue;
    ++large;
    aligned &= reinterpret_cast<uintptr_t>(array->items) % 16 == 0;
  }
  CHECK(large > 99000 && aligned);
}

TEST(heap_reports_a_full_heap) {
  std::vector<Object*> roots;
  Heap heap{[&] {
              for (Object* root : roots) heap.mark(root);
            },
            {.maxBytes = 4 << 20}};
  bool full = false;
  try {
    for (int i = 0; i < 1000000; ++i) roots.push_back(heap.newCell(Value::ofInt(i), false));
  } catch (const OutOfMemory&) {
    full = true;
  }
  CHECK(full);
  // The limit counts what is alive, give or take a collection's worth of new cells.
  CHECK(roots.size() * sizeof(CellObject) > (4 << 20) * 9 / 10);
  CHECK(heap.stats().collections < 50);
  roots.clear();
  CHECK(heap.newCell(Value::ofInt(1), false) != nullptr);
}
