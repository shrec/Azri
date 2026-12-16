-- LuaJIT twin of variants.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: enum values with and without a
-- payload, built and then matched in a loop. A variant with a payload is a new
-- { tag, amount } table per call; the payload-less Skip is one shared table.
-- N is the iteration count; prints one checksum line.
-- Plain Lua numbers are exact: |acc| stays below 10 * N, far under 2^53, and
-- i is never negative, so Lua's floor modulo equals AZRI's %.

local SKIP, ADD, SUB = 0, 1, 2
local SKIP_TOKEN = { tag = SKIP, amount = 0 }

local function make(i)
  local kind = i % 3
  if kind == 0 then
    return SKIP_TOKEN
  end
  if kind == 1 then
    return { tag = ADD, amount = i % 11 }
  end
  return { tag = SUB, amount = i % 7 }
end

local function apply(acc, token)
  local tag = token.tag
  if tag == SKIP then
    return acc
  end
  if tag == ADD then
    return acc + token.amount
  end
  return acc - token.amount
end

local function work(n)
  local acc = 0
  for i = 0, n - 1 do
    acc = apply(acc, make(i))
  end
  return acc
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit variants.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
