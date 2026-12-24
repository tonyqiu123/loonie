#include "heap.h"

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
};

}  // namespace

TEST(heap_frees_what_no_root_reaches) {
  Fixture f;
  f.roots.push_back(f.heap.newString("kept"));
  f.heap.newString("lost");
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);
  CHECK_EQ(static_cast<StringObject*>(f.roots[0])->text, "kept");
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 2u);
  CHECK_EQ(f.heap.stats().bytes, 0u);
}

TEST(heap_follows_references) {
  Fixture f;
  ArrayObject* array = f.heap.newArray(true);
  f.roots.push_back(array);
  f.heap.push(array, Value::ofRef(f.heap.newString("item")));
  CellObject* cell = f.heap.newCell(Value::ofRef(f.heap.newString("in a cell")), true);
  f.heap.push(array, Value::ofRef(cell));
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 0u);
}

TEST(heap_does_not_mistake_numbers_for_references) {
  Fixture f;
  ArrayObject* numbers = f.heap.newArray(false);
  f.roots.push_back(numbers);
  // The number has the same bits as a pointer to an object that is garbage.
  StringObject* garbage = f.heap.newString("garbage");
  f.heap.push(numbers, Value::ofInt(static_cast<int64_t>(Value::ofRef(garbage).bits())));
  f.heap.collect();
  CHECK_EQ(f.heap.stats().objectsFreed, 1u);
}

TEST(heap_frees_cycles) {
  TypeTable types;
  Type* node = types.newStruct("Node");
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
  ArrayObject* array = f.heap.newArray(false);
  f.roots.push_back(array);
  size_t before = f.heap.stats().bytes;
  for (int i = 0; i < 1000; ++i) f.heap.push(array, Value::ofInt(i));
  CHECK(f.heap.stats().bytes - before >= 8000);
  f.roots.clear();
  f.heap.collect();
  CHECK_EQ(f.heap.stats().bytes, 0u);
}
