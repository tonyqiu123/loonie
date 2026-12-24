// Builds and walks many small trees: allocation and garbage collection.
package main

import "fmt"

type Tree struct{ left, right *Tree }

func build(depth int) *Tree {
	if depth == 0 {
		return &Tree{}
	}
	return &Tree{build(depth - 1), build(depth - 1)}
}

func count(tree *Tree) int {
	if tree.left == nil {
		return 1
	}
	return 1 + count(tree.left) + count(tree.right)
}

func main() {
	const maxDepth = 16
	longLived := build(maxDepth)
	for depth := 4; depth <= maxDepth; depth += 2 {
		rounds := 1 << (maxDepth - depth + 4)
		total := 0
		for i := 0; i < rounds; i++ {
			total += count(build(depth))
		}
		fmt.Println(rounds, "trees of depth", depth, "nodes", total)
	}
	fmt.Println("long lived nodes", count(longLived))
}
