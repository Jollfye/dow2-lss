-- Dual-mode Allure bridge for Lua 5.1 test scripts.
-- When executed inside the C++ GoogleTest+Allure host, C globals (`allure_step`,
-- `allure_param`, `allure_attach`, `allure_meta`) are pre-registered. When
-- executed standalone with `lua5.1.exe`, these fallbacks become clean no-ops.

local bridge = {}

bridge.step = _G.allure_step or function(_, fn)
    return fn()
end

bridge.param = _G.allure_param or function() end

bridge.attach = _G.allure_attach or function() end

bridge.meta = _G.allure_meta or function() end

function bridge.attach_json(name, jsonText)
    return bridge.attach(name, jsonText, "application/json")
end

function bridge.case(caseId, meta, fn)
    if _G.LSS_LUA_ONLY_CASE ~= nil then
        if _G.LSS_LUA_ONLY_CASE ~= caseId then
            return nil
        end
        _G.LSS_LUA_CASE_MATCHED = true
    end
    if type(meta) == "table" then
        bridge.meta(meta)
    end
    return fn()
end

function bridge.check(label, condition, detail)
    return bridge.step(label, function()
        if not condition then
            error(detail or ("Assertion failed: " .. tostring(label)), 2)
        end
    end)
end

function bridge.check_eq(label, actual, expected)
    return bridge.step(label, function()
        if actual ~= expected then
            error(
                string.format("%s (expected %s, got %s)", tostring(label), tostring(expected), tostring(actual)),
                2
            )
        end
    end)
end

function bridge.json_escape(text)
    local s = tostring(text)
    s = string.gsub(s, "\\", "\\\\")
    s = string.gsub(s, '"', '\\"')
    s = string.gsub(s, "\n", "\\n")
    s = string.gsub(s, "\r", "\\r")
    s = string.gsub(s, "\t", "\\t")
    return s
end

return bridge
