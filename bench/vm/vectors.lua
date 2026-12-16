-- LuaJIT twin of vectors.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: list push, indexed reads and a
-- running sum. Each round fills a new 1000-element table and sums it.
-- N is the number of rounds; prints one checksum line.
-- Plain Lua numbers are exact: a round sums at most 1000 * 1008, so the total
-- stays near 7.5e8 at the run.py SIZES, far under 2^53. All operands of % are
-- non-negative, so Lua's floor modulo equals AZRI's %.

local function round_sum(round)
  local values = {}
  for i = 0, 999 do
    values[i + 1] = ((i * i) + round) % 1009
  end
  local sum = 0
  for j = 1, #values do
    sum = sum + values[j]
  end
  return sum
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
  error("usage: luajit vectors.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
