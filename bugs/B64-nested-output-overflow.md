# B64 Overflow requests too many nested outputs

- **Status:** Fix available
- **Severity:** medium
- **Date:** 2026-12-29

An overflowing WLR_WL_OUTPUTS converted to LONG_MAX and drove the
window creation loop. Check ERANGE before startup. The nested backend
test checks overflow and zero without creating those windows.
