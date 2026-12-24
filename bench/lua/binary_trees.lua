-- Builds and walks many small trees: allocation and garbage collection.
local function build(depth)
  if depth == 0 then return {} end
  return { left = build(depth - 1), right = build(depth - 1) }
end

local function count(tree)
  if not tree.left then return 1 end
  return 1 + count(tree.left) + count(tree.right)
end

local maxDepth = 16
local longLived = build(maxDepth)
for depth = 4, maxDepth, 2 do
  local rounds = 2 ^ (maxDepth - depth + 4)
  local total = 0
  for _ = 1, rounds do total = total + count(build(depth)) end
  io.write(string.format("%d trees of depth %d nodes %d\n", rounds, depth, total))
end
io.write(string.format("long lived nodes %d\n", count(longLived)))
