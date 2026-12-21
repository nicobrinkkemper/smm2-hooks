# smm2-hooks

Runtime instrumentation framework for Super Mario Maker 2 (Switch v3.0.3). Built on [LibHakkun](https://github.com/fruityloops1/LibHakkun).

## What It Does

Hooks into SMM2 functions at runtime to capture game state — state transitions, physics values, player fields — and logs them to SD card for analysis.

Designed as a reusable base that other mods (like [MM2Chaos](https://github.com/waluigi3/MM2Chaos)) can build on.

## Current Plugins

### State Logger
Hooks `StateMachine::changeState` and logs every state transition to `sd:/smm2-hooks/states.csv`:
```
frame,old_state,new_state,sm_ptr
120,1,3,0x2121609040
135,3,2,0x2121609040
```

## Project Structure

```
include/
  smm2/
    frame.h       - Per-frame callback hook
    log.h         - SD card logging utility
    player.h      - PlayerObject field offsets & state IDs
    hooks.h       - Top-level init
src/
  frame.cpp       - procFrame_ trampoline
  state_logger.cpp - StateMachine::changeState hook
  main.cpp        - Entry point (hkMain)
syms/
  v303.sym        - SMM2 v3.0.3 symbol addresses
config/           - LibHakkun build config
sys/              - LibHakkun (submodule)
```

## Download

Prebuilt files are on the [Releases](https://github.com/nicobrinkkemper/smm2-hooks/releases)
page: `exefs/subsdk4` and `exefs/main.npdm` for SMM2 v3.0.3, with an
`INSTALL.txt` that gives the Eden and Atmosphere paths. Each release also
carries the stdlib archive it was built with, for building from source.

## Build

Requires `clang`, `lld`, `llvm-ar`, `cmake`, `ninja` and `python3`
(cross-compiles to AArch64 natively — no devkitPro needed).

On Ubuntu/WSL:
```bash
sudo apt install clang lld llvm ninja-build cmake python3
```

Once per checkout: the submodule, the AArch64 musl + libc++ that LibHakkun
links against (extracts into `lib/std/`), and sail, the tool that parses
`syms/*.sym`:
```bash
git submodule update --init --recursive
curl -L https://github.com/fruityloops1/LibHakkun/releases/download/stdlib-19.1.0-2/stdlib-19.1.0_clang_19.1.7.tar.xz | tar -xz
python3 sys/tools/setup_sail.py
```

`sys/tools/setup_libcxx_prepackaged.py` would do that download, but the
pinned LibHakkun asks for a release tag that does not exist
(`stdlib-19.1.0-3`) and fails with "not an lzma file". The archive on
`stdlib-19.1.0-2` is gzip despite its name, hence `tar -xz`. The stdlib
attached to each release of this repo is the one that release was built
with, and it really is xz: `tar -xJf stdlib-19.1.0_clang_19.1.7.tar.xz` at
the repository root.

Then:
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -GNinja
ninja -C build
```

Output: `build/exefs/subsdk4` (the mod, also `build/smm2-hooks.nso`) and
`build/exefs/main.npdm`. Install both as the game's ExeFS mod; see
`INSTALL.txt` in a release for the paths.

## Driving the game from an agent

- `mcp/` — an MCP server (`mcp/server.py`, see `mcp/README.md`) that reports one
  truthful emulator state (`eden_state`: mode, real config, `status.bin`, mods,
  log), launches/kills Eden, installs generated levels, navigates the game,
  takes screenshots, and owns a single GDB session with hardware
  breakpoints/watchpoints only. `mcp/ctl.py` runs one tool from a shell;
  `mcp/panel.py` serves the same tools as a web page of buttons.
- `.claude/skills/eden-debug/` — the procedure around those tools: what each
  mode means (edit-time vs run-time), when to attach GDB, how to find the
  ASLR base, teardown.
- `tools/` — the scripts the server wraps (`emu_session.py`, `smm2.py`,
  `boot_to_editor.py`, `automate.py`, `gen_test_levels.py`, `parse_course.py`).

Common tasks, from an agent (MCP tools) or a shell (`mcp/.venv/bin/python mcp/ctl.py <tool> '<json args>'`):

- **Look at a course in the editor:** `game_boot` with `target: "editor"`
  and `file` (a `.bcd`, a dataset `.zlib` or a plain body), plus
  `sub_area: true` for the sub area. It opens the editor in ~15 s and never
  passes Coursebot, so nothing is deleted as invalid. The editor opens as
  Coursebot entry 0 (or `slot`), so leave without saving:

      mcp/.venv/bin/python mcp/ctl.py game_boot '{"target":"editor","file":"/path/3002534.zlib","sub_area":true}'

- **Get a real uploaded course:** `python3 tools/hf_course.py <data_id> -o <dir>`
  fetches it from the TheGreatRambler/mm2_level dataset (26.6M courses, up to 2022).
  Real courses pass the game's own checks; generated ones may not.
- **Move around the editor:** `game_input` with `"X"` (finger cursor), then
  `{"stick":"0,32767","ms":5000}` scrolls up.
- **Tap the touch screen:** `game_input` with `{"tap":"375,216","tap_frames":6}`
  puts a finger at that point (1280x720 screen pixels, y down) for six game
  frames. In the editor a tap on an empty cell places the palette's part there;
  `edit_records` shows it. The game reads the touch screen while docked, as
  every launch here is.
- **Play a course in Coursebot:** `level_install` into a slot, then
  `game_boot` with `target: "coursebot"` and that slot. A Coursebot visit deletes
  courses the game finds invalid, so every boot first backs up all slots to
  `~/.cache/smm2-hooks/slot-backups` and warns when one changed by the time the
  boot finished; a deletion later in the session shows only against that backup.

Eden here runs portable: its config and log live in `Documents/eden/user/`,
while NAND, SD and mods sit under `AppData/Roaming/eden` as named in that
config. The MCP reads the config; `emu_session.py` still edits the AppData ini
and is wrong about the GDB stub until it is switched to `mcp/eden.py`.

## Docs

| Doc | What |
|-----|------|
| `docs/status-system-spec.md` | `status.bin` fields, scene modes, requirements |
| `docs/probe.md` | function probes: `probe.txt` hooks + field paths → `probe.log` (Eden has no hardware breakpoints); a changed `probe.txt` is loaded at the next course start or Start Over, no relaunch |
| `docs/perf.md` | `perf.txt`: performance mode, the MM2Chaos stubs (no drawing, layout or sound links) for unwatched runs; `tools/perf.py on/off/fps` with the measured frame rate |
| `docs/automation-workflow.md` | Boot sequences and timings |
| `docs/eden-gdb-workflow.md` | GDB against Eden's stub |
| `docs/level-generation.md` / `docs/level-modification.md` | Test levels, BCD layout |
| `docs/tooling-gaps.md` | What keeps breaking, and what is fixed |
| `docs/botting-patches.md` | Patches used by the automation |
| `docs/patches.md` | pchtxt patches versioned in `patches/`, toggled with `eden.py --enable/--disable` or MCP `eden_patches` |
| `docs/theme-override.md` | `theme.txt`: every course loads with that theme (reaches a theme installed in slot 10) |
| `docs/direct-boot.md` | `boot.txt` + `file`: boot straight into a chosen course from the play buffer (~16 s), `area 1` to start in its sub area, `place x y n` (also live through `ctl.txt`) to put the player somewhere, or a course file into the editor; `game_boot` / `tools/trace.py` use it by default; slot backups around Coursebot; `tools/hf_course.py` fetches uploaded courses |
| `docs/frame-capture.md` | `hold.txt`: the game waits after each frame until the host grabs the window; a frame-exact Eden capture beside smm2-sim frames (`tools/frame_capture.ps1`, `tools/sim_frames.mjs`, `tools/side_by_side.py`) |

## Adding Hooks

1. Add the symbol's offset in the main module to `syms/main.sym`
2. Create a hook with `HkTrampoline` + `installAtSym` (a small one to read: `src/theme_override.cpp`)
3. Use `smm2::log::Logger` for output
4. Init from `hkMain()` in `src/main.cpp`

## Credits

- [LibHakkun](https://github.com/fruityloops1/LibHakkun) by fruityloops1
- [MM2Chaos](https://github.com/waluigi3/MM2Chaos) by waluigi3 — original framework this was extracted from
- Mario Possamodder — state enum names
- Abood (aboood40091) — NSMBU cross-references

## License

MIT
