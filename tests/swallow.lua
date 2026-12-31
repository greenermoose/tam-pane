#!/usr/bin/env lua5.5
-- SPDX-License-Identifier: GPL-3.0-or-later
-- Terminal window swallowing on a headless tam-pane:
--   lua tests/swallow.lua build/tam-pane build/tests/launch-client

local script_dir = arg[0]:match("^(.*)/[^/]+$") or "."
local home = os.getenv("HOME") or ""
package.path = table.concat({
    os.getenv("TAM_LUA_PATH") and (os.getenv("TAM_LUA_PATH") .. "/?.lua") or "",
    script_dir .. "/../../libtam/lua/?.lua",
    home ~= "" and (home .. "/.local/share/tamlinux/lua/?.lua") or "",
    "/usr/share/tamlinux/lua/?.lua",
    package.path,
}, ";")
local posix = require("tam.posix")

local pane, client = posix.abspath(arg[1]), posix.abspath(arg[2])
local dir = posix.mkdtemp("tam-pane-swallow.", os.getenv("TMPDIR") or "/tmp")
local base = "env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_LAUNCH_ID" ..
    " -u XDG_ACTIVATION_TOKEN -u TAM_NO_SWALLOW XDG_RUNTIME_DIR=" .. dir ..
    " XDG_STATE_HOME=" .. dir .. " XDG_CONFIG_HOME=" .. dir .. "/config "
local session = base
local failed, pids = false, {}

local function out(cmd)
    local p = assert(io.popen(cmd))
    local text = p:read("a")
    p:close()
    return text
end

local function start(cmd, log)
    local pid = tonumber(out(cmd .. " >" .. dir .. "/" .. log .. " 2>&1 & echo $!"))
    pids[#pids + 1] = pid
    return pid
end

local function msg(args) return out(session .. pane .. " msg " .. args .. " 2>&1") end

local function windows()
    local list = {}
    for line in msg("windows"):gmatch("window\t([^\n]*)") do
        local w = {}
        for k, v in line:gmatch("([^\t=]+)=([^\t]*)") do w[k] = v end
        list[#list + 1] = w
    end
    return list
end

local function wait_for(what, fn, seconds)
    local stop = posix.monotonic() + (seconds or 3)
    repeat
        local got = fn()
        if got then return got end
        posix.sleep(0.01)
    until posix.monotonic() > stop
    error("timed out: " .. what .. "\nwindows:\n" .. msg("windows"), 0)
end

local function find(app_id, loading)
    for _, w in ipairs(windows()) do
        if w.app_id == app_id and (w.loading == "1") == (loading or false) then return w end
    end
end

local function count_app(app_id)
    local n = 0
    for _, w in ipairs(windows()) do
        if w.app_id == app_id then n = n + 1 end
    end
    return n
end

local function same(a, b, what)
    if a ~= b then error(("%s: got %s, want %s"):format(what, tostring(a), tostring(b)), 0) end
end

local function geom(w) return ("%s,%s,%s,%s"):format(w.x, w.y, w.w, w.h) end

local function run_pane(cfg_text)
    assert(os.execute("mkdir -p " .. dir .. "/config/tam-pane"))
    local cfg = dir .. "/config/tam-pane/init.lua"
    posix.write_file(cfg, cfg_text)
    local pid = start(base .. "WLR_BACKENDS=headless WLR_RENDERER=pixman " .. pane ..
        " -d -c " .. cfg, "pane.log")
    local sock = wait_for("compositor socket", function()
        return out("ls " .. dir .. "/tam-pane/*.sock 2>/dev/null"):match("[^\n]+")
    end)
    local wl = sock:match("([^/]+)%.sock$")
    session = base .. "WAYLAND_DISPLAY=" .. wl .. " TAM_PANE_SOCKET=" .. sock .. " "
    return pid
end

local function close_win(w)
    msg("dispatch close " .. w.id)
    wait_for("close " .. w.app_id, function()
        for _, cur in ipairs(windows()) do
            if cur.id == w.id then return false end
        end
        return true
    end)
end

local function spawn_from_term(fifo, cmd)
    local f = assert(io.open(fifo, "w"))
    f:write(cmd .. "\n")
    f:close()
end

local function test(name, fn)
    io.write("  " .. name .. "... ")
    io.flush()
    local ok, err = pcall(fn)
    if ok then
        print("ok")
    else
        print("FAIL: " .. tostring(err))
        failed = true
    end
end

local ok, err = pcall(function()
    local pane_pid = run_pane([[
tp.config{
    gap_inner = 8,
    gap_outer = 8,
    swallow = true,
}
tp.rule{ match = { app_id = "^noswallow%-app$" }, swallow = false }
tp.rule{ match = { app_id = "^float%-app$" }, floating = true }
]])

    -- Open a neighbor window so we have a 2-pane split and can verify exact geometry.
    start(session .. client .. " --app-id neighbor", "neighbor.log")
    local neighbor = wait_for("neighbor", function() return find("neighbor") end)

    -- Open tam-last with a FIFO feeding --spawn-stdin so children descend from it.
    local fifo = dir .. "/term.fifo"
    assert(os.execute("mkfifo " .. fifo))
    start(session .. "sh -c 'exec 3<>" .. fifo .. "; exec " .. client ..
        " --app-id tam-last --spawn-stdin <&3'", "term.log")
    local term = wait_for("tam-last", function() return find("tam-last") end)
    -- Wait for layout to settle with two tiled windows.
    wait_for("split geometry", function()
        local n = find("neighbor")
        local t = find("tam-last")
        if n and t and tonumber(n.w) > 0 and tonumber(t.w) > 0 and n.x ~= t.x then
            neighbor, term = n, t
            return true
        end
    end)
    local term_geom = geom(term)
    local neighbor_geom = geom(neighbor)

    test("tiled child replaces tam-last in-place and restores on close", function()
        spawn_from_term(fifo, client .. " --app-id tam-view")
        local child = wait_for("tam-view", function() return find("tam-view") end)
        local t_hidden = wait_for("tam-last tags=0", function()
            local t = find("tam-last")
            return t and t.tags == "0" and t or nil
        end)
        same(t_hidden.focused, "0", "hidden tam-last focused")
        same(child.tags, term.tags, "child tags")
        same(child.focused, "1", "child focused")
        same(geom(child), term_geom, "child geometry matches tam-last")
        same(geom(find("neighbor")), neighbor_geom, "neighbor did not move")

        close_win(child)
        local t_back = wait_for("tam-last restored", function()
            local t = find("tam-last")
            return t and t.tags == term.tags and t.focused == "1" and t or nil
        end)
        same(geom(t_back), term_geom, "restored tam-last geometry")
        same(geom(find("neighbor")), neighbor_geom, "neighbor still did not move")
    end)

    test("moving child to tag 2 restores tam-last on tag 2", function()
        spawn_from_term(fifo, client .. " --app-id tam-edit")
        local child = wait_for("tam-edit", function() return find("tam-edit") end)
        wait_for("tam-last hidden", function()
            local t = find("tam-last")
            return t and t.tags == "0"
        end)
        msg("dispatch tag move 2")
        msg("dispatch tag view 2")
        wait_for("child on tag 2", function()
            local c = find("tam-edit")
            return c and c.tags == "2" and c.focused == "1"
        end)
        close_win(child)
        local t_back = wait_for("tam-last on tag 2", function()
            local t = find("tam-last")
            return t and t.tags == "2" and t.focused == "1" and t or nil
        end)
        same(t_back.tags, "2", "restored tag")
        -- Move tam-last back to tag 1 for the remaining tests.
        msg("dispatch tag move 1")
        msg("dispatch tag view 1")
        wait_for("tam-last back on tag 1", function()
            local t = find("tam-last")
            return t and t.tags == "1"
        end)
    end)

    test("windows reports swallowed_by; targeted tag add/move unswallows", function()
        spawn_from_term(fifo, client .. " --app-id unswallow-child")
        local child = wait_for("unswallow-child", function() return find("unswallow-child") end)
        local t_hidden = wait_for("tam-last swallowed_by", function()
            local t = find("tam-last")
            return t and t.tags == "0" and t.swallowed_by == child.id and t or nil
        end)
        -- Idempotent tag add on child (tag 1 + tag 3 = bitmask 5).
        msg("dispatch tag add 3 " .. child.id)
        msg("dispatch tag add 3 " .. child.id)
        wait_for("child on tags 1 and 3", function()
            local c = find("unswallow-child")
            return c and c.tags == "5"
        end)
        -- Move swallowed tag-0 terminal to tag 2: unswallows, clears swallowed_by,
        -- leaves child intact on tags 1 and 3.
        msg("dispatch tag move 2 " .. t_hidden.id)
        local t_freed = wait_for("tam-last freed on tag 2", function()
            local t = find("tam-last")
            return t and t.tags == "2" and not t.swallowed_by and t or nil
        end)
        same(t_freed.tags, "2", "unswallowed terminal tag")
        same(find("unswallow-child").tags, "5", "child still on tags 1 and 3")
        close_win(child)
        same(find("tam-last").tags, "2", "freed terminal stays on tag 2 after child closes")
        msg("dispatch tag move 1 " .. t_freed.id)
        wait_for("tam-last moved back to tag 1", function()
            local t = find("tam-last")
            return t and t.tags == "1"
        end)
    end)

    test("TAM_NO_SWALLOW=1 opens side-by-side without hiding tam-last", function()
        spawn_from_term(fifo, "TAM_NO_SWALLOW=1 " .. client .. " --app-id no-env")
        local child = wait_for("no-env", function() return find("no-env") end)
        same(find("tam-last").tags, "1", "tam-last still on tag 1")
        close_win(child)
    end)

    test("tp.rule swallow=false opens side-by-side", function()
        spawn_from_term(fifo, client .. " --app-id noswallow-app")
        local child = wait_for("noswallow-app", function() return find("noswallow-app") end)
        same(find("tam-last").tags, "1", "tam-last still on tag 1")
        close_win(child)
    end)

    test("floating child floats on top without hiding tam-last", function()
        spawn_from_term(fifo, client .. " --app-id float-app")
        local child = wait_for("float-app", function() return find("float-app") end)
        same(child.floating, "1", "child is floating")
        same(find("tam-last").tags, "1", "tam-last still on tag 1")
        close_win(child)
    end)

    test("nested tam-last does not swallow parent tam-last", function()
        spawn_from_term(fifo, client .. " --app-id tam-last")
        wait_for("two tam-last windows", function() return count_app("tam-last") == 2 end)
        local second
        for _, w in ipairs(windows()) do
            if w.app_id == "tam-last" then
                same(w.tags, "1", "both tam-last on tag 1")
                if w.id ~= term.id then second = w end
            end
        end
        close_win(second)
    end)

    test("launch frame does not hide tam-last until real window maps", function()
        spawn_from_term(fifo,
            pane .. " msg launch new id=swallowframe01 pid=$$ name=framed app_id=framed >/dev/null; " ..
            "TAM_LAUNCH_ID=swallowframe01 exec " .. client .. " --app-id framed --start 150")
        wait_for("loading frame", function() return find("framed", true) end)
        same(find("tam-last").tags, "1", "tam-last visible while loading")
        local child = wait_for("framed mapped", function() return find("framed", false) end)
        wait_for("tam-last hidden after map", function()
            local t = find("tam-last")
            return t and t.tags == "0"
        end)
        close_win(child)
        wait_for("tam-last restored after framed", function()
            local t = find("tam-last")
            return t and t.tags == "1"
        end)
    end)

    test("closing tam-last while swallowed leaves child intact", function()
        local fifo2 = dir .. "/term2.fifo"
        assert(os.execute("mkfifo " .. fifo2))
        start(session .. "sh -c 'exec 3<>" .. fifo2 .. "; exec " .. client ..
            " --app-id tam-last --spawn-stdin <&3'", "term2.log")
        wait_for("second tam-last", function() return count_app("tam-last") == 2 end)
        local term2
        for _, w in ipairs(windows()) do
            if w.app_id == "tam-last" and w.id ~= term.id then term2 = w end
        end
        spawn_from_term(fifo2, client .. " --app-id survivor")
        local surv = wait_for("survivor", function() return find("survivor") end)
        wait_for("term2 hidden", function()
            for _, w in ipairs(windows()) do
                if w.id == term2.id then return w.tags == "0" end
            end
        end)
        close_win(term2)
        same(find("survivor").id, surv.id, "survivor still mapped")
        close_win(surv)
    end)

    test("tp.config swallow=false disables swallowing globally", function()
        local cfg = dir .. "/config/tam-pane/init.lua"
        local f = assert(io.open(cfg, "w"))
        f:write("tp.config{ gap_inner = 8, gap_outer = 8, swallow = false }\n")
        f:close()
        local r = msg("reload")
        if r:find("^ERR") then error("reload failed: " .. r, 0) end
        spawn_from_term(fifo, client .. " --app-id disabled-child")
        local child = wait_for("disabled-child", function() return find("disabled-child") end)
        same(find("tam-last").tags, "1", "tam-last still visible when disabled")
        close_win(child)
    end)

    os.execute("kill " .. pane_pid .. " 2>/dev/null")
end)

for _, pid in ipairs(pids) do os.execute("kill " .. pid .. " 2>/dev/null") end
os.execute("rm -rf " .. dir)
if not ok then
    io.stderr:write("FAIL: " .. tostring(err) .. "\n")
    os.exit(1)
end
if failed then os.exit(1) end
print("swallow tests passed")
