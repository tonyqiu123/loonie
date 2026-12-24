# Spectral norm of an infinite matrix: float math, arrays and small calls.
from math import sqrt


def element(i, j):
    return 1.0 / float((i + j) * (i + j + 1) // 2 + i + 1)


def multiply(v, out):
    for i in range(len(v)):
        total = 0.0
        for j in range(len(v)):
            total = total + element(i, j) * v[j]
        out[i] = total


def multiply_transposed(v, out):
    for i in range(len(v)):
        total = 0.0
        for j in range(len(v)):
            total = total + element(j, i) * v[j]
        out[i] = total


def spectral_norm(n):
    u = [1.0] * n
    v = [0.0] * n
    scratch = [0.0] * n
    for _ in range(10):
        multiply(u, scratch)
        multiply_transposed(scratch, v)
        multiply(v, scratch)
        multiply_transposed(scratch, u)
    vbv = 0.0
    vv = 0.0
    for i in range(n):
        vbv = vbv + u[i] * v[i]
        vv = vv + v[i] * v[i]
    return sqrt(vbv / vv)


print(spectral_norm(1200))
