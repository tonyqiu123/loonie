// The product of two matrices, written down in the usual way: float loops over two arrays.
package main

import "fmt"

// Go may join a multiplication and an addition into one step on arm64, which changes the
// last digits. The conversion to float64 asks for a rounding after every operation, like
// the other languages have.

func multiply(a, b [][]float64) [][]float64 {
	n := len(a)
	product := make([][]float64, n)
	for i := range product {
		row := make([]float64, n)
		for k := range b {
			for j := range row {
				row[j] += float64(a[i][k] * b[k][j])
			}
		}
		product[i] = row
	}
	return product
}

func example(n int) [][]float64 {
	matrix := make([][]float64, n)
	for i := range matrix {
		row := make([]float64, n)
		for j := range row {
			row[j] = float64(i*j%7) / 7.0
		}
		matrix[i] = row
	}
	return matrix
}

func main() {
	n := 300
	matrix := example(n)
	sum := 0.0
	for round := 0; round < 6; round++ {
		product := multiply(matrix, matrix)
		sum += product[round+1][n-1-round]
	}
	fmt.Println(sum)
}
