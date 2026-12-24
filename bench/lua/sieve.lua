-- Sieve of Eratosthenes: tight integer loops over one big array.
local function countPrimes(limit)
  local isPrime = {}
  for i = 1, limit do isPrime[i] = true end
  local count = 0
  for i = 2, limit do
    if isPrime[i] then
      count = count + 1
      for multiple = i * i, limit, i do isPrime[multiple] = false end
    end
  end
  return count
end

print(countPrimes(20000000))
