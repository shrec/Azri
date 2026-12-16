-- LuaJIT twin of copies.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: copying aggregate values. A Point
-- is a { x, y } table. In AZRI every points[k] read copies the copy-type struct
-- Point out of the list, so each such read here builds a new table
-- (copy_point); the list itself only moves, so the same table goes through all
-- three bump calls and bump rewrites element 1 in place.
-- N is the number of rounds; prints one checksum line.
-- Plain Lua numbers are exact: a round sums to about 1.5e3, so the total stays
-- near 3e7 at the run.py SIZES, far under 2^53.

local function copy_point(point)
  return { x = point.x, y = point.y }
end

local function build(count)
  local points = {}
  for i = 0, count - 1 do
    points[i + 1] = { x = i, y = i * 2 }
  end
  return points
end

local function bump(points, delta)
  local head = copy_point(points[1])
  points[1] = { x = head.x + delta, y = head.y }
  return points
end

local function scan(points)
  local total = 0
  for k = 1, #points do
    local p = copy_point(points[k])
    total = total + p.x + p.y
  end
  return total
end

local function round_sum(round)
  local first = build(32)
  local second = bump(first, round % 3)
  local third = bump(second, round % 5)
  local fourth = bump(third, round % 7)
  return scan(fourth)
end

local function work(n)
  local total = 0
  for r = 0, n - 1 do
    total = total + round_sum(r)
  end
  return total
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit copies.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
