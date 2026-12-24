// Sieve of Eratosthenes: tight integer loops over one big array.
package main

import "fmt"

func countPrimes(limit int) int {
	isPrime := make([]bool, limit+1)
	for i := range isPrime {
		isPrime[i] = true
	}
	count := 0
	for i := 2; i <= limit; i++ {
		if !isPrime[i] {
			continue
		}
		count++
		for multiple := i * i; multiple <= limit; multiple += i {
			isPrime[multiple] = false
		}
	}
	return count
}

func main() {
	fmt.Println(countPrimes(10000000))
}
