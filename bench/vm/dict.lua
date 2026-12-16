-- LuaJIT twin of dict.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: dictionary insert, lookup,
-- contains_key and remove with freshly built string keys (key_for is called
-- as often as in the AZRI program).
-- N is the iteration count; prints one checksum line.
-- Plain Lua numbers are exact: hits sums about half of all i, near N^2 / 4
-- (about 1.4e11 at the run.py SIZES), far under 2^53.

local function key_for(slot)
  return "k" .. slot
end

local function work(n)
  local table_ = {}
  -- A Lua table has no O(1) entry count, so the length is tracked here.
  local size = 0
  local hits = 0
  for i = 0, n - 1 do
    local slot = i % 512
    if table_[key_for(slot)] ~= nil then
      hits = hits + table_[key_for(slot)]
      table_[key_for(slot)] = nil
      size = size - 1
    else
      table_[key_for(slot)] = i
      size = size + 1
    end
  end
  return hits + size
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit dict.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
