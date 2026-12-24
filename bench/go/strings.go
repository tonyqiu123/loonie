// Builds a long string one character at a time, then scans it.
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
	fmt.Println(countLetter(build(200000), 'c'))
}
