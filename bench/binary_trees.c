// Builds and walks many small trees: malloc and free.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct Tree {
  struct Tree* left;
  struct Tree* right;
} Tree;

static Tree* build(int64_t depth) {
  Tree* tree = malloc(sizeof(Tree));
  if (depth == 0) {
    tree->left = tree->right = NULL;
  } else {
    tree->left = build(depth - 1);
    tree->right = build(depth - 1);
  }
  return tree;
}

static int64_t count(const Tree* tree) {
  if (!tree->left) return 1;
  return 1 + count(tree->left) + count(tree->right);
}

static void release(Tree* tree) {
  if (tree->left) {
    release(tree->left);
    release(tree->right);
  }
  free(tree);
}

int main(int argc, char** argv) {
  int64_t maxDepth = argc > 1 ? atoi(argv[1]) : 16;
  Tree* longLived = build(maxDepth);
  for (int64_t depth = 4; depth <= maxDepth; depth += 2) {
    int64_t rounds = INT64_C(1) << (maxDepth - depth + 4);
    int64_t total = 0;
    for (int64_t i = 0; i < rounds; i++) {
      Tree* tree = build(depth);
      total += count(tree);
      release(tree);
    }
    printf("%" PRId64 " trees of depth %" PRId64 " nodes %" PRId64 "\n", rounds, depth, total);
  }
  printf("long lived nodes %" PRId64 "\n", count(longLived));
  release(longLived);
}
