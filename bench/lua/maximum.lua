-- The largest number of an array, and how many are above a limit: loops with an `if`.
local function largest(values)
  local best = values[1]
  for i = 1, #values do
    if values[i] > best then best = values[i] end
  end
  return best
end

local function countAbove(values, limit)
  local count = 0
  for i = 1, #values do
    if values[i] > limit then count = count + 1 end
  end
  return count
end

-- Arrays start at 1 here, and the numbers are made from 0.
local values = {}
for i = 1, 2000 do values[i] = (i - 1) * 7919 % 100003 end
local sum = 0
for round = 0, 59999 do
  sum = sum + largest(values) + countAbove(values, round)
  local i = round % #values + 1
  values[i] = values[i] + 1
end
print(string.format("%.0f", sum))
