# Changelog

## 1.0.1.3

### Fixed

- **Vibration not working on some DirectInput pads** - pads that report force
  feedback but have no HID output report (e.g. TWIN USB JOYSTICK) showed
  "Vibration on" in the test but never actually vibrated. The force-feedback
  structure was built with 32-bit offsets even in the 64-bit build, so the
  effect was rejected silently. It is now sized and filled correctly for
  64-bit, so vibration reaches the real motors.
- **Vibration dead in 64-bit games** - the DirectInput proxy read the effect
  parameters at the wrong offsets on 64-bit, so the game's rumble request
  produced no magnitude. Offsets are now correct for 64-bit; 32-bit games were
  already fine.

### Improved

- **Honest vibration status** - a controller that physically has no rumble now
  shows "Vibration: not supported" and its per-slot vibration switch is
  disabled, instead of a misleading "on"/"off" toggle.

### Notes

- All changes from 1.0.1.2 and earlier are included.

## 1.0.1.2

### Fixed

- **Crashes in some games (Blur, Cars 2, PES and similar)** — the game crashed
  with `0xc0000005` inside its own exe when releasing the DirectInput object.
  Root cause: the system `Release` reads a DWORD **before the vtable** (the
  adjustor); copying the vtable into a separate array made that slot garbage.
  The vtable is now patched **in place** (with `VirtualProtect`) and the COM
  object is left untouched.
- **Device class detection in EnumDevices** — some games call `EnumDevices`
  with `DI8DEVCLASS_GAMECTRL = 4` rather than `DI8DEVTYPE_*` (> 0x14). The
  class-4 path used to return zero pads, so the game read a NULL pointer and
  crashed. Class 4 now correctly enumerates game controllers.
- **Calling-convention crash** — every virtual-pad COM method is now
  `__stdcall`; cdecl corrupted the stack (ESP) and crashed.

- **Controllers not working in some games** — the virtual DirectInput pad is
  now complete: `EnumObjects` returns 39 objects (6 axes, 1 POV, 32 buttons)
  with correct type/offset/flags. `GetProperty` and `GetCapabilities` fill in
  the real axis range and force-feedback bits (a pointer bug on `DIPROP_RANGE`
  used to crash). Vibration is forwarded through `XInputSetState` to the
  physical pad, Z/Rz map to the triggers and the POV maps to the d-pad. The
  profile is re-read on every `EnumDevices`, so settings changes apply without
  relaunching the game.
- **Settings/config tools crashing in the game folder (PES 2012/2013 and
  similar)** — the proxy DLLs sit in the game folder, so Windows loads them
  into *every* exe there. Inside `settings.exe` the dinput8 proxy hid all
  controllers, and the tool crashed. Each proxy now reads a `host=` line from
  `mapivo.ini` and only acts inside the exe the profile was installed for;
  in any other exe (`settings.exe`, launchers, crash reporters) it passes
  through untouched, so those tools keep seeing the real controllers.
- **Games that load XInput by name getting no virtual pad (PES 2012)** —
  PES 2012 names `xinput1_1.dll` at runtime instead of importing it, so the
  proxy was never placed and the pad never reached the game. The hook now
  detects the XInput DLL a game references at runtime and proxies that name,
  while the DLL name shown in the UI matches what actually gets installed.
- **Real pad seen twice** — when the game used both DirectInput and XInput,
  the dinput8 and xinput proxies now coexist correctly instead of one being
  dropped, so the pad is served without the real device showing up twice.
- Stale proxy DLLs from an earlier install are removed, so switching a game
  from one XInput variant to another no longer leaves the old DLL behind.

### Improvements

- **Host-gate architecture to prevent bugs** — each proxy (xinput and dinput8)
  reads a `host=` line from `mapivo.ini` and only acts inside the exe the
  profile was installed for. In any other exe in the game folder
  (`settings.exe`, launchers, crash reporters) it passes through untouched, so
  those tools no longer crash and still see the real controllers.
- **Reverse DirectInput-to-XInput bridge** — a physical DirectInput pad now
  also appears in a virtual XInput slot, so games that poll only XInput slot 0
  receive the second pad too.

### Notes

- Everything from 1.0.1.1 and earlier is included.

## 1.0.1.1

### Fixed

- **Game crashes on launch after "Copy to game" (WWE 2K15 and similar)** —
  the PE reader read the import descriptor at the wrong offsets, so the exe
  was treated as importing nothing and every `xinput*.dll` plus `dinput8.dll`
  was dropped into the game folder. Some game loaders reject that set at
  startup. The import table is now read correctly, and only the DLLs the exe
  actually imports are copied. A launcher exe is resolved to its sibling game
  exe first, so importing from a launcher works too.
- **Hook crash at startup** — the per-slot summary log passed a single
  character instead of a string to `wsprintfA`, which faulted inside
  `user32!wvsprintfA`. The line is now built in single-argument steps.
- **Missing rumble capability** — a pad reached through the system XInput
  driver did not advertise force feedback, so games skipped vibration
  entirely. The capabilities are reported with the FFB bit set while keeping
  the driver's real motor resolutions.
- **Virtual-pad input delay** — the virtual pad was refreshed only every
  10 ms, so on some machines a button press reached the game one frame or
  more late. The refresh interval is now 5 ms and the loop keeps a fixed
  deadline instead of drifting, which removes the accumulated delay.
- **Sleep granularity** — the driver asks Windows for a 1 ms timer while it
  runs, so the 5 ms cadence is actually met instead of sliding to the default
  15.6 ms system tick.

### Notes

- The virtual-pad thread now runs at the process's normal priority. Raising it
  was tried and made things worse when the game itself was raised: on a slower
  CPU the input thread lost the race against the game's own threads, which
  added the very delay the fix was meant to remove.
- Everything from 1.0.1 is included.

## 1.0.1

### Added

- **In-app update check** — the Settings page now shows the installed version
  and a "Check for updates" button. It reads the latest release from GitHub
  and reports whether a newer build exists.
- **One-click in-app update** — when a newer version exists, pressing
  "Download update" fetches the setup, installs it silently, and reopens
  Mapivo automatically on the new version. No manual download or file copying.
- **Update prompt on launch** — Mapivo checks for updates at startup. If a
  newer build is available a dialog offers **Download update** or **Later**,
  so the update is never forced.
- **Version shown in the UI** — the real version (1.0.1) now appears in the
  sidebar footer and the Settings page, and in the assembly metadata.

- **Trigger mapping on DirectInput pads** — triggers reported as raw buttons
  (`b6`/`b7` on many pads) can now be bound from the mapping dropdown. The
  device profile defaults are merged with the user map, so triggers work on a
  fresh game profile without editing anything.
- **Mapping source list** — the source dropdown now offers all canonical
  buttons, the analog axis sources (`lx+`, `ly-`, `rx+`, `ry-`, …) and, on a
  DirectInput pad, raw buttons `b0..b31`.
- **"No profile" state in the dashboard** — after deleting the selected
  profile, the game stays in the list and is shown as having no profile.
- **Pressed highlight** — pressing a button now lights the pad preview with a
  brighter, saturated blue and a glow so it is obvious which control is being
  pressed.

### Fixed

- **L3/R3 highlight position** — the press indicator now sits centered on the
  correct stick circle instead of being offset.
- **Pad after minimize** — the pad no longer drops out when the window is
  minimized and restored (DirectInput cooperative level now uses
  `DISCL_BACKGROUND | DISCL_NONEXCLUSIVE`).
- **XInput rumble when the hook DLLs are copied into the game folder** —
  in some games the rumble reached the pad but the motor would not spin
  ("tries but is stuck"). The hook now mirrors the weak channel onto the big
  motor and gives every idle→active transition a short full-power kick to
  break stiction, then settles on the requested strength. The same kick/mirror
  also applies on the virtual-driver path. DirectInput rumble already worked.
- **Modal action row spacing** — a divider and consistent gap were added above
  the action buttons so "Cancel" and the primary button no longer run together.

### Notes

- Rumble is re-sent while active so pads that treat each report as one-shot
  keep spinning, and a stop report is sent when the effect ends.
- Verified on the Release build; the in-app update flow (check, download,
  install, reopen) was tested end to end.
