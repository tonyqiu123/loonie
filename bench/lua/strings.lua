-- Builds a long string one character at a time and scans it, a hundred times.
local function build(n)
  local letters = "abcdefghij"
  local parts = {}
  for i = 0, n - 1 do
    local at = i % 10 + 1
    parts[#parts + 1] = letters:sub(at, at)
  end
  return table.concat(parts)
end

local function countLetter(text, letter)
  local count = 0
  for i = 1, #text do
    if text:sub(i, i) == letter then count = count + 1 end
  end
  return count
end

local count = 0
for i = 1, 100 do count = count + countLetter(build(1000000), "c") end
print(count)
