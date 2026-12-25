# The product of two matrices, written down in the usual way: float loops over two arrays.
def multiply(a, b):
    n = len(a)
    product = []
    for i in range(n):
        row = [0.0] * n
        for k in range(n):
            for j in range(n):
                row[j] = row[j] + a[i][k] * b[k][j]
        product.append(row)
    return product


def example(n):
    return [[float(i * j % 7) / 7.0 for j in range(n)] for i in range(n)]


def main():
    n = 300
    matrix = example(n)
    total = 0.0
    for turn in range(6):
        product = multiply(matrix, matrix)
        total = total + product[turn + 1][n - 1 - turn]
    print(total)


main()
