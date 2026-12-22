# NetHarness

Remote-control a real Amiga over TCP/IP: run commands, see the screen, click and type, and
reboot it, from another computer.

```
$ nhctl.py --host 192.168.1.32 EXEC version
rc=0
Kickstart 47.115, Workbench 47.5

$ nhctl.py --host 192.168.1.32 SCREENSHOT desktop.png
OK desktop.png 1024x768x24
```

It was made for testing Amiga software from a script, without sitting at the machine.

![The remote-control window showing a Workbench screen](docs/nhgui.png)

## What it does

- **Runs AmigaDOS commands** and gives you their output and exit code.
- **Shows the screen**: native and RTG screens, whole or in part, as a PNG.
- **Mouse and keyboard**, through the same path as real hardware.
- **Finds gadgets and menus by name**, so a script doesn't have to guess coordinates.
- **Copies files** both ways, and updates itself without a reboot.
- **Looks inside**: tasks, libraries, memory, copper lists and sprites.
- **Catches crashes and memory leaks**, and says where in the program they happened.
- **A window on the PC** for doing it all by hand.

## What you need

- **The Amiga:** a 68020 or better, AmigaOS 3.0 or newer, and a TCP/IP stack with
  `bsdsocket.library` ([PrismNet](https://github.com/lainejones/PrismNet), Roadshow, AmiTCP, Miami...).
- **The other computer:** Python 3. Screenshots and the window also need Pillow
  (`pip install pillow`).

## Installing

1. Get the `.lha` from the
   [latest release](https://github.com/lainejones/NetHarness/releases/latest), unpack it on
   the Amiga and double-click `Install`.
2. Add this to the end of `S:User-Startup`, after your TCP/IP stack starts:

   ```
   Run >NIL: C:netharness
   ```

3. Say which computers may connect. **There is no password: without this file, anyone on your
   network can run commands on the Amiga.**

   ```
   echo "192.168.1.10" >ENVARC:NetHarness.allow
   copy ENVARC:NetHarness.allow ENV:
   ```

4. Reboot, or type the `Run` line in a Shell. NetHarness listens on TCP port 7800.
5. On the other computer, unpack `NetHarness-<version>-PC.zip` and try it:

   ```
   python nhctl.py --host <amiga-ip> PING
   python nhgui.py <amiga-ip>
   ```

## More

- [Commands](docs/commands.md): everything `nhctl.py` can do
- [The window](docs/window.md): `nhgui.py`
- [Good to know](docs/notes.md): access, updating, rebooting, MCP, building
- [What changed](CHANGELOG.md) in each version

## Licence

MIT, see [LICENSE](LICENSE).
