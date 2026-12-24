// Builds and walks many small trees: allocation and garbage collection.
class Tree {
  constructor(left, right) {
    this.left = left;
    this.right = right;
  }
}

function build(depth) {
  if (depth === 0) return new Tree(null, null);
  return new Tree(build(depth - 1), build(depth - 1));
}

function count(tree) {
  if (tree.left === null) return 1;
  return 1 + count(tree.left) + count(tree.right);
}

const maxDepth = 16;
const longLived = build(maxDepth);
for (let depth = 4; depth <= maxDepth; depth += 2) {
  const rounds = 1 << (maxDepth - depth + 4);
  let total = 0;
  for (let i = 0; i < rounds; i++) total += count(build(depth));
  console.log(`${rounds} trees of depth ${depth} nodes ${total}`);
}
console.log(`long lived nodes ${count(longLived)}`);
