-- SPDX-License-Identifier: GPL-3.0-or-later
-- io.lines counts an unterminated final line too.
local failed = false
for _, path in ipairs(arg) do
    local count = 0
    for _ in io.lines(path) do count = count + 1 end
    if count >= 1000 then
        io.stderr:write(("%s has %d lines (maximum 999)\n"):format(path, count))
        failed = true
    end
end
if failed then os.exit(1) end
