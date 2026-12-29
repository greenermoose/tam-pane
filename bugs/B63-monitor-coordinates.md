# B63 String monitor positions bypass coordinate limits

- **Status:** Fix available
- **Severity:** medium
- **Date:** 2026-12-29

A position of '0,32769' passed where {0,32769} failed. The string
parser used unchecked integer conversions. Both forms now check the same
inclusive bounds. The Lua controls test covers both limits and malformed
modes.
