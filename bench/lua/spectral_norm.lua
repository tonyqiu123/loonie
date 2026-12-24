-- Spectral norm of an infinite matrix: float math, arrays and small calls.
local function element(i, j)
  return 1.0 / ((i + j) * (i + j + 1) / 2 + i + 1)
end

-- Arrays start at 1 here, and the matrix at 0.
local function multiply(v, out)
  for i = 1, #v do
    local sum = 0.0
    for j = 1, #v do sum = sum + element(i - 1, j - 1) * v[j] end
    out[i] = sum
  end
end

local function multiplyTransposed(v, out)
  for i = 1, #v do
    local sum = 0.0
    for j = 1, #v do sum = sum + element(j - 1, i - 1) * v[j] end
    out[i] = sum
  end
end

local function spectralNorm(n)
  local u, v, scratch = {}, {}, {}
  for i = 1, n do u[i], v[i], scratch[i] = 1.0, 0.0, 0.0 end
  for _ = 1, 10 do
    multiply(u, scratch)
    multiplyTransposed(scratch, v)
    multiply(v, scratch)
    multiplyTransposed(scratch, u)
  end
  local vBv, vv = 0.0, 0.0
  for i = 1, n do
    vBv = vBv + u[i] * v[i]
    vv = vv + v[i] * v[i]
  end
  return math.sqrt(vBv / vv)
end

print(string.format("%.17g", spectralNorm(1200)))
