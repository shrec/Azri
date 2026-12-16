-- LuaJIT twin of loop.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: Int64 arithmetic, comparison and
-- modulo on locals inside a loop (dispatch and local_op).
-- N is the iteration count; prints one checksum line.
-- Plain Lua numbers (doubles) are exact here: the sum stays below 3 * N, far
-- under 2^53 at the run.py SIZES. i is never negative, so Lua's floor modulo
-- equals AZRI's %.

local function work(n)
  local sum = 0
  for i = 0, n - 1 do
    sum = sum + (i % 7)
  end
  return sum
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit loop.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
