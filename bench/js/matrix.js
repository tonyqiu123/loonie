// The product of two matrices, written down in the usual way: float loops over two arrays.
function multiply(a, b) {
  const n = a.length;
  const product = [];
  for (let i = 0; i < n; i++) {
    const row = new Float64Array(n);
    for (let k = 0; k < n; k++) {
      for (let j = 0; j < n; j++) row[j] += a[i][k] * b[k][j];
    }
    product.push(row);
  }
  return product;
}

function example(n) {
  const matrix = [];
  for (let i = 0; i < n; i++) {
    const row = new Float64Array(n);
    for (let j = 0; j < n; j++) row[j] = ((i * j) % 7) / 7;
    matrix.push(row);
  }
  return matrix;
}

const n = 300;
const matrix = example(n);
let sum = 0;
for (let round = 0; round < 6; round++) {
  const product = multiply(matrix, matrix);
  sum += product[round + 1][n - 1 - round];
}
console.log(sum);
