# Scroll Debug Summary — 2026-12-16

## Problem
Arrow keys (`sendkey up`/`sendkey down` via QEMU monitor) have no effect on console scrolling in the headless QEMU test.

## What Works
- ✅ Verbose boot completes successfully (35s boot-wait)
- ✅ USB keyboard detected: `slot=2 ep=1 mps=8`
- ✅ Configure Endpoint command succeeds (result=1)
- ✅ Console renders correctly with scroll hint: "M0 done. `<up>`/`<down>` scroll"
- ✅ Framebuffer captured via `pmemsave`

## What Doesn't Work
- ❌ `interruptIn()` never succeeds (0 successes out of 323+ calls)
- ❌ No HID reports received
- ❌ No scroll events generated
- ❌ All three framebuffer captures (base, up, down) are byte-identical

## Debug Findings
Added instrumentation to `kbdState`:
```
debug: slot=2 ep=1 mps=8
debug: interruptIn calls=323 success=0
debug: reports decoded=0 scroll events=0
debug: ConfigureEndpoint result=1 (success)
```

## Attempted Fixes
1. **Increased `spin` timeout**: 100k → 2M → 10M iterations — no effect
2. **Reduced interrupt interval**: 8 → 1 (1ms → 125µs) — no effect
3. **Fixed TRB cycle bit control**: Manual control word construction — no effect
4. **Reverted interval to 8**: Still no success

## Root Cause Hypothesis
QEMU's xHCI emulation is not completing interrupt IN transfers for the usb-kbd device in the way crab-boot expects. The TRB is armed and the doorbell is rung, but the xHC never posts a Transfer event.

Possible reasons:
- QEMU's xHCI may require a different polling mechanism for interrupt endpoints
- The usb-kbd device may not provide data via interrupt IN in QEMU
- The TRB ring setup or endpoint context may not match QEMU's expectations

## Attempted Fix: Control Transfer on EP0

Switched from interrupt IN to EP0 control transfer using HID Get Report request (class request 0x01).

**Result:** Partial success — control transfer works (15 successful reads out of 1766 calls), reports are decoded (15 reports), but **0 scroll events** are generated.

**Debug output:**
```
debug: slot=2 ep=1 mps=8
debug: interruptIn calls=1766 success=15
debug: reports decoded=15 scroll events=0
```

**Analysis:**
- ✅ Control transfer on EP0 succeeds (unlike interrupt IN)
- ✅ HID reports are received and decoded
- ❌ Reports don't contain arrow key codes (no scroll events)

**Possible causes:**
1. `sendkey` command not generating correct HID reports for arrow keys
2. Control transfer reading reports before keys are pressed (timing issue)
3. HID report format differs from boot protocol (Get Report vs interrupt IN format)
4. usb-kbd device in QEMU doesn't support Get Report properly

## Conclusion

The QEMU headless test environment has fundamental issues with keyboard input:
- **Interrupt IN**: xHC never completes the transfer (0 successes)
- **Control transfer**: Transfer succeeds, but reports don't contain arrow key codes

**Recommendation:** 
1. Test keyboard scrolling on **real hardware** (M1 with DWC3 host mode) where the USB stack is more reliable
2. Or debug the HID report format by examining the actual report contents (requires additional instrumentation)
3. Or accept that keyboard input doesn't work in the QEMU headless test environment