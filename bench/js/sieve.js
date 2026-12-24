// Sieve of Eratosthenes: tight integer loops over one big array.
function countPrimes(limit) {
  const isPrime = new Uint8Array(limit + 1).fill(1);
  let count = 0;
  for (let i = 2; i <= limit; i++) {
    if (!isPrime[i]) continue;
    count++;
    for (let multiple = i * i; multiple <= limit; multiple += i) isPrime[multiple] = 0;
  }
  return count;
}

console.log(countPrimes(20000000));
