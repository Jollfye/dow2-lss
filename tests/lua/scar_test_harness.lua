-- Shared Lua 5.1 SCAR test harness and lightweight JSON serializer.

local M = {}

function M.script_dir(caller_level)
    local info = debug and debug.getinfo and debug.getinfo(caller_level or 2, "S")
    local src = (info and info.source) or (arg and arg[0]) or ""
    if string.sub(src, 1, 1) == "@" then
        src = string.sub(src, 2)
    end
    return string.match(src, "^(.*)[/\\][^/\\]+$") or "."
end

function M.public_root_from_script(relative_depth, caller_level)
    local dir = M.script_dir((caller_level or 2) + 1)
    local suffix = ""
    for _ = 1, (relative_depth or 2) do
        suffix = suffix .. "/.."
    end
    return dir .. suffix
end

function M.load_bridge(public_root)
    return assert(dofile(public_root .. "/tests/lua/allure_bridge.lua"))
end

function M.init_scar_constants(opts)
    opts = opts or {}
    _G.ST_NIL = 0
    _G.ST_NUMBER = 1
    _G.ST_STRING = 2
    _G.ST_BOOLEAN = 3
    _G.ST_TABLE = 4
    _G.ST_FUNCTION = 5
    _G.ST_PLAYER = 10
    _G.ST_SQUAD = 11
    _G.ST_ENTITY = 12
    _G.ST_SGROUP = 13
    _G.ST_EGROUP = 14
    _G.ST_SCARPOS = 15
    _G.ANY = 1

    _G.SQUADSTATEID_Idle = 1
    _G.SQUADSTATEID_Move = 2
    _G.SQUADSTATEID_AttackMove = 3
    _G.SQUADSTATEID_Ability = 4
    _G.SQUADSTATEID_Capture = 5

    _G.LEVELING_ATTRIB_POINTS_Health = 1
    _G.LEVELING_ATTRIB_POINTS_Energy = 2
    _G.LEVELING_ATTRIB_POINTS_Melee = 3
    _G.LEVELING_ATTRIB_POINTS_Ranged = 4

    if opts.filter_keep ~= nil then
        _G.FILTER_KEEP = opts.filter_keep
    end
    if opts.filter_remove ~= nil then
        _G.FILTER_REMOVE = opts.filter_remove
    end
end

function M.install_scartype()
    function _G.scartype(v)
        if type(v) == "table" and v._scartype ~= nil then
            return v._scartype
        end
        if v == nil then return _G.ST_NIL end
        if type(v) == "table" then return _G.ST_TABLE end
        if type(v) == "string" then return _G.ST_STRING end
        if type(v) == "number" then return _G.ST_NUMBER end
        if type(v) == "boolean" then return _G.ST_BOOLEAN end
        if type(v) == "function" then return _G.ST_FUNCTION end
        return _G.ST_NIL
    end
end

function M.make_pos(x, z)
    return { _scartype = _G.ST_SCARPOS, x = x or 0, y = 0, z = z or 0 }
end

function M.distance_xz(a, b)
    local dx = ((a and a.x) or 0) - ((b and b.x) or 0)
    local dz = ((a and a.z) or 0) - ((b and b.z) or 0)
    return math.sqrt(dx * dx + dz * dz)
end

function M.install_basic_world(get_time)
    function _G.Util_ScarPos(x, z)
        return M.make_pos(x, z)
    end
    function _G.World_GetGameTime()
        return get_time()
    end
    function _G.World_GetRand(a, _)
        return a
    end
    function _G.World_DistancePointToPoint(a, b)
        return M.distance_xz(a, b)
    end
end

local function is_array(tbl)
    local max_idx = 0
    local count = 0
    for k, _ in pairs(tbl) do
        if type(k) ~= "number" or k < 1 or math.floor(k) ~= k then
            return false
        end
        if k > max_idx then max_idx = k end
        count = count + 1
    end
    return count > 0 and max_idx == count
end

function M.to_json(val, depth)
    depth = depth or 0
    local t = type(val)
    if val == nil then
        return "null"
    elseif t == "boolean" then
        return val and "true" or "false"
    elseif t == "number" then
        return tostring(val)
    elseif t == "string" then
        local s = string.gsub(val, "\\", "\\\\")
        s = string.gsub(s, '"', '\\"')
        s = string.gsub(s, "\n", "\\n")
        s = string.gsub(s, "\r", "\\r")
        s = string.gsub(s, "\t", "\\t")
        return '"' .. s .. '"'
    elseif t == "table" then
        local pad = string.rep("  ", depth + 1)
        local close_pad = string.rep("  ", depth)
        if is_array(val) then
            local parts = {}
            for i = 1, #val do
                parts[#parts + 1] = pad .. M.to_json(val[i], depth + 1)
            end
            return "[\n" .. table.concat(parts, ",\n") .. "\n" .. close_pad .. "]"
        end
        local keys = {}
        for k in pairs(val) do
            keys[#keys + 1] = tostring(k)
        end
        if #keys == 0 then
            return "{}"
        end
        table.sort(keys)
        local parts = {}
        for _, k in ipairs(keys) do
            parts[#parts + 1] = pad .. M.to_json(k) .. ": " .. M.to_json(val[k], depth + 1)
        end
        return "{\n" .. table.concat(parts, ",\n") .. "\n" .. close_pad .. "}"
    end
    return M.to_json(tostring(val))
end

return M
