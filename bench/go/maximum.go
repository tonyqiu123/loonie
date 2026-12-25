// The largest number of an array, and how many are above a limit: loops with an `if`.
package main

import "fmt"

func largest(values []int) int {
	best := values[0]
	for _, value := range values {
		if value > best {
			best = value
		}
	}
	return best
}

func countAbove(values []int, limit int) int {
	count := 0
	for _, value := range values {
		if value > limit {
			count++
		}
	}
	return count
}

func main() {
	values := make([]int, 2000)
	for i := range values {
		values[i] = i * 7919 % 100003
	}
	sum := 0
	for round := 0; round < 60000; round++ {
		sum += largest(values) + countAbove(values, round)
		values[round%len(values)]++
	}
	fmt.Println(sum)
}
