# Smart charge limit (battery protection)

## Findings (this machine, Lenovo 21D0, UPower 1.91.5, kernel ideapad_acpi)
- No sysfs `charge_control_*_threshold` on BAT0; IdeaPad `conservation_mode` exists but is root-only.
- UPower reports `ChargeThresholdSupported=true`, `ChargeThresholdSettingsSupported=4`
  (firmware-optimized only: start/end values are firmware-chosen, not user-settable),
  `ChargeThresholdEnabled=false`, thresholds 0.
- UPower `EnableChargeThreshold(b)` is the standard switch; polkit allows the active
  local session (`org.freedesktop.UPower.enable-charging-limit`, allow_active yes).
  Threshold properties are read-only over D-Bus (verified).

## Hard constraints
- No direct sysfs writes, no pkexec: go through UPower only.
- Never call the enable method except from an explicit user toggle.
- UI shows what UPower reports back, never an optimistic guess.
- Unsupported hardware hides the row entirely.

## AC
- AC-01 BatteryService reads supported/settingsSupported/enabled/start/end via busctl
  multi-property get; parser is pure JS with a node harness check.
- AC-02 Toggling calls `EnableChargeThreshold` then re-reads state.
- AC-03 Sidebar power section shows ChargeLimitRow (title + subtitle + toggle)
  mirroring LidPolicyRow when supported; hidden when unsupported.
- AC-04 Subtitle reflects capability: firmware-managed (bit 4), reported end
  threshold, or generic hint.
- AC-05 Shell restarts clean; check-shell.sh passes.

## Addendum: custom threshold (software hysteresis)
Firmware values are not settable on this class (bit 4 only), so a custom
ceiling is emulated: charge with the firmware limit off, turn it on at the
ceiling, turn it back off 5 points below. Persisted as
`power.chargeLimitPercent` (0 = off, clamped 60-100).
- AC-06 clampChargeLimit / chargeLimitAction pure logic verified by node harness.
- AC-07 Sidebar shows slider row (60-100 step 5) + turn-off button when active;
  manager resumes on shell start and after every threshold re-read.
