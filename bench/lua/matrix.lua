-- The product of two matrices, written down in the usual way: float loops over two arrays.
local function multiply(a, b)
  local n = #a
  local product = {}
  for i = 1, n do
    local row = {}
    for j = 1, n do row[j] = 0.0 end
    for k = 1, n do
      for j = 1, n do row[j] = row[j] + a[i][k] * b[k][j] end
    end
    product[i] = row
  end
  return product
end

-- Arrays start at 1 here, and the matrix at 0.
local function example(n)
  local matrix = {}
  for i = 1, n do
    matrix[i] = {}
    for j = 1, n do matrix[i][j] = (i - 1) * (j - 1) % 7 / 7.0 end
  end
  return matrix
end

local n = 300
local matrix = example(n)
local sum = 0.0
for round = 0, 5 do
  local product = multiply(matrix, matrix)
  sum = sum + product[round + 2][n - round]
end
print(string.format("%.17g", sum))
