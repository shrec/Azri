-- LuaJIT twin of strings.azr (Lua 5.1 syntax, run by LuaJIT 2.1).
-- VM hot path measured by the AZRI program: String values and the string
-- built-ins (concat, to_string, split, join, contains, length).
-- N is the number of lines; prints one checksum line.
-- Plain Lua numbers are exact: total grows by about 40 per line, so
-- total * 31 + hits stays near 2e8 at the run.py SIZES, far under 2^53.

local find, sub, concat = string.find, string.sub, table.concat

-- Same result as AZRI split and Python str.split with a separator: a trailing
-- separator yields a final empty part ("a,b," -> "a", "b", "").
local function split(text, separator)
  local parts = {}
  local count = 0
  local start = 1
  while true do
    local at = find(text, separator, start, true)
    if at == nil then
      break
    end
    count = count + 1
    parts[count] = sub(text, start, at - 1)
    start = at + #separator
  end
  parts[count + 1] = sub(text, start)
  return parts
end

local function make_line(base)
  local line = ""
  for j = 0, 9 do
    -- An integral number concatenates as its decimal digits ("7", not "7.0").
    line = line .. ((base + j) % 100) .. ","
  end
  return line
end

local function work(n)
  local total = 0
  local hits = 0
  for i = 0, n - 1 do
    local line = make_line(i)
    local parts = split(line, ",")
    local joined = concat(parts, "-")
    -- plain = true: "-" is a pattern quantifier, the search is a substring test.
    if find(joined, "7-8", 1, true) then
      hits = hits + 1
    end
    total = total + #joined + #parts
  end
  return total * 31 + hits
end

local n = tonumber(arg[1])
if n == nil or n % 1 ~= 0 then
  error("usage: luajit strings.lua N (N a decimal integer)")
end
print(string.format("%d", work(n)))
