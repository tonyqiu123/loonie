# Sieve of Eratosthenes: tight integer loops over one big array.
def count_primes(limit):
    is_prime = [True] * (limit + 1)
    count = 0
    for i in range(2, limit + 1):
        if is_prime[i]:
            count = count + 1
            multiple = i * i
            while multiple <= limit:
                is_prime[multiple] = False
                multiple = multiple + i
    return count


print(count_primes(10000000))
