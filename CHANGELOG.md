# NetHarness: what changed

Newest first. Not every version was a separate download. How to use it all is in
[docs/commands.md](docs/commands.md).

## 1.18

`SCREENSHOT` and `SHOTREGION` always answer. With no screen open yet
(early in a boot), a region entirely off the screen, or no memory for the buffer, 1.17 sent
nothing and the client waited for its timeout; 1.18 replies at once and `nhctl.py` says
"no screen to capture". Nothing else changed: the PC tools need no update for 1.17 machines.

## 1.17

The custom chips, as the OS sees them:

- `CHIP` - the chipset (OCS/ECS/AGA, PAL/NTSC), which DMA channels are on (bitplanes, copper,
  blitter, sprites, disk and the four audio channels), the interrupts enabled and pending, audio
  modulation, the beam line, and the front screen's size, depth and mode ID.
- `COPPER` - the copper lists on screen, decoded: graphics.library's start-up list (display
  window, sprite pointers) and then the frame list (the screens' colours, bitplane pointers and
  splits), with register names and the pointers put back together. `COPPER SHF` shows an
  interlaced display's short frame.
- `SPRITES` - the eight hardware sprites: where their data is, position, height, whether they are
  attached, and who has them (sprite 0 is the mouse pointer; graphics parks unused ones on an
  empty sprite).
- `PALETTE` - the front screen's colours (24-bit on AGA).
- Most custom-chip registers are write-only, so these come from graphics.library's own records
  and from chip RAM; only the registers that can be read without side effects are read
  (DMACONR, VPOSR, VHPOSR, ADKCONR, INTENAR, INTREQR, DENISEID). Audio is therefore which channels
  are playing and their interrupts - Paula's period, volume and sample pointers can't be read back.
- `nhmcp.py`, the MCP server, now has tools for everything new in 1.14-1.17: `amiga_peek`,
  `amiga_poke`, `amiga_tasks`, `amiga_libs`, `amiga_disasm`, `amiga_where`, `amiga_crash`,
  `amiga_leak`, `amiga_chip`, `amiga_copper`, `amiga_sprites` and `amiga_palette`.

## 1.16

Find memory leaks:

- `LEAK START <program>`, then run the program. Every `AllocMem` and `AllocVec` it makes is
  recorded with its size and where in the program it came from; a `FreeMem` or `FreeVec` by any
  task removes the entry. `LEAK` shows what is left - once the program has ended, that is what
  it leaked:

      the program has ended, so everything below was LEAKED (5 blocks, 3151 bytes known):
        #20   AllocMem      100 bytes at 0x08210dd8  from leaktest seg 0 +0x144
        #23   AllocVec     2000 bytes at 0x0821795c  from leaktest seg 0 +0x162
        #31   AllocVec       52 bytes at 0x0820d7e4  from ROM 0xf96848  <- called from leaktest seg 0 +0x1c8

  The last line is a file that was never closed: dos allocated its handle, and the report still
  points at the `Open()` in the program, by finding the first real return address into the
  program's code on its stack.
- `LEAK STOP` stops recording and keeps the report; `LEAK OFF` also gives exec back its own
  functions.
- How it works: small stubs for the four exec functions go into memory of their own that is
  never freed, and always do the real work; they only call the tracker while a harness has it
  switched on, and a harness that exits waits until no task is inside it. So stopping or
  updating the harness mid-run is safe. The tracker never allocates and uses very little stack -
  it runs on whichever task allocates.
- `leaktest` (in `amiga/`) leaks on purpose, to try it.

## 1.15

Catch crashes:

- `CRASH ON` watches every task that has no trap handler of its own. When one crashes (an
  illegal instruction, divide by zero, an address error, line-A/F, `TRAP #n`, ...) the harness
  records the exception, all 16 registers, the CPU's exception frame with its fault address,
  the top of the task's stack and its name.
- Then it **suspends the program** - leaves it asleep, holding what it had - so the machine
  carries on. (A crashing task normally gets a dead-end alert: a guru, then a reboot, which
  also loses the evidence.) Crashes that can't be resumed that way - bus-error frames, a
  68000's bus/address errors, crashes in supervisor mode - are recorded and passed on as
  before. `CRASH PASS` records every crash and always passes it on.
- `CRASH` alone shows the last four, newest first: what happened, the PC (and, for a divide by
  zero, the instruction that did it), which program and offset it was in, the registers,
  the stack, and a disassembly with the faulting instruction marked. `TASKS` marks the
  suspended programs. `CRASH OFF` gives the OS back its own handler; `CRASH CLEAR` empties
  the record.
- The catcher lives in memory of its own that is never freed, so a harness restart or
  `UPDATE` keeps both it and the records (tasks point at it, so it must outlive the harness).
  It is 68000 code and reads a task's stack only when the stack pointer is inside that task's
  own stack.
- `crashtest illegal|div0|odd|trap|linef` (in `amiga/`) crashes on purpose, to try it.

## 1.14

Look inside the machine:

- `PEEK <addr> <len> [file]` dumps memory and `POKE <addr> <hexbytes>` writes it. Reads
  only touch memory exec knows about (any RAM, chip RAM from address 0) and the Kickstart
  ROM, and writes only RAM: a read of an unmapped address can hang real hardware, and some
  CIA and custom-chip registers change state when they are read, so those are refused.
- `TASKS` lists every task and process: priority, state, the signals it waits for, its
  stack size and how much is in use, and where its code segments sit in memory.
- `LIBS`, `DEVS` and `RESOURCES` list name, version, open count and base address.
- `DISASM <addr> [count] [--a6 <library>]` disassembles 68k code on the PC (Capstone) and
  names the library calls. It follows `a6`: `movea.l 4.w,a6` is exec, and when code loads
  a6 from a variable (`movea.l _DOSBase,a6`) it reads that variable and matches the base
  against the running libraries, so `jsr -$1e(a6)` comes out as `dos/Open`. The names come
  from the NDK's .fd files, read where your NDK is (set `NH_FD_DIR`, or it looks in the
  usual amiga-gcc place); they are not shipped with NetHarness.
- `WHERE <addr>` says which running program's code an address is in, and the offset.
- Needs `pip install capstone` on the PC for DISASM; everything else needs nothing new.

## 1.13

The Amiga program.

- The harness survives its TCP/IP stack going away. When the stack's errors
  say it is gone (ENETDOWN and the like - a stack whose core crashed, or one
  stopped without telling its clients), the harness closes its sockets and
  bsdsocket.library and waits for the stack to come back, as it does at boot.
  Before, a failing WaitSelect() was retried at once, forever, at priority
  20: the mouse still moved but the harness never answered again, and the
  machine needed a reboot. Ctrl-C still ends the harness.

## 1.12

The PC window only: the Amiga program is unchanged and still reports 1.11.

- A click in `nhgui.py` is sent at once, ahead of any picture still being
  fetched, and the window waits a moment before fetching the next one so that
  a double-click is not split by a picture in between. Clicks felt hit-and-miss
  on a real A4000 before: they queued behind slow pictures.
- The status line says "Click sent..." when a click goes out, and a second
  picture follows a few seconds later, when a program it started has had time
  to open its window.
- The second click of a double-click goes straight out, without moving the
  pointer first: moving it took long enough on a 68060 for Workbench to see
  two single clicks.
- `test_dblclick.py` double-clicks the way a hand does - uneven gaps, a few
  pixels of wobble, at any moment of the refresh - and counts how many open
  the drawer.

## 1.11

- `EXEC` with a task priority: `nhctl.py --pri N EXEC ...` (-20..19). The
  commands the harness starts used to run at priority 0, behind any
  full-screen game that never waits; `--pri 5` gets a grab or a `Status` in
  ahead of it.
- `nhctl.py STATUS` and `WAITUP [secs]`: is the Amiga up, and wait until it
  is (see [docs/notes.md](docs/notes.md#is-it-up)).
- `nhgui.py`: a window on the PC that shows the Amiga's front screen and
  passes on clicks, drags, menu picks and typing (see [docs/window.md](docs/window.md)).
- Screenshots and pointer positions are of the **front** screen - what the
  monitor shows. Before, they were of the active screen: with a game's
  screen active behind the Workbench the picture went on showing the game.

## 1.10

1.10.1 carried the same program and only added the installer and drawer icons.

- `EXEC` can no longer wedge the harness: the command runs in a helper
  process with a time limit (`nhctl.py --timeout SECS`, default 120). When it
  runs out the command gets Ctrl-C and you get its output so far with
  `rc=TIMEOUT`; one that ignores Ctrl-C is left running and named in the reply,
  and the harness carries on serving.
- One harness per port: a second copy on a port that already has a live
  harness exits at once (a doubled line in `S:User-Startup` is harmless).
- `RELOAD` updates and restarts the binary the harness was started from, on
  its own port - before, it assumed `C:netharness` on 7800. `nhctl.py UPDATE
  <file>` stages the new build in the right place and reloads in one step.
- `nhctl.py VERSION` asks the harness its version, path and port. Older
  harnesses still work with the new `nhctl.py`.

## 1.9

- Injected keys carry every qualifier, not only Shift: `KEY` presses of Ctrl
  (0x63), Alt (0x64/0x65) and Amiga (0x66/0x67) now reach the following keys
  as combinations. So Amiga-key menu shortcuts (e.g. Right Amiga + E opens
  Workbench's Execute Command), Alt-key hotkeys and Ctrl-key commands can be
  tested: `KEY 0x67 1`, `PRESSKEY 0x12`, `KEY 0x67 0`. The host tool now takes key
  codes in decimal or `0x` hex.

## 1.8

- Client allowlist: only controllers listed in `ENV:NetHarness.allow` may
  connect. Entries are exact IPv4 addresses (`192.168.1.10`), prefixes ending
  in a dot (`192.168.1.`) or `*`, separated by spaces or newlines; loopback is
  always allowed. The file is re-read on every connect. Put it in `ENVARC:` too
  so it survives a reboot:
  `echo "192.168.1.10" >ENVARC:NetHarness.allow` + `copy ENVARC:NetHarness.allow ENV:`.
  With no file the harness still accepts anyone (so an upgrade can't lock you
  out) and logs a warning to `T:netharness.log` on each connect.
- Length-field hardening: a GETFILE/PUTFILE/EXEC length too big for the
  command buffer now drops the client instead of wrapping negative and walking
  the parser out of its buffer (stray bytes could run as commands).

## 1.7

- Bring-up retries forever instead of giving up after 60 s: 2 s apart for the
  first minute, then every 10 s (CTRL-C aborts the wait). The harness now
  self-connects whenever its network path appears late - a companion Pi still
  booting, WiFi rejoining, or the stack restarting - with no manual run needed
  at the machine.

## 1.6

- Send-stall guard: a controller that vanishes mid-transfer no longer freezes
  the harness in a blocking `send()` - every send waits for writability first
  (20 s cap), then the dead client is dropped.
- Idle-client reaper: a silent client is disconnected after 600 s, so a
  controller that died without closing can't hold the single client slot.

## 1.5

- Plays fair with the TCP/IP stack's own shutdown: the harness blocks in
  `WaitSelect` on socket **and** break signal, so a stack shutdown (Roadshow's
  `NetShutdown`) sees it release `bsdsocket.library` immediately instead of
  timing out against a blocked `accept()`/`recv()` and deferring the teardown.

## 1.4

| Command | |
|---|---|
| `RELOAD` | Apply a staged `C:netharness.new` and **restart the harness in place - no machine reboot** |

## 1.3

 — stop guessing pixels:

| Command | |
|---|---|
| `UITREE` | The front screen's windows and gadgets: id, kind, bounds, label, string contents |
| `UICLICK <text>` / `UICLICKID <id>` | Click a gadget **by identity**, not coordinates |
| `MENUS` / `MENUSEL <menu> <item>` | Enumerate the menu strip; pick an item **by name** |
| `POINTER` | Where the pointer actually is (it's a hardware sprite — invisible in screenshots) |
| `SHOTREGION x y w h` | Capture just a region — far cheaper than a full frame |
| `REGIONSUM x y w h` | 4-byte checksum: "has this redrawn yet?" |
| `WAITCHANGE x y w h` | Block until a region actually changes, instead of guessing a delay |
| `GETFILE` / `PUTFILE` | Binary-safe file transfer — deploy a build through the harness itself |
| `SCREENS` | List open screens, front to back |
| `netharness [port]` | Listen port is an argument, so a new build can be tested beside the running one |

`UITREE` + `UICLICK` are the headline: drive the GUI by *what things are*.

```
$ nhctl.py UITREE
W 0 0 11 332 199 "Time Preferences"
G 16 STRING 58 29 44 8 "" "2026"
G 15 GADGET 128 146 192 10 "Hours" ""
```
