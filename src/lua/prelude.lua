-- doliprane: the helpers every script gets (built into the DLL from src\lua\prelude.lua by tools\gen_lua_prelude.py).
-- math extras, color (plain r, g, b, a numbers, what renderer takes), vector, json, string helpers. Kept small and defensive: an error
-- here would stop the script.
local floor, sqrt, abs, max, min, huge = math.floor, math.sqrt, math.abs, math.max, math.min, math.huge

-- ---- math -------------------------------------------------------------------------------------------------------------------------
function math.clamp(v, lo, hi)
    if v < lo then return lo end
    if v > hi then return hi end
    return v
end
function math.lerp(a, b, t) return a + (b - a) * t end
function math.round(v, digits)
    local m = 10 ^ (digits or 0)
    return floor(v * m + 0.5) / m
end
function math.normalize_yaw(y)
    y = (y + 180) % 360 - 180
    return y
end

-- ---- color: functions that return r, g, b, a ------------------------------------------------------------------------------------------
color = {}
function color.hex(text)
    text = tostring(text):gsub("#", "")
    local n = tonumber(text, 16) or 0xFFFFFF
    if #text == 8 then
        return (n >> 24) & 255, (n >> 16) & 255, (n >> 8) & 255, n & 255
    end
    return (n >> 16) & 255, (n >> 8) & 255, n & 255, 255
end
function color.hsv(h, s, v, a)
    h = (h % 360) / 60
    s, v = s or 1, v or 1
    local c = v * s
    local x = c * (1 - abs(h % 2 - 1))
    local m = v - c
    local r, g, b
    if h < 1 then r, g, b = c, x, 0
    elseif h < 2 then r, g, b = x, c, 0
    elseif h < 3 then r, g, b = 0, c, x
    elseif h < 4 then r, g, b = 0, x, c
    elseif h < 5 then r, g, b = x, 0, c
    else r, g, b = c, 0, x end
    return floor((r + m) * 255), floor((g + m) * 255), floor((b + m) * 255), a or 255
end
function color.rainbow(speed, a) return color.hsv(globals.realtime() * 360 * (speed or 0.2), 1, 1, a) end
function color.accent(a)
    local r, g, b = menu.accent()
    return r, g, b, a or 255
end
function color.lerp(r1, g1, b1, a1, r2, g2, b2, a2, t)
    return floor(math.lerp(r1, r2, t)), floor(math.lerp(g1, g2, t)), floor(math.lerp(b1, b2, t)), floor(math.lerp(a1, a2, t))
end

-- ---- vector -----------------------------------------------------------------------------------------------------------------------
local Vector = {}
Vector.__index = Vector
local function new_vector(x, y, z) return setmetatable({x = x or 0, y = y or 0, z = z or 0}, Vector) end
vector = setmetatable({}, {__call = function(_, x, y, z) return new_vector(x, y, z) end})
Vector.__add = function(a, b) return new_vector(a.x + b.x, a.y + b.y, a.z + b.z) end
Vector.__sub = function(a, b) return new_vector(a.x - b.x, a.y - b.y, a.z - b.z) end
Vector.__mul = function(a, b)
    if type(a) == "number" then return new_vector(b.x * a, b.y * a, b.z * a) end
    if type(b) == "number" then return new_vector(a.x * b, a.y * b, a.z * b) end
    return new_vector(a.x * b.x, a.y * b.y, a.z * b.z)
end
Vector.__div = function(a, b) return new_vector(a.x / b, a.y / b, a.z / b) end
Vector.__unm = function(a) return new_vector(-a.x, -a.y, -a.z) end
Vector.__eq = function(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
Vector.__tostring = function(v) return string.format("(%.2f, %.2f, %.2f)", v.x, v.y, v.z) end
function Vector:length() return sqrt(self.x * self.x + self.y * self.y + self.z * self.z) end
function Vector:length2d() return sqrt(self.x * self.x + self.y * self.y) end
function Vector:dist(o) return (self - o):length() end
function Vector:dist2d(o) return (self - o):length2d() end
function Vector:dot(o) return self.x * o.x + self.y * o.y + self.z * o.z end
function Vector:cross(o) return new_vector(self.y * o.z - self.z * o.y, self.z * o.x - self.x * o.z, self.x * o.y - self.y * o.x) end
function Vector:normalized()
    local l = self:length()
    if l == 0 then return new_vector(0, 0, 0) end
    return self / l
end
function Vector:unpack() return self.x, self.y, self.z end
function Vector:to_screen() return renderer.world_to_screen(self.x, self.y, self.z) end
function Vector:angles()
    local yaw = math.deg(math.atan(self.y, self.x))
    local pitch = -math.deg(math.atan(self.z, self:length2d()))
    return pitch, yaw
end
function vector.from_angles(pitch, yaw)
    local p, y = math.rad(pitch), math.rad(yaw)
    return new_vector(math.cos(p) * math.cos(y), math.cos(p) * math.sin(y), -math.sin(p))
end

-- ---- string helpers ---------------------------------------------------------------------------------------------------------------
function string.split(s, sep)
    local out, pattern = {}, "([^" .. (sep or "%s") .. "]+)"
    for part in tostring(s):gmatch(pattern) do out[#out + 1] = part end
    return out
end
function string.trim(s) return (tostring(s):gsub("^%s+", ""):gsub("%s+$", "")) end
function string.starts_with(s, p) return tostring(s):sub(1, #p) == p end
function string.ends_with(s, p) return p == "" or tostring(s):sub(-#p) == p end

-- ---- json -------------------------------------------------------------------------------------------------------------------------
json = {}
local escapes = {['"'] = '\\"', ['\\'] = '\\\\', ['\b'] = '\\b', ['\f'] = '\\f', ['\n'] = '\\n', ['\r'] = '\\r', ['\t'] = '\\t'}
local function encode(v, depth)
    if depth > 64 then error("json.encode: too deep") end
    local t = type(v)
    if t == "nil" then return "null" end
    if t == "boolean" then return tostring(v) end
    if t == "number" then
        if v ~= v or v == huge or v == -huge then return "null" end
        if math.type(v) == "integer" then return tostring(v) end
        return string.format("%.14g", v)
    end
    if t == "string" then
        return '"' .. v:gsub('[%c"\\]', function(c) return escapes[c] or string.format("\\u%04x", c:byte()) end) .. '"'
    end
    if t == "table" then
        local n = #v
        if n > 0 or next(v) == nil then
            local parts = {}
            for i = 1, n do parts[i] = encode(v[i], depth + 1) end
            return "[" .. table.concat(parts, ",") .. "]"
        end
        local parts = {}
        for k, val in pairs(v) do parts[#parts + 1] = encode(tostring(k), depth + 1) .. ":" .. encode(val, depth + 1) end
        table.sort(parts)
        return "{" .. table.concat(parts, ",") .. "}"
    end
    error("json.encode: cannot encode a " .. t)
end
function json.encode(v) return encode(v, 0) end

function json.decode(s)
    s = tostring(s)
    local i = 1
    local function ws() i = s:find("[^ \t\r\n]", i) or #s + 1 end
    local function fail(what) error(string.format("json.decode: %s at character %d", what, i)) end
    local value
    local function str()
        i = i + 1
        local out = {}
        while true do
            local c = s:sub(i, i)
            if c == "" then fail("unterminated string") end
            if c == '"' then i = i + 1; break end
            if c == "\\" then
                local e = s:sub(i + 1, i + 1)
                local map = {b = "\b", f = "\f", n = "\n", r = "\r", t = "\t", ['"'] = '"', ["\\"] = "\\", ["/"] = "/"}
                if e == "u" then
                    local code = tonumber(s:sub(i + 2, i + 5), 16) or fail("bad \\u escape")
                    out[#out + 1] = utf8.char(code)
                    i = i + 6
                else
                    out[#out + 1] = map[e] or fail("bad escape")
                    i = i + 2
                end
            else
                out[#out + 1] = c
                i = i + 1
            end
        end
        return table.concat(out)
    end
    function value()
        ws()
        local c = s:sub(i, i)
        if c == "{" then
            i = i + 1
            local obj = {}
            ws()
            if s:sub(i, i) == "}" then i = i + 1; return obj end
            while true do
                ws()
                if s:sub(i, i) ~= '"' then fail("expected a key") end
                local k = str()
                ws()
                if s:sub(i, i) ~= ":" then fail("expected ':'") end
                i = i + 1
                obj[k] = value()
                ws()
                local d = s:sub(i, i)
                i = i + 1
                if d == "}" then return obj end
                if d ~= "," then fail("expected ',' or '}'") end
            end
        elseif c == "[" then
            i = i + 1
            local arr = {}
            ws()
            if s:sub(i, i) == "]" then i = i + 1; return arr end
            while true do
                arr[#arr + 1] = value()
                ws()
                local d = s:sub(i, i)
                i = i + 1
                if d == "]" then return arr end
                if d ~= "," then fail("expected ',' or ']'") end
            end
        elseif c == '"' then
            return str()
        elseif s:sub(i, i + 3) == "true" then i = i + 4; return true
        elseif s:sub(i, i + 4) == "false" then i = i + 5; return false
        elseif s:sub(i, i + 3) == "null" then i = i + 4; return nil
        else
            local num = s:match("^-?%d+%.?%d*[eE]?[-+]?%d*", i)
            if not num or num == "" then fail("unexpected character") end
            i = i + #num
            return tonumber(num)
        end
    end
    local result = value()
    ws()
    if i <= #s then fail("trailing characters") end
    return result
end

-- ---- draggable: a box you move with the mouse while the menu is open (its place is kept in the script's database) ------------------
local Drag = {}
Drag.__index = Drag
function draggable(name, x, y)
    return setmetatable({name = name, x = database.read(name .. ".x") or x, y = database.read(name .. ".y") or y}, Drag)
end
function Drag:update(w, h)
    local mx, my = client.get_mouse_pos()
    local down = client.is_menu_open() and client.is_mouse_down(0)
    if down then
        if not self.grab and not self.was_down and mx >= self.x and mx <= self.x + w and my >= self.y and my <= self.y + h then
            self.grab = {mx - self.x, my - self.y}
        end
        if self.grab then
            local sw, sh = client.get_screen_size()
            self.x = math.clamp(mx - self.grab[1], 0, math.max(0, sw - w))
            self.y = math.clamp(my - self.grab[2], 0, math.max(0, sh - h))
        end
    elseif self.grab then
        self.grab = nil
        database.write(self.name .. ".x", self.x)
        database.write(self.name .. ".y", self.y)
    end
    self.was_down = down
    return self.x, self.y
end
