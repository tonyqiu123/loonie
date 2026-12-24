// Builds a long string one character at a time and scans it, a hundred times.
package main

import (
	"fmt"
	"strings"
)

func build(n int) string {
	const letters = "abcdefghij"
	var text strings.Builder
	for i := 0; i < n; i++ {
		text.WriteByte(letters[i%10])
	}
	return text.String()
}

func countLetter(text string, letter byte) int {
	count := 0
	for i := 0; i < len(text); i++ {
		if text[i] == letter {
			count++
		}
	}
	return count
}

func main() {
	count := 0
	for i := 0; i < 100; i++ {
		count += countLetter(build(1000000), 'c')
	}
	fmt.Println(count)
}
