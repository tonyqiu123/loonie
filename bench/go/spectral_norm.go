// Spectral norm of an infinite matrix: float math, arrays and small calls.
package main

import (
	"fmt"
	"math"
)

func element(i, j int) float64 {
	return 1.0 / float64((i+j)*(i+j+1)/2+i+1)
}

// Go may join a multiplication and an addition into one step on arm64, which changes the
// last digits. The conversions to float64 ask for a rounding after every operation, like
// the other languages have.

func multiply(v, out []float64) {
	for i := range v {
		sum := 0.0
		for j := range v {
			sum += float64(element(i, j) * v[j])
		}
		out[i] = sum
	}
}

func multiplyTransposed(v, out []float64) {
	for i := range v {
		sum := 0.0
		for j := range v {
			sum += float64(element(j, i) * v[j])
		}
		out[i] = sum
	}
}

func spectralNorm(n int) float64 {
	u := make([]float64, n)
	v := make([]float64, n)
	scratch := make([]float64, n)
	for i := range u {
		u[i] = 1.0
	}
	for round := 0; round < 10; round++ {
		multiply(u, scratch)
		multiplyTransposed(scratch, v)
		multiply(v, scratch)
		multiplyTransposed(scratch, u)
	}
	vBv, vv := 0.0, 0.0
	for i := range u {
		vBv += float64(u[i] * v[i])
		vv += float64(v[i] * v[i])
	}
	return math.Sqrt(vBv / vv)
}

func main() {
	fmt.Println(spectralNorm(1200))
}
