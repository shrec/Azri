-- LuaJIT twin of fields.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: struct field reads and writes
-- through a Mut reference inside a loop. The struct is one table and the Mut
-- parameter is that same table passed in.
-- N is the iteration count; prints one checksum line.
-- Plain Lua numbers are exact: the result stays below 14 * N, far under 2^53.

local function step(counter, i)
  counter.count = counter.count + 1
  counter.total = counter.total + (i % 13)
  counter.last = i
end

local function work(n)
  local counter = { count = 0, total = 0, last = 0 }
  for i = 0, n - 1 do
    step(counter, i)
  end
  return counter.total + counter.count + counter.last
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit fields.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
