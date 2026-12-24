# Builds and walks many small trees: allocation and garbage collection.
class Tree:
    __slots__ = ("left", "right")

    def __init__(self, left, right):
        self.left = left
        self.right = right


def build(depth):
    if depth == 0:
        return Tree(None, None)
    return Tree(build(depth - 1), build(depth - 1))


def count(tree):
    if tree.left is None:
        return 1
    return 1 + count(tree.left) + count(tree.right)


def main():
    max_depth = 16
    long_lived = build(max_depth)
    depth = 4
    while depth <= max_depth:
        rounds = 1
        for _ in range(max_depth - depth + 4):
            rounds = rounds * 2
        total = 0
        for _ in range(rounds):
            total = total + count(build(depth))
        print(rounds, "trees of depth", depth, "nodes", total)
        depth = depth + 2
    print("long lived nodes", count(long_lived))


main()
