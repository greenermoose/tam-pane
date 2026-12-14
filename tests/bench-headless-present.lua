#!/usr/bin/env luajit
-- SPDX-License-Identifier: GPL-3.0-or-later
-- Compare headless compositor presentation CPU time.

local script_dir = arg[0]:match("^(.*)/[^/]+$") or "."
local home = os.getenv("HOME") or ""
package.path = table.concat({
    os.getenv("TAM_LUA_PATH") and (os.getenv("TAM_LUA_PATH") .. "/?.lua") or "",
    script_dir .. "/../../libtam/lua/?.lua",
    home ~= "" and (home .. "/.local/share/tamlinux/lua/?.lua") or "",
    "/usr/share/tamlinux/lua/?.lua",
    package.path,
}, ";")

local ffi   = require("ffi")
local bit   = require("bit")
local posix = require("tam.posix")
local proc  = require("tam.proc")
local cli   = require("tam.cli")
local C     = posix.C

local S_IFSOCK = 0xc000

local function is_socket(path)
    local st = posix.stat(path)
    return st ~= nil and bit.band(st.mode, posix.S_IFMT) == S_IFSOCK
end

local function cpu_ms(pid)
    local text = assert(posix.read_file("/proc/" .. pid .. "/stat"))
    local after = assert(text:match(".*%)%s+(.*)$"))
    local fields = {}
    for tok in after:gmatch("%S+") do fields[#fields + 1] = tok end
    -- fields[12] = utime, fields[13] = stime (1-based after ')')
    local ticks = tonumber(fields[12]) + tonumber(fields[13])
    local clk_tck = tonumber(C.sysconf(posix._SC_CLK_TCK))
    return ticks * 1000.0 / clk_tck
end

local function spawn_server(compositor, env, log_path)
    local pid = C.fork()
    if pid < 0 then error("fork failed: " .. posix.strerror()) end
    if pid == 0 then
        local fd = C.open(log_path, bit.bor(posix.O_CREAT, posix.O_WRONLY, posix.O_TRUNC), ffi.cast("int", tonumber("644", 8)))
        if fd < 0 then C._exit(127) end
        C.dup2(fd, 1)
        C.dup2(fd, 2)
        if fd > 2 then C.close(fd) end
        local list = {}
        for k, v in pairs(env) do list[#list + 1] = k .. "=" .. tostring(v) end
        local cenv = ffi.new("char*[?]", #list + 1)
        local keep = {}
        for i = 1, #list do
            local b = ffi.new("char[?]", #list[i] + 1, list[i])
            keep[i] = b
            cenv[i - 1] = b
        end
        cenv[#list] = nil
        local cargv = ffi.new("char*[2]")
        local b0 = ffi.new("char[?]", #compositor + 1, compositor)
        cargv[0] = b0
        cargv[1] = nil
        C.execve(compositor, cargv, cenv)
        local _ = keep
        C._exit(127)
    end
    return pid
end

local function poll_pid(pid)
    local st = ffi.new("int[1]")
    local r = C.waitpid(pid, st, posix.WNOHANG)
    if r == pid then
        local sig = bit.band(st[0], 0x7f)
        return sig == 0 and bit.rshift(bit.band(st[0], 0xff00), 8) or -sig
    end
    return nil
end

local function stop_server(pid)
    C.kill(pid, posix.SIGTERM)
    local deadline = posix.monotonic() + 5.0
    while posix.monotonic() < deadline do
        local rc = poll_pid(pid)
        if rc ~= nil then return rc end
        posix.sleep(0.02)
    end
    C.kill(pid, posix.SIGKILL)
    local st = ffi.new("int[1]")
    C.waitpid(pid, st, 0)
    local sig = bit.band(st[0], 0x7f)
    return sig == 0 and bit.rshift(bit.band(st[0], 0xff00), 8) or -sig
end

local function run_one(compositor, client)
    local dir = assert(posix.mkdtemp("tam-pane-present-"))
    local log_path = posix.join(dir, "server.log")
    local env = posix.environ()
    for _, k in ipairs({ "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DISPLAY", "TAM_PANE_SOCKET" }) do
        env[k] = nil
    end
    env.XDG_RUNTIME_DIR = dir
    env.XDG_STATE_HOME = dir
    env.XDG_CONFIG_HOME = posix.join(dir, "config")
    env.WLR_BACKENDS = "headless"
    env.WLR_HEADLESS_OUTPUTS = "1"

    local pid = spawn_server(compositor, env, log_path)
    local ok, err = pcall(function()
        local display = nil
        for _ = 1, 200 do
            local entries = posix.listdir(dir) or {}
            local sockets = {}
            for _, name in ipairs(entries) do
                if name:match("^wayland%-") and is_socket(posix.join(dir, name)) then
                    sockets[#sockets + 1] = name
                end
            end
            if #sockets == 1 and is_socket(posix.join(dir, "tam-pane", sockets[1] .. ".sock")) then
                display = sockets[1]
                break
            end
            if poll_pid(pid) ~= nil then
                error("compositor exited before listening")
            end
            posix.sleep(0.05)
        end
        if not display then
            error("compositor did not open its socket")
        end
        env.WAYLAND_DISPLAY = display
        io.write(compositor .. "\n")
        io.flush()
        for _, workload in ipairs({ "shm", "subsurface" }) do
            local start = cpu_ms(pid)
            proc.run({ client, workload }, { env = env, timeout = 30, check = true })
            io.write(string.format("  compositor CPU %.1f ms over 330 frames plus client setup\n", cpu_ms(pid) - start))
            io.flush()
        end
    end)

    local rc = stop_server(pid)
    if not ok then
        local log_data = posix.read_file(log_path)
        if log_data then io.write(log_data); io.flush() end
        posix.rmtree(dir)
        error(err, 0)
    end
    posix.rmtree(dir)
    if rc ~= 0 then
        error("compositor exited with status " .. tostring(rc))
    end
end

local parsed = cli.parse(arg, {
    flags = { help = true },
    options = { client = true },
    shorts = { h = "help" },
})
if parsed.help or #parsed.positional == 0 then
    io.write("usage: bench-headless-present.lua [--client PATH] COMPOSITOR...\n")
    os.exit(parsed.help and 0 or 2)
end
local client = assert(posix.realpath(parsed.client or "build/tests/bench_present"), "client binary not found")
for _, comp in ipairs(parsed.positional) do
    run_one(assert(posix.realpath(comp), "compositor not found: " .. comp), client)
end
