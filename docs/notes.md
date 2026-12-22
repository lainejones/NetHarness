# NetHarness: good to know

## Who may connect

There is no password: NetHarness runs whatever it is sent. Use it on a network you trust, and
list the machines that may connect in `ENV:NetHarness.allow`:

```
echo "192.168.1.10" >ENVARC:NetHarness.allow
copy ENVARC:NetHarness.allow ENV:
```

Entries are addresses (`192.168.1.10`), prefixes ending in a dot (`192.168.1.`) or `*`,
separated by spaces or newlines. The file is read again at every connection. Without it anyone
can connect, and each connection puts a warning in `T:netharness.log`.

One controller is served at a time. A silent one is dropped after 10 minutes.

## Is it up?

`nhctl.py STATUS` tells apart the three things a silent Amiga can be: nothing listening on the
port (booting, or the harness isn't started), connected but no reply (busy or frozen), and
unreachable. `WAITUP [secs]` waits for it to answer, after a `REBOOT` for example.

A ping doesn't tell you this: a network card with its own processor can go on answering pings
while AmigaOS sits at the insert-disk screen.

## Updating the harness

```
nhctl.py --host <amiga-ip> UPDATE netharness
```

This copies the new program next to the running one and restarts the harness, without a reboot.
If the copy fails, the old one goes on running. `RELOAD` alone applies a file you have put
there yourself as `<harness path>.new`.

To see which version is installed:

```
$ nhctl.py --host <amiga-ip> EXEC "version C:netharness full"
netharness 1.18 (18.10.2026)
```

A second copy started on the same port exits at once. To try a new build beside the running one,
give it another port: `netharness 7801`.

## Rebooting

`REBOOT` writes the disks out first. Not every machine comes back from a warm reset, so try it
once while you can reach the power switch.

## The network

- NetHarness waits for the TCP/IP stack for as long as it takes, and waits again if the stack
  goes away later.
- With a stack whose sockets live on another computer, such as a314bsd on a Raspberry Pi, connect
  to that computer's address.

## Missing disks

"Please insert volume" requesters are turned off for the commands it runs. They would otherwise
block it with nobody there to answer.

## Unpacking the .zip by hand

A `.zip` can't hold AmigaDOS protection bits, so `netharness` arrives without its `e` flag and the
Shell won't run it. The installer sets it. By hand:

```
Copy netharness C:
Protect C:netharness +e
```

The `.lha` keeps the flag.

## Claude Code and other MCP clients

`nhmcp.py` offers the Amiga to an AI assistant as tools, over MCP:

```
claude mcp add amiga -- python3 /path/to/nhmcp.py --host <amiga-ip>
```

## Building

```
cd amiga && make        # needs the bebbo amiga-gcc cross-compiler
```

The Amiga side is C with two small assembler files, and uses only standard
`bsdsocket.library` calls. It is built `-m68020`; change that to `-m68000` in `amiga/Makefile` for a
68000 machine. `make dist` makes the archives.
