# NetHarness commands

```
python nhctl.py [--host IP] [--port 7800] [--timeout SECS] [--pri N] COMMAND [args]
```

`nhctl.py` with no command prints its own list. Addresses are in hex.

`--batch` reads one command per line and sends them all over one connection, which is
much quicker than one call each:

```
python nhctl.py --host <amiga-ip> --batch < commands.txt
```

## Running commands and moving files

| Command | |
|---|---|
| `EXEC <command>` | Run an AmigaDOS command; returns its exit code and its output |
| `GETFILE <amiga> <local>` / `PUTFILE <local> <amiga>` | Copy a file, binary-safe |
| `STATUS`, `WAITUP [secs]` | Is the Amiga up; wait until it is ([more](notes.md#is-it-up)) |
| `PING`, `VERSION` | Liveness check; harness version, path and port |
| `UPDATE <file>`, `RELOAD` | Replace the harness and restart it ([more](notes.md#updating-the-harness)) |
| `REBOOT` | Flush the disks and cold-reboot |

- `--timeout SECS` is the limit for an `EXEC` (default 120). When it runs out the command
  gets Ctrl-C and you get its output so far, with `rc=TIMEOUT`.
- `--pri N` (-20..19) gives the command a task priority. A full-screen game that never
  waits shares the processor with everything at priority 0; `--pri 5` gets in ahead of it.
- Start anything that keeps running with `EXEC run >NIL: <program>`.

`EXEC` is usually easier than clicking. With ARexx it reaches inside programs too:

```
nhctl.py EXEC 'rx "address IBROWSE; ''GOTOURL https://aminet.net''"'
```

## Mouse and keyboard

| Command | |
|---|---|
| `CLICK x y [button]` | Move, press and release (0 left, 1 right, 2 middle) |
| `MOVETO x y`, `MOVE dx dy`, `HOME` | Move the pointer |
| `BUTTON b state` | Press (1) or release (0) a button |
| `POINTER` | Where the pointer is |
| `TYPE <text>` | Type text, with Shift handled |
| `PRESSKEY code`, `KEY code state` | Raw key codes, decimal or `0x` hex |
| `CLEARFIELD` | Empty a string gadget |
| `RESETINPUT` | Release any stuck buttons or qualifiers |

Input goes through `input.device`, the same path real hardware uses, and is acknowledged
after it was injected. `OK` means the Amiga did it.

`KEY` holds qualifiers down: Ctrl is 0x63, Alt 0x64/0x65, Amiga 0x66/0x67. Right Amiga + E
is `KEY 0x67 1`, `PRESSKEY 0x12`, `KEY 0x67 0`.

## Windows, gadgets and menus by name

| Command | |
|---|---|
| `SCREENS` | Open screens, front to back |
| `UITREE` | The front screen's windows and gadgets: id, kind, bounds, label, contents |
| `UICLICK <text>` / `UICLICKID <id>` | Click a gadget by its text or its id |
| `MENUS` / `MENUSEL <menu> <item>` | List the menus; pick an item by name |

```
$ nhctl.py UITREE
W 0 0 11 332 199 "Time Preferences"
G 16 STRING 58 29 44 8 "" "2026"
G 15 GADGET 128 146 192 10 "Hours" ""
```

Some programs draw their button texts themselves, so those buttons have no label here (the
Save, Use and Cancel buttons of the OS 3.2 Prefs, for example). Use `UICLICKID` for them.

## The screen

| Command | |
|---|---|
| `SCREENSHOT [file]` | The front screen as a PNG |
| `SHOTREGION x y w h [file]` | Only a part of it, much quicker |
| `REGIONSUM x y w h` | A checksum of a part: has it been redrawn? |
| `WAITCHANGE x y w h [secs]` | Wait until that part changes |

It reads planar screens of any depth with their real palette, the interleaved bitmaps AGA
Workbench screens use, and true-colour RTG screens. The mouse pointer is a hardware sprite and
is never in the picture: check a click by what it did.

## Looking inside the machine

| Command | |
|---|---|
| `TASKS` | Every task: priority, state, signals, stack, where its code is |
| `LIBS`, `DEVS`, `RESOURCES` | Name, version, open count, base address |
| `PEEK <addr> <len> [file]`, `POKE <addr> <hexbytes>` | Read and write memory |
| `DISASM <addr> [count] [--a6 <library>]` | Disassemble, with library calls named |
| `WHERE <addr>` | Which program's code an address is in |

`PEEK` reads only RAM and the Kickstart ROM and `POKE` writes only RAM, because touching
other addresses can hang the machine. `DISASM` needs `pip install capstone` on the PC, and
takes the names from your NDK's `.fd` files (set `NH_FD_DIR` if it doesn't find them).

## Catching crashes

| Command | |
|---|---|
| `CRASH ON` | Watch every task that has no trap handler of its own |
| `CRASH` | The last four crashes: what, where, registers, stack, disassembly |
| `CRASH PASS` | Record crashes, but let the OS handle them as usual |
| `CRASH OFF`, `CRASH CLEAR` | Stop watching; empty the record |

With `CRASH ON`, a program that crashes is recorded and put to sleep, and the machine carries
on. Crashes that can't be stopped that way (bus-error frames, a 68000's bus and address errors,
supervisor mode) are recorded and passed on to the OS.

## Finding memory leaks

`LEAK START <program>`, run the program, then `LEAK`. What is left once the program has ended
is what it leaked, and where in the program it was allocated:

```
the program has ended, so everything below was LEAKED (5 blocks, 3151 bytes known):
  #20   AllocMem      100 bytes at 0x08210dd8  from leaktest seg 0 +0x144
  #23   AllocVec     2000 bytes at 0x0821795c  from leaktest seg 0 +0x162
  #31   AllocVec       52 bytes at 0x0820d7e4  from ROM 0xf96848  <- called from leaktest seg 0 +0x1c8
```

The last line is a file that was never closed. `LEAK STOP` stops recording and keeps the
report; `LEAK OFF` also gives exec its own functions back. It follows `AllocMem` and `AllocVec`,
not memory pools.

`crashtest` and `leaktest` in `amiga/` crash and leak on purpose, to try these.

## The custom chips

| Command | |
|---|---|
| `CHIP` | Chipset, DMA channels, interrupts, beam line, front screen's mode |
| `COPPER [SHF]` | The copper lists on screen, decoded |
| `SPRITES` | The eight hardware sprites and who has them |
| `PALETTE` | The front screen's colours |

Most of these registers can only be written, so the values come from graphics.library's own
records. Paula's period, volume and sample pointers can't be read back.
