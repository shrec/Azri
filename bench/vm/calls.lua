-- LuaJIT twin of calls.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: user function call and return
-- through naive recursive Fibonacci.
-- N is the Fibonacci index; prints one checksum line.
-- Plain Lua numbers are exact: fib(30) = 832040, far under 2^53.

local function fib(n)
  if n < 2 then
    return n
  end
  return fib(n - 1) + fib(n - 2)
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit calls.lua N (N a decimal integer)")
end
print(string.format("%d", fib(n)))
