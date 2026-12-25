# The largest number of an array, and how many are above a limit: loops with an `if`.
def largest(values):
    best = values[0]
    for value in values:
        if value > best:
            best = value
    return best


def count_above(values, limit):
    count = 0
    for value in values:
        if value > limit:
            count = count + 1
    return count


def main():
    values = [i * 7919 % 100003 for i in range(2000)]
    total = 0
    for turn in range(60000):
        total = total + largest(values) + count_above(values, turn)
        i = turn % len(values)
        values[i] = values[i] + 1
    print(total)


main()
