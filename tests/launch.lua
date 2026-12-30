#!/usr/bin/env lua5.5
-- SPDX-License-Identifier: GPL-3.0-or-later
-- The frame of a program that is starting (arch/launch.md), on a headless
-- tam-pane with its own runtime and state folders.
--
--   lua tests/launch.lua build/tam-pane build/tests/launch-client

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
local locker = posix.normpath(posix.dirname(client) .. "/../playpen/demo-locker")
local dir = posix.mkdtemp("tam-pane-launch.", os.getenv("TMPDIR") or "/tmp")
local base = "env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u TAM_LAUNCH_ID" ..
    " -u XDG_ACTIVATION_TOKEN XDG_RUNTIME_DIR=" .. dir .. " XDG_STATE_HOME=" .. dir ..
    " XDG_CONFIG_HOME=" .. dir .. "/config "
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
    error("timed out: " .. what, 0)
end

local function find(app_id, loading)
    for _, w in ipairs(windows()) do
        if w.app_id == app_id and (w.loading == "1") == (loading or false) then return w end
    end
end
local function gone(app_id)
    return function() return not find(app_id) and not find(app_id, true) end
end

local serial = 0
-- Announce and start the client as tam-clam does: the process says who it is,
-- then becomes the program.
local function launch(app_id, args, opts)
    opts = opts or {}
    serial = serial + 1
    local id = ("testlaunch%04d"):format(serial)
    local notice = opts.quiet and "" or ("%s msg launch new id=%s pid=$$ name=%s app_id=%s label=%s >/dev/null; ")
        :format(pane, id, opts.name or app_id, opts.guess or app_id, opts.label or "Test program")
    local env = opts.no_id and "" or ("env TAM_LAUNCH_ID=%s XDG_ACTIVATION_TOKEN=%s "):format(id, id)
    local pid = start(("%s sh -c '%sexec %s%s --app-id %s %s'"):format(session, notice, env,
        opts.program or client, app_id, args or ""), app_id .. ".log")
    return id, pid
end
local function stop(pid) os.execute("kill " .. pid .. " 2>/dev/null") end
local function drawn(app_id) return posix.read_file(dir .. "/" .. app_id .. ".log") or "" end
local function same(a, b, what)
    if a ~= b then error(("%s: got %s, want %s"):format(what, tostring(a), tostring(b)), 0) end
end

local function records()
    local rows = {}
    for line in (posix.read_file(dir .. "/tamlinux/launch-times") or ""):gmatch("[^\n]+") do
        local f = {}
        for v in (line .. "\t"):gmatch("([^\t]*)\t") do f[#f + 1] = v end
        rows[#rows + 1] = { ms = tonumber(f[1]), name = f[2], exe = f[3], app_id = f[4], label = f[5] }
    end
    return rows
end
local function record(name)
    local last
    for _, r in ipairs(records()) do if r.name == name then last = r end end
    return last
end

-- Whether any pixel on the middle rows of a frame differs from its fill.
local function has_message(w, quick)
    local cx, cy = w.x + w.w // 2, w.y + w.h // 2
    local function pixel(x, y) return msg(("pixel %d %d"):format(x, y)):match("hex=(#%x+)") end
    local fill = assert(pixel(w.x + 40, w.y + 40), "no pixel")
    for dy = quick and 0 or -4, quick and 0 or 4, 4 do
        for dx = -40, 40, 4 do
            if pixel(cx + dx, cy + dy) ~= fill then return true end
        end
    end
    return false
end
local function number(w)
    for _, k in ipairs({ "x", "y", "w", "h" }) do w[k] = math.tointeger(tonumber(w[k])) end
    return w
end

local tests = {}
local function test(name, fn) tests[#tests + 1] = { name, fn } end

test("frame opens before the program connects, and becomes its window", function()
    local _, term = launch("terminal", "", { quiet = true, no_id = true })
    wait_for("terminal", function() return find("terminal") end)
    local t0 = posix.monotonic()
    local _, pid = launch("slow", "--start 500")
    local frame = wait_for("frame", function() return find("slow", true) end)
    local took = (posix.monotonic() - t0) * 1000
    if took > 250 then error(("the frame took %d ms"):format(took), 0) end
    same(frame.title, "Test program", "title")
    same(frame.focused, "0", "frame focused")
    same(find("terminal").focused, "1", "terminal keeps the keyboard")
    local win = wait_for("window", function() return find("slow") end)
    same(win.id, frame.id, "same window")
    for _, k in ipairs({ "x", "y", "w", "h", "tags" }) do same(win[k], frame[k], k) end
    same(win.focused, "1", "window focused")
    -- It was told its size before it drew: one drawing, and the right one.
    wait_for("drawing", function() return drawn("slow"):find("drew") end)
    same(drawn("slow"):match("drew (%d+x%d+)"), ("%dx%d"):format(win.w, win.h), "first drawing")
    local r = wait_for("record", function() return record("slow") end)
    if r.ms < 500 or r.ms > 900 then error("recorded " .. r.ms .. " ms", 0) end
    same(r.exe, "launch-client", "exe")
    same(r.label, "Test program", "label")
    stop(pid); stop(term)
    wait_for("closing", gone("slow"))
    wait_for("closing", gone("terminal"))
end)

test("focus stays with a window opened meanwhile", function()
    local _, pid = launch("late", "--start 400")
    wait_for("frame", function() return find("late", true) end)
    local _, other = launch("other", "", { quiet = true, no_id = true })
    wait_for("other", function() return find("other") end)
    same(find("other").focused, "1", "other focused")
    wait_for("window", function() return find("late") end)
    same(find("other").focused, "1", "other still focused")
    stop(pid); stop(other)
    wait_for("closing", gone("late")); wait_for("closing", gone("other"))
end)

test("a frame you turn to is an ordinary window", function()
    local _, other = launch("other", "", { quiet = true, no_id = true })
    wait_for("other", function() return find("other") end)
    local _, pid = launch("turned", "--start 700")
    local frame = wait_for("frame", function() return find("turned", true) end)
    msg("dispatch focus_app turned")
    msg("dispatch float on " .. frame.id)
    msg("dispatch toggle_fullscreen")
    msg("dispatch toggle_fullscreen")
    same(wait_for("window", function() return find("turned") end).id, frame.id, "same window")
    same(find("turned").floating, "1", "still floating")
    wait_for("focus", function() return find("turned").focused == "1" end)
    stop(pid); stop(other)
    wait_for("closing", gone("turned")); wait_for("closing", gone("other"))
end)

test("a frame on a tag that is left stays there", function()
    local _, pid = launch("away", "--start 400")
    local tags = wait_for("frame", function() return find("away", true) end).tags
    msg("dispatch tag view 5")
    local win = wait_for("window", function() return find("away") end)
    same(win.tags, tags, "tags")
    same(win.focused, "0", "focused")
    if not wait_for("record", function() return record("away") end) then error("no record", 0) end
    stop(pid)
    wait_for("closing", gone("away"))
    msg("dispatch tag view 1")
end)

test("a launcher that forks keeps its frame", function()
    launch("forks", "--fork --start 400 --hold 200")
    local frame = wait_for("frame", function() return find("forks", true) end)
    posix.sleep(0.2)
    if not find("forks", true) then error("the frame closed with the launcher", 0) end
    same(wait_for("window", function() return find("forks") end).id, frame.id, "same window")
    wait_for("closing", gone("forks"))
end)

test("a program that ends without a window closes its frame", function()
    launch("crash", "", { program = "sleep 0.3 #" })
    wait_for("frame", function() return find("crash", true) end)
    wait_for("closing", gone("crash"))
    same(record("crash"), nil, "record")
end)

test("closing the frame leaves the program running", function()
    local _, pid = launch("closed", "--start 500")
    local frame = wait_for("frame", function() return find("closed", true) end)
    msg("dispatch close " .. frame.id)
    same(#windows(), 0, "windows")
    local win = wait_for("window", function() return find("closed") end)
    if win.id == frame.id then error("the closed frame came back", 0) end
    wait_for("record", function() return record("closed") end)
    stop(pid)
    wait_for("closing", gone("closed"))
end)

test("a running copy takes the launch over", function()
    os.execute("mkfifo " .. dir .. "/ids")
    -- Keep the pipe open for both launches.
    local hold = start("sh -c 'exec 3<>" .. dir .. "/ids; exec sleep 20'", "hold.log")
    local _, pid = launch("server", "--serve old <" .. dir .. "/ids", { quiet = true, no_id = true })
    local win = wait_for("server", function() return find("server") end)
    msg("launch new id=handover01 name=server app_id=nomatch label=Server")
    wait_for("frame", function() return find("nomatch", true) end)
    os.execute("echo handover01 >" .. dir .. "/ids")
    wait_for("closing", gone("nomatch"))
    same(#windows(), 1, "windows")
    same(find("server").id, win.id, "window")
    stop(pid)
    wait_for("closing", gone("server"))
    _, pid = launch("server", "--serve new <" .. dir .. "/ids", { quiet = true, no_id = true })
    wait_for("server", function() return find("server") end)
    msg("launch new id=handover02 name=server app_id=nomatch label=Server")
    local frame = wait_for("frame", function() return find("nomatch", true) end)
    os.execute("echo handover02 >" .. dir .. "/ids")
    wait_for("second window", function()
        for _, w in ipairs(windows()) do if w.id == frame.id and not w.loading then return true end end
    end)
    same(#windows(), 2, "windows")
    stop(pid); stop(hold)
    wait_for("closing", gone("server"))
end)

test("a window that goes away undrawn gives the frame back", function()
    local _, pid = launch("lose", "--start 100 --lose")
    local frame = wait_for("frame", function() return find("lose", true) end)
    same(wait_for("window", function() return find("lose") end).id, frame.id, "same window")
    stop(pid)
    wait_for("closing", gone("lose"))
end)

test("a window of fixed size floats", function()
    local _, pid = launch("dialog", "--start 200 --fixed 320 240")
    wait_for("frame", function() return find("dialog", true) end)
    same(wait_for("window", function() return find("dialog") end).floating, "1", "floating")
    stop(pid)
    wait_for("closing", gone("dialog"))
end)

test("the message follows the threshold and the usual time", function()
    posix.write_file(dir .. "/init.lua", "tp.config{launch_message_after_ms = 1000}\n")
    msg("reload")
    local _, pid = launch("words", "--start 2500")
    local frame = number(wait_for("frame", function() return find("words", true) end))
    if has_message(frame, true) then error("a message before the threshold", 0) end
    wait_for("message", function() return has_message(frame) end, 1.4)
    wait_for("window", function() return find("words") end)
    wait_for("record", function() return record("words") end)
    stop(pid)
    wait_for("closing", gone("words"))
    -- Now it is known to be slow, so the message is there from the start.
    posix.write_file(dir .. "/init.lua", "tp.config{launch_message_after_ms = 2300}\n")
    msg("reload")
    _, pid = launch("words", "--start 800")
    frame = number(wait_for("frame", function() return find("words", true) end))
    if not has_message(frame) then error("no message for a slow program", 0) end
    stop(pid)
    wait_for("closing", gone("words"))
    posix.write_file(dir .. "/init.lua", "tp.config{}\n")
    msg("reload")
end)

test("an unannounced program is timed, then framed when it connects", function()
    os.execute("ln -sf " .. client .. " " .. dir .. "/plain; cp " .. client .. " " .. dir .. "/plainprog")
    local opts = { quiet = true, no_id = true, program = dir .. "/plainprog" }
    local _, pid = launch("plain", "--start 200 --draw 300", opts)
    wait_for("window", function() return find("plain") end)
    local r = wait_for("record", function() return record("plainprog") end)
    if r.ms < 450 or r.ms > 900 then error("recorded " .. r.ms .. " ms", 0) end
    stop(pid)
    wait_for("closing", gone("plain"))
    _, pid = launch("plain", "--start 100 --draw 400", opts)
    local frame = wait_for("frame", function() return find("plain", true) end)
    same(wait_for("window", function() return find("plain") end).id, frame.id, "same window")
    stop(pid)
    wait_for("closing", gone("plain"))
end)

test("a notice needs no reply, and the program list names it", function()
    posix.write_file(dir .. "/tamlinux/programs", "listed\torg.example.Listed\tListed Program\n")
    local sock = session:match("TAM_PANE_SOCKET=(%S+)")
    if out("command -v socat") ~= "" then
        os.execute("printf 'launch new id=listed0001 name=listed\\n' | socat -u - UNIX-CONNECT:" .. sock)
    else
        msg("launch new id=listed0001 name=listed")
    end
    same(wait_for("frame", function() return find("org.example.Listed", true) end).title, "Listed Program", "title")
    msg("launch end id=listed0001")
    same(#windows(), 0, "windows")
end)

test("join keeps a waiting launch and renews a finished one", function()
    msg("launch new id=joinjoin01 name=joiner app_id=joiner label=Joiner")
    same(msg("launch join id=joinjoin01 pid=" .. posix.getpid() .. " name=joiner"):match("id=(%w+)"),
        "joinjoin01", "waiting launch")
    same(#windows(), 1, "windows")
    msg("launch end id=joinjoin01")
    same(#windows(), 0, "windows after end")
    local id = msg("launch join id=joinjoin01 pid=" .. posix.getpid() .. " name=joiner"):match("id=(%w+)")
    if not id or id == "joinjoin01" then error("a finished ID was used again", 0) end
    msg("launch end id=" .. id)
    for _, bad in ipairs({
        "new", "new id=x name=a", "new name=a pid=-1", "old name=a", "new name=a color=red",
        "new name=a tag=0", "new name=a tag=10", "new name=a tag=abc",
        "new name=a tag=3 follow=2", "new name=a tag=3 follow=yes",
    }) do
        if not msg("launch " .. bad):find("tam%-pane msg:") then error("accepted: " .. bad, 0) end
    end
    same(#windows(), 0, "windows after bad requests")
end)

test("launch tag places frame and window with configurable follow", function()
    posix.write_file(dir .. "/init.lua", "tp.config{ launch_follow_workspace = true }\n")
    msg("reload")
    msg("dispatch tag view 1")

    -- Default place-and-go (follow=true): tag=3 moves view to tag 3 (mask 4).
    msg("launch new id=taggo0001 name=taggo app_id=taggo tag=3 label=TagGo")
    local f1 = wait_for("taggo frame", function() return find("taggo", true) end)
    same(f1.tags, "4", "taggo frame tags")
    local mon1 = wait_for("switched to tag 3", function()
        for line in msg("monitors"):gmatch("monitor\t([^\n]*)") do
            if line:find("name=" .. f1.monitor, 1, true) and line:find("tags=4\t", 1, true) then
                return line
            end
        end
    end)
    assert(mon1)
    msg("launch end id=taggo0001")
    wait_for("taggo gone", gone("taggo"))

    -- Explicit follow=0 overrides config default: places on tag 3, stays on tag 1.
    msg("dispatch tag view 1")
    msg("launch new id=tagstay01 name=tagstay app_id=tagstay tag=3 follow=0 label=TagStay")
    local f2 = wait_for("tagstay frame", function() return find("tagstay", true) end)
    same(f2.tags, "4", "tagstay frame tags")
    local mons = msg("monitors")
    for line in mons:gmatch("monitor\t([^\n]*)") do
        if line:find("name=" .. f2.monitor, 1, true) then
            if not line:find("tags=1\t", 1, true) then
                error("expected monitor to stay on tag 1, got: " .. line, 0)
            end
        end
    end
    msg("launch end id=tagstay01")
    wait_for("tagstay gone", gone("tagstay"))

    -- Config launch_follow_workspace = false stays on tag 1 unless follow=1.
    posix.write_file(dir .. "/init.lua", "tp.config{ launch_follow_workspace = false }\n")
    msg("reload")
    msg("dispatch tag view 1")
    msg("launch new id=tagcfg001 name=tagcfg app_id=tagcfg tag=3 label=TagCfg")
    local f3 = wait_for("tagcfg frame", function() return find("tagcfg", true) end)
    same(f3.tags, "4", "tagcfg frame tags")
    for line in msg("monitors"):gmatch("monitor\t([^\n]*)") do
        if line:find("name=" .. f3.monitor, 1, true) then
            if not line:find("tags=1\t", 1, true) then
                error("expected monitor to stay on tag 1 under config false, got: " .. line, 0)
            end
        end
    end
    msg("launch end id=tagcfg001")
    wait_for("tagcfg gone", gone("tagcfg"))

    -- No tag defaults to the focused workspace tag (tag 1 here).
    msg("dispatch tag view 1")
    msg("launch new id=tagdef001 name=tagdef app_id=tagdef label=TagDef")
    local f4 = wait_for("tagdef frame", function() return find("tagdef", true) end)
    same(f4.tags, "1", "tagdef frame tags")
    msg("launch end id=tagdef001")
    wait_for("tagdef gone", gone("tagdef"))

    posix.write_file(dir .. "/init.lua", "tp.config{}\n")
    msg("reload")
end)

test("a frame survives losing its display and the screen lock", function()
    local _, pid = launch("moved", "--start 900")
    local frame = wait_for("frame", function() return find("moved", true) end)
    msg("dispatch monitor disable " .. frame.monitor)
    local now = wait_for("other display", function()
        local w = find("moved", true)
        return w and w.monitor ~= frame.monitor and w
    end)
    same(now.id, frame.id, "same frame")
    msg("dispatch monitor enable " .. frame.monitor)
    posix.write_file(dir .. "/init.lua", 'tp.config{locker = "' .. locker .. '"}\n')
    msg("reload")
    msg("lock")
    wait_for("lock", function() return msg("lock_state"):find("locked=1") end)
    if not msg("launch new name=locked"):find("session is locked") then error("a frame behind the lock", 0) end
    wait_for("window", function() return find("moved") end)
    stop(tonumber(out("pgrep -n -f " .. locker)))
    stop(pid)
    wait_for("closing", gone("moved"))
end)

test("a test session keeps out of the user's times", function()
    local own = dir .. "/own"
    os.execute("mkdir -m 700 " .. own)
    local env = "env -u WAYLAND_DISPLAY -u DISPLAY -u TAM_PANE_SOCKET -u XDG_STATE_HOME HOME=" .. own ..
        " XDG_RUNTIME_DIR=" .. own .. " XDG_CONFIG_HOME=" .. own .. " "
    start(env .. "WLR_BACKENDS=headless WLR_RENDERER=pixman " .. pane .. " -d -c " .. dir .. "/init.lua", "own.log")
    local sock = wait_for("second compositor", function()
        return out("ls " .. own .. "/tam-pane/*.sock 2>/dev/null"):match("[^\n]+")
    end)
    start(env .. "TAM_PANE_SOCKET=" .. sock .. " WAYLAND_DISPLAY=" .. sock:match("([^/]+)%.sock$") ..
        " " .. client .. " --app-id own", "own-client.log")
    wait_for("drawing", function() return out("cat " .. dir .. "/own.log"):find("drew after") end)
    if out("find " .. own .. " -name launch-times") ~= "" then error("the times were written", 0) end
end)

local ok, err = pcall(function()
    posix.write_file(dir .. "/init.lua", "tp.config{}\n")
    start(base .. "WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=2 " .. pane ..
        " -d -c " .. dir .. "/init.lua", "pane.log")
    local sock = wait_for("compositor", function()
        local s = out("ls " .. dir .. "/tam-pane/*.sock 2>/dev/null"):match("[^\n]+")
        return s
    end)
    session = base .. "TAM_PANE_SOCKET=" .. sock .. " WAYLAND_DISPLAY=" ..
        sock:match("([^/]+)%.sock$") .. " "
    for _, t in ipairs(tests) do
        if not arg[3] or t[1]:find(arg[3], 1, true) then
            local good, why = pcall(t[2])
            print(("launch: %s: %s"):format(t[1], good and "ok" or "FAILED (" .. tostring(why) .. ")"))
            if not good then
                failed = true
                print(msg("windows"))
                if not os.execute("kill -0 " .. pids[1] .. " 2>/dev/null") then error("tam-pane is gone", 0) end
                for i = #pids, 2, -1 do stop(pids[i]) end
                posix.sleep(0.2)
            end
        end
    end
end)
for i = #pids, 1, -1 do stop(pids[i]) end
posix.sleep(0.1)
if not ok or failed then
    print(err or "")
    print(out("grep -vE 'output|loaded' " .. dir .. "/pane.log | tail -60"))
end
posix.rmtree(dir)
os.exit(ok and not failed and 0 or 1)
