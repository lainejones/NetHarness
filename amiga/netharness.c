/* netharness.c - TCP test-automation harness (Amiga side)
 *
 * Port of A314Harness's amiga/a314harness.c from the A314 packet link to
 * plain TCP over the resident bsdsocket.library (Roadshow on the A4000).
 * Unlike the A314 version there is no Pi middleman: this program LISTENS on
 * a TCP port and the controlling host connects directly.
 *
 *  - injects synthetic keyboard/mouse input via input.device (IND_WRITEEVENT)
 *  - captures the active screen's bitmap and streams it back on request
 *  - NEW vs the A314 harness: CMD_EXEC runs an AmigaDOS command line via
 *    SystemTags() and returns its output (kills the whole "drive the
 *    Execute-Command requester by synthetic clicks" dance; ARexx scripting
 *    rides on it via `rx "..."`), and CMD_PING answers with an ack for
 *    cheap liveness checks.
 *
 * Wire protocol - big-endian multi-byte fields, byte stream with reassembly
 * (TCP preserves bytes, not message boundaries - same rule as A314):
 *
 *   host -> Amiga:
 *     CMD_MOUSE_MOVE   = 1   payload: dx2 dy2         (signed 16-bit delta)
 *     CMD_MOUSE_BUTTON = 2   payload: button1 state1  (0=L 1=R 2=M; 0=up 1=down)
 *     CMD_KEY          = 3   payload: keycode1 state1 (raw Amiga keycode)
 *     CMD_HOME_MOUSE   = 4   payload: none            (slam pointer to top-left)
 *     CMD_SCREENSHOT   = 5   payload: none
 *     CMD_REBOOT       = 6   payload: none            (ColdReboot(), never returns)
 *     CMD_RESET_INPUT  = 7   payload: none            (release held buttons/quals)
 *     CMD_EXEC         = 8   payload: len2 cmdline[len]  (AmigaDOS command)
 *     CMD_PING         = 9   payload: none
 *   v1.3 additions (see "semantic layer" below):
 *     CMD_POINTER      = 10  payload: none            (where IS the pointer?)
 *     CMD_UITREE       = 11  payload: none            (windows+gadgets, text)
 *     CMD_MENUS        = 12  payload: none            (menu strip, text)
 *     CMD_SCREENS      = 13  payload: none            (open screens, text)
 *     CMD_REGION_SUM   = 14  payload: x2 y2 w2 h2     (checksum a region)
 *     CMD_SHOT_REGION  = 15  payload: x2 y2 w2 h2     (partial screenshot)
 *     CMD_GETFILE      = 16  payload: len2 path[len]
 *     CMD_PUTFILE      = 17  payload: plen2 path[plen] dlen4 data[dlen]
 *   v1.10 additions:
 *     CMD_EXEC_T       = 19  payload: secs2 len2 cmdline[len]  (EXEC with a
 *       time limit, 0 = none; on timeout the command gets Ctrl-C, and the
 *       reply's rc is -2 with a note after its output)
 *     CMD_HELLO        = 20  payload: none  -> RESP_TEXT "netharness <ver> <port> <path>"
 *   v1.11 addition:
 *     CMD_PEEK         = 22  payload: addr4 len2 -> RESP_FILE (status, data)  (1.14:
 *                             RAM exec knows about, chip RAM from 0, Kickstart ROM)
 *     CMD_POKE         = 23  payload: addr4 len2 data[len] -> RESP_TEXT "OK n" (RAM only)
 *     CMD_TASKS        = 24  payload: none -> RESP_TEXT, T/S records (tasks + segments)
 *     CMD_LIBS         = 25  payload: kind1 (0 libs 1 devices 2 resources) -> RESP_TEXT
 *     CMD_CRASH        = 26  payload: op1 (0 report, 1 on + suspend, 2 off, 3 clear,
 *                             4 on + pass on to the OS) -> RESP_TEXT (1.15)
 *     CMD_LEAK         = 27  payload: op1 len1 name[len] (0 report, 1 start tracking
 *                             programs called <name>, 2 stop, 3 off) -> RESP_TEXT (1.16)
 *     CMD_GFX          = 28  payload: op1 (0 graphics state, 1 front screen palette)
 *                             -> RESP_TEXT (1.17)
 *     CMD_EXEC_P       = 21  payload: pri1 secs2 len2 cmdline[len]  (EXEC_T with
 *       a task priority for the command, -20..19: a full-screen game that
 *       never waits shares the processor with priority 0 and a screen grab
 *       started at 0 took minutes; started at 5 it is done at once)
 *       (an older harness drops the unknown byte, so a client can send HELLO
 *       then PING and tell from the replies whether EXEC_T is understood)
 *     CMD_RELOAD       = 18  payload: none  (apply a staged
 *       C:netharness.new and restart IN PLACE - no machine reboot;
 *       ColdReboot() greyscreens some machines. Replies ACK+1 on
 *       handoff, ACK+0 if the update could not be applied.)
 *
 *   Amiga -> host:
 *     RESP_SCREENSHOT_HDR = 0x81  payload: width2 height2 depth1 bpr2, then
 *       raw bitplane bytes (bpr*height per plane, depth planes back to back).
 *     RESP_ACK            = 0x82  1 byte; after each injected input command
 *       and for CMD_PING.
 *     RESP_EXEC           = 0x83  payload: rc4 outlen4, then outlen bytes of
 *       the command's captured output.
 *     RESP_POINTER        = 0x84  payload: x2 y2 scrw2 scrh2 (screen-relative)
 *     RESP_TEXT           = 0x85  payload: len4 text[len]   (UITREE/MENUS/SCREENS)
 *     RESP_FILE           = 0x86  payload: status4 len4 data[len] (status 0 = ok)
 *     RESP_SUM            = 0x87  payload: sum4
 *
 * WHY THE SEMANTIC LAYER (v1.3): driving a GUI by pixel coordinates is the
 * single biggest source of wasted time with this harness — the pointer is an
 * invisible hardware sprite, and MOVETO's one-shot relative jump gets mangled
 * by Intuition's mouse acceleration, so clicks silently land on the wrong row
 * or a few pixels off a gadget and you cannot see why.  CMD_POINTER makes
 * positioning CLOSED-LOOP (move, read back where you actually are, correct),
 * and CMD_UITREE/CMD_MENUS let the controller address things by WHAT THEY ARE
 * ("the Insert button") instead of guessing where they are.  (Same idea as
 * thomas-luebker/amimcp's amiga_ui_tree / amiga_ui_click.)
 *
 * The Amiga side is single-threaded, so responses never interleave.
 *
 * Build (WSL/bebbo): make      -> netharness (see Makefile)
 * Run on the Amiga:  run >NIL: netharness    (add to S:User-Startup)
 */

#include <exec/types.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/input.h>
#include <devices/inputevent.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/gfx.h>
#include <graphics/gfxbase.h>
#include <graphics/sprite.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <dos/dosextens.h>
#include <exec/execbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/cybergraphics.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdio.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <proto/bsdsocket.h>

#define LISTEN_PORT 7800            /* default; override with an argv port */

/* Standard AmigaDOS version cookie, so `version C:netharness` reports the
 * build instead of "Could not find version information" — with the harness
 * deployed on several machines, "which build is on this one?" needs to be a
 * one-liner rather than a guess from the file size. Date is DD.MM.YYYY.
 * BUMP NH_VERSION whenever the wire protocol or commands change. */
#define NH_VERSION "1.18"
#define NH_VERDATE "18.10.2026"
static const char verstag[] __attribute__((used)) =
    "$VER: netharness " NH_VERSION " (" NH_VERDATE ")";

#define CMD_MOUSE_MOVE    1
#define CMD_MOUSE_BUTTON  2
#define CMD_KEY           3
#define CMD_HOME_MOUSE    4
#define CMD_SCREENSHOT    5
#define CMD_REBOOT        6
#define CMD_RESET_INPUT   7
#define CMD_EXEC          8
#define CMD_PING          9
#define CMD_POINTER      10
#define CMD_UITREE       11
#define CMD_MENUS        12
#define CMD_SCREENS      13
#define CMD_REGION_SUM   14
#define CMD_SHOT_REGION  15
#define CMD_GETFILE      16
#define CMD_PUTFILE      17
#define CMD_RELOAD       18
#define CMD_EXEC_T       19
#define CMD_EXEC_P       21
#define CMD_HELLO        20
#define CMD_PEEK         22
#define CMD_POKE         23
#define CMD_TASKS        24
#define CMD_LIBS         25
#define CMD_CRASH        26
#define CMD_LEAK         27
#define CMD_GFX          28

#define RESP_SCREENSHOT_HDR 0x81
#define RESP_ACK            0x82
#define RESP_EXEC           0x83
#define RESP_POINTER        0x84
#define RESP_TEXT           0x85
#define RESP_FILE           0x86
#define RESP_SUM            0x87

/* Where the installed harness lives; RELOAD applies <BINARY_PATH>.new here,
 * matching what C:nhboot does at boot. */
#define BINARY_PATH    "C:netharness"

#define EXEC_CMD_MAX   512          /* max AmigaDOS command line we accept */
#define EXEC_OUT_FMT   "T:netharness.out.%lu"   /* one file per job */
#define EXEC_DEFAULT_SECS 600       /* plain CMD_EXEC: 10 minutes, then Ctrl-C */
#define EXEC_GRACE_SECS   5         /* after Ctrl-C, how long to wait for it to end */

struct IntuitionBase *IntuitionBase = NULL;
struct GfxBase       *GfxBase       = NULL;
struct Library       *SocketBase    = NULL;
struct Library       *CyberGfxBase  = NULL;   /* opened lazily on RTG capture */

/* Diagnostics go to a file — the harness is normally launched `run >NIL:`,
 * so printf is invisible.  `type T:netharness.log` on the Amiga to read. */
#define NH_LOG_FILE "T:netharness.log"
static void nh_log(const char *msg, LONG num)
{
    BPTR fh = Open((STRPTR)NH_LOG_FILE, MODE_READWRITE);
    if (!fh) return;
    Seek(fh, 0, OFFSET_END);
    FPrintf(fh, (STRPTR)"%s %ld\n", (LONG)msg, num);
    Close(fh);
}

static struct MsgPort  *inputmp;
static struct IOStdReq *inputio;

/* ---- client allowlist ---------------------------------------------------
 * EXEC/PUTFILE/RELOAD/REBOOT give full control of the machine, so only the
 * controllers listed in ENV:NetHarness.allow may connect.  Entries are
 * separated by spaces, commas or newlines: an exact IPv4 address
 * ("192.168.1.10"), a prefix ending in a dot ("192.168.1."), or "*" for
 * anyone.  Loopback is always allowed.  The file is re-read on every connect,
 * so it can be edited live (copy it to ENVARC: to survive a reboot).
 * No file = the pre-1.8 behaviour (anyone), logged as a warning on each
 * connect, so upgrading a machine can never lock its controller out. */
#define ALLOW_VAR  "NetHarness.allow"
#define ALLOW_MAX  512

static BOOL peer_allowed(const UBYTE *ip)
{
    static char list[ALLOW_MAX];
    char dotted[16];
    LONG n;
    char *p;

    if (ip[0] == 127) return TRUE;
    /* %lu + unsigned long casts: this libc's %u reads a 16-bit value, which turned
       172.30.152.173 into "0.172.0.30" and matched no allowlist entry */
    sprintf(dotted, "%lu.%lu.%lu.%lu", (unsigned long)ip[0], (unsigned long)ip[1], (unsigned long)ip[2], (unsigned long)ip[3]);

    n = GetVar((STRPTR)ALLOW_VAR, (STRPTR)list, sizeof(list),
               GVF_GLOBAL_ONLY | GVF_BINARY_VAR);
    if (n < 0) {
        nh_log("WARNING: no ENV:" ALLOW_VAR " - any host may connect", 0);
        return TRUE;
    }
    list[n < (LONG)sizeof(list) ? n : (LONG)sizeof(list) - 1] = 0;

    for (p = list; *p; ) {
        char *tok;
        LONG len;
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\n' || *p == '\r') p++;
        tok = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != '\n' && *p != '\r') p++;
        len = (LONG)(p - tok);
        if (len == 0) continue;
        if (len == 1 && tok[0] == '*') return TRUE;
        if (tok[len - 1] == '.') {
            if (strncmp(dotted, tok, len) == 0) return TRUE;       /* prefix */
        } else if ((LONG)strlen(dotted) == len && strncmp(dotted, tok, len) == 0) {
            return TRUE;                                            /* exact */
        }
    }
    return FALSE;
}

static UWORD g_port   = LISTEN_PORT;   /* overridable: `netharness 7801` */
static LONG g_client = -1;          /* accepted client socket, -1 = none */
static LONG g_listen = -1;          /* listening socket (RELOAD frees it) */
static WORD g_shutdown = 0;         /* stack is going away: close up and exit */
static WORD g_stack_lost = 0;       /* 1.13: the stack under us died - start over */
static WORD g_client_dead = 0;      /* 1.19: a send to the client failed - drop it now */

/* 1.13: errors that mean the TCP/IP stack itself is gone (its core task
 * exited, or it was stopped without telling its clients), not a bad client.
 * Before 1.13 a failing WaitSelect() was retried at once, forever, at
 * priority 20: the machine kept moving its mouse but the harness was deaf
 * until a reboot (seen on the CD32 when PrismNet's core crashed). */
#define NH_ENETDOWN 50
#define NH_ENETUNREACH 51
#define NH_EBADF 9
#define NH_ENOTSOCK 38

static BOOL stack_gone(LONG err)
{
    return err == NH_ENETDOWN || err == NH_EBADF || err == NH_ENOTSOCK;
}

/* Note: the bsdsocket protos spell the select timeout "struct __timeval", but
 * this NDK maps that straight onto the Amiga "struct timeval" from
 * devices/timer.h (already included above) - do NOT redeclare it. */

/* ---- TCP helpers ------------------------------------------------------- */

/* Wait until `sock` is readable, a break arrives, or ~1s passes.
 * Returns 1 = readable, 0 = nothing yet (caller should loop), -1 = shut down.
 *
 * WHY THIS EXISTS: Roadshow's NetShutdown signals every bsdsocket user with
 * CTRL-C and then WAITS for them to close the library before tearing the stack
 * down. Parked in a blocking accept()/recv() we never noticed the signal, so
 * NetShutdown gave up with "timeout; network may shut down later" and DEFERRED
 * its teardown - which then fired asynchronously and took the machine down with
 * it (reset, and the SCSI bus left wedged so the GVP found no boot drive).
 * That is the Roadie "Go Offline" crash. WaitSelect() blocks on the socket AND
 * the signal, so a shutdown request is now noticed immediately. The 1s timeout
 * is belt-and-braces: even if a stack ignores the signal mask we still return
 * and re-check. */
static WORD wait_readable(LONG sock)
{
    struct timeval tv;
    ULONG readfds, sigs;
    LONG  rc;

    if (sock < 0) return -1;
    if (sock > 31) return 1;        /* outside a one-word fd_set: just try it */

    readfds     = 1UL << sock;      /* fd_set bit n = fd n, LSB first */
    sigs        = SIGBREAKF_CTRL_C;
    tv.tv_secs  = 1;
    tv.tv_micro = 0;

    rc = WaitSelect(sock + 1, &readfds, NULL, NULL, &tv, &sigs);

    if (sigs & SIGBREAKF_CTRL_C) return -1;
    if (rc < 0) {
        /* EINTR or a transient error - only bail out if a break really is set */
        if (CheckSignal(SIGBREAKF_CTRL_C)) return -1;
        if (stack_gone(Errno())) { g_stack_lost = 1; return -2; }
        Delay(10);                  /* never spin at our priority */
        return 0;
    }
    if (rc == 0) return 0;          /* timed out */
    return 1;
}

/* send() until all bytes are out (TCP can take partial writes). */
/* Wait until `sock` is writable or ~`secs` pass. Returns 1 = writable,
 * 0 = timed out / shutdown. Companion to wait_readable(): a client that
 * vanished mid-transfer (WiFi drop, killed controller) leaves its socket
 * unwritable forever, and a blocking send() then wedges the ENTIRE harness -
 * hit twice on 2026-08-23 (screenshot into a dead session froze remote
 * control until the connection finally RSTed). */
static WORD wait_writable_s(LONG sock, LONG secs)
{
    struct timeval tv;
    ULONG writefds, sigs;
    LONG  rc, waited = 0;

    if (sock < 0 || sock > 31) return 1;
    while (waited < secs) {
        writefds    = 1UL << sock;
        sigs        = SIGBREAKF_CTRL_C;
        tv.tv_secs  = 1;
        tv.tv_micro = 0;
        rc = WaitSelect(sock + 1, NULL, &writefds, NULL, &tv, &sigs);
        if (sigs & SIGBREAKF_CTRL_C) { g_shutdown = 1; return 0; }
        if (rc > 0) return 1;
        if (rc < 0) { if (CheckSignal(SIGBREAKF_CTRL_C)) { g_shutdown = 1; return 0; } }
        waited++;
    }
    return 0;
}

/* 1.19: is a new connection waiting on the listening socket? No wait. */
static BOOL listen_pending(void)
{
    struct timeval tv;
    ULONG readfds;

    if (g_listen < 0 || g_listen > 31) return FALSE;
    readfds     = 1UL << g_listen;
    tv.tv_secs  = 0;
    tv.tv_micro = 0;
    return WaitSelect(g_listen + 1, &readfds, NULL, NULL, &tv, NULL) > 0;
}

#define SEND_STALL_SECS 20   /* unwritable this long = client is gone */
#define CLIENT_YIELD_SECS 5  /* a client silent this long gives way to a new one */
#define CLIENT_IDLE_SECS 600 /* silent client dropped after this long */

static BOOL send_all(const UBYTE *buf, LONG len)
{
    while (len > 0) {
        LONG n;
        if (!wait_writable_s(g_client, SEND_STALL_SECS)) { g_client_dead = 1; return FALSE; }
        n = send(g_client, (APTR)buf, len, 0);
        if (n <= 0) { g_client_dead = 1; return FALSE; }
        buf += n;
        len -= n;
    }
    return TRUE;
}

static void send_ack(void)
{
    UBYTE a = RESP_ACK;
    send_all(&a, 1);
}

/* ---- input.device injection (verbatim from A314Harness) ------------ */

static BOOL input_open(void)
{
    inputmp = CreateMsgPort();
    if (!inputmp) return FALSE;

    inputio = (struct IOStdReq *)CreateIORequest(inputmp, sizeof(struct IOStdReq));
    if (!inputio) { DeleteMsgPort(inputmp); return FALSE; }

    if (OpenDevice((STRPTR)"input.device", 0, (struct IORequest *)inputio, 0) != 0) {
        DeleteIORequest((struct IORequest *)inputio);
        DeleteMsgPort(inputmp);
        return FALSE;
    }
    return TRUE;
}

static void input_close(void)
{
    CloseDevice((struct IORequest *)inputio);
    DeleteIORequest((struct IORequest *)inputio);
    DeleteMsgPort(inputmp);
}

static void inject_event(struct InputEvent *ie)
{
    inputio->io_Command = IND_WRITEEVENT;
    inputio->io_Data    = (APTR)ie;
    inputio->io_Length  = sizeof(struct InputEvent);
    DoIO((struct IORequest *)inputio);
}

/* Held-button bitmask (bit0=left, bit1=right): every RAWMOUSE event carries
 * the correct ie_Qualifier (pattern proven against remote-mouse.c/hid.c). */
static UBYTE g_mouse_buttons = 0;

static UWORD mouse_qualifier(void)
{
    UWORD q = IEQUALIFIER_RELATIVEMOUSE;
    if (g_mouse_buttons & 1) q |= IEQUALIFIER_LEFTBUTTON;
    if (g_mouse_buttons & 2) q |= IEQUALIFIER_RBUTTON;
    return q;
}

static void do_mouse_move(WORD dx, WORD dy)
{
    struct InputEvent ie;
    memset(&ie, 0, sizeof(ie));
    ie.ie_Class     = IECLASS_RAWMOUSE;
    ie.ie_Code      = IECODE_NOBUTTON;
    ie.ie_Qualifier = mouse_qualifier();
    ie.ie_X         = dx;
    ie.ie_Y         = dy;
    inject_event(&ie);
}

static void do_mouse_button(UBYTE button, UBYTE down)
{
    struct InputEvent ie;
    UWORD code;
    memset(&ie, 0, sizeof(ie));
    switch (button) {
        case 1:  code = IECODE_RBUTTON; g_mouse_buttons = down ? (g_mouse_buttons | 2) : (g_mouse_buttons & ~2); break;
        case 2:  code = IECODE_MBUTTON; break; /* no dedicated qualifier bit for middle */
        default: code = IECODE_LBUTTON; g_mouse_buttons = down ? (g_mouse_buttons | 1) : (g_mouse_buttons & ~1); break;
    }
    if (!down) code |= IECODE_UP_PREFIX;
    ie.ie_Class     = IECLASS_RAWMOUSE;
    ie.ie_Code      = code;
    ie.ie_Qualifier = mouse_qualifier();
    inject_event(&ie);
}

#define RAWKEY_LSHIFT 0x60
#define RAWKEY_RSHIFT 0x61

/* keymap.library reads ie_Qualifier off EACH event - every RAWKEY event must
 * carry the shift state itself (see A314Harness lesson #1). */
static UWORD g_key_qualifier = 0;

static void do_key(UBYTE keycode, UBYTE down)
{
    struct InputEvent ie;
    memset(&ie, 0, sizeof(ie));

    {   /* every qualifier key, not only Shift: Alt+key, Ctrl+key and Amiga+key reach the
         * program as combinations (hotkeys, menu shortcuts) */
        UWORD q = 0;
        switch (keycode) {
        case RAWKEY_LSHIFT: q = IEQUALIFIER_LSHIFT; break;
        case RAWKEY_RSHIFT: q = IEQUALIFIER_RSHIFT; break;
        case 0x63: q = IEQUALIFIER_CONTROL; break;
        case 0x64: q = IEQUALIFIER_LALT; break;
        case 0x65: q = IEQUALIFIER_RALT; break;
        case 0x66: q = IEQUALIFIER_LCOMMAND; break;
        case 0x67: q = IEQUALIFIER_RCOMMAND; break;
        }
        if (q) g_key_qualifier = down ? (g_key_qualifier | q) : (g_key_qualifier & ~q);
    }

    ie.ie_Class     = IECLASS_RAWKEY;
    ie.ie_Code      = down ? keycode : (UWORD)(keycode | IECODE_UP_PREFIX);
    ie.ie_Qualifier = g_key_qualifier;
    inject_event(&ie);
}

static void do_home_mouse(void)
{
    /* No "set absolute" event exists, so we walk the pointer into the top-left
     * corner and let Intuition clamp it there.
     *
     * NOT one big -16384 delta (what v1.2 did): with mouse ACCELERATION
     * enabled, Intuition scales the delta, and a value that large overflows
     * the signed 16-bit maths — the pointer wraps and slams into the BOTTOM
     * RIGHT corner instead, after which every MOVETO is wrong and nothing
     * looks broken (found the hard way 2026-08 by toggling Acceleration on
     * during a UI test).  Many modest deltas can't overflow however they are
     * scaled, so this is correct with acceleration on or off. */
    UWORD i;
    for (i = 0; i < 40; i++)
        do_mouse_move(-1000, -1000);
}

static void do_reset_input(void)
{
    if (g_mouse_buttons & 1) do_mouse_button(0, 0);  /* left  up */
    if (g_mouse_buttons & 2) do_mouse_button(1, 0);  /* right up */
    if (g_key_qualifier & IEQUALIFIER_LSHIFT) do_key(RAWKEY_LSHIFT, 0);
    if (g_key_qualifier & IEQUALIFIER_RSHIFT) do_key(RAWKEY_RSHIFT, 0);
    g_mouse_buttons = 0;
    g_key_qualifier = 0;
}

/* ---- screenshot --------------------------------------------------------- */

/* v1.2: universal chunky capture via ReadPixelArray8 + the screen's real
 * palette.  The old raw-bitplane path broke on RTG (zz9000/P96) screens:
 * their BitMap is a chunky fake whose Planes[] aren't 8 valid bitplanes, so
 * streaming bpr*height*depth "planar" bytes shipped garbage (24MB of it on a
 * 1024x768x8 Workbench).  ReadPixelArray8 works on planar AGA AND P96 chunky
 * alike, so this is now the only path.
 *
 * Chunky wire format (host detects via depth byte = 0xFF):
 *   hdr:  0x81 width2 height2 0xFF stride2      (stride = width padded to 16)
 *   then: ncolors2, ncolors*3 palette bytes (8-bit R,G,B per pen)
 *   then: stride*height chunky pen bytes
 * Screens deeper than 8 bpp send hdr depth byte 0xFE and nothing else. */
#define SHOT_BAND_H 32

/* x0/y0/width/height select a REGION of the front screen; the full-screen
 * CMD_SCREENSHOT passes the whole thing.  Grabbing just a status line instead
 * of a 3 MB frame is what makes polling for a redraw affordable. */
static void do_screenshot_region(WORD x0, WORD y0, WORD rw, WORD rh)
{
    struct Screen   *scr;
    struct RastPort *rp;
    struct RastPort  trp;
    struct BitMap   *tmpbm = NULL;
    UBYTE  *chunky = NULL;
    static ULONG pal32[256 * 3];      /* static: keep main()'s stack small */
    static UBYTE pal[2 + 256 * 3];
    UWORD  width, height, stride, ncol;
    ULONG  depth;
    UWORD  y, i;
    UBYTE  hdr[8];

    /* the FRONT screen - what the monitor shows.  Up to 1.10 this was the
     * active screen: with a game's screen active behind the Workbench (left
     * Amiga + N) the picture went on showing the game. */
    hdr[0] = RESP_SCREENSHOT_HDR;
    scr = IntuitionBase->FirstScreen;
    if (scr) {
        /* clamp the requested region to the screen */
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (rw <= 0 || rw > scr->Width  - x0) rw = (WORD)(scr->Width  - x0);
        if (rh <= 0 || rh > scr->Height - y0) rh = (WORD)(scr->Height - y0);
    }
    if (!scr || rw <= 0 || rh <= 0) {
        /* 1.18: always answer. No screen yet (early in the boot) or nothing of
         * the region on it: "can't capture" (0xFE, which every client knows)
         * with a 0 x 0 size, instead of leaving the client waiting. */
        memset(hdr + 1, 0, sizeof(hdr) - 1);
        hdr[5] = 0xFE;
        send_all(hdr, sizeof(hdr));
        return;
    }

    rp = &scr->RastPort;

    width  = (UWORD)rw;
    height = (UWORD)rh;
    depth  = GetBitMapAttr(rp->BitMap, BMA_DEPTH);
    stride = (UWORD)((width + 15) & ~15);   /* ReadPixelArray8 row padding */

    hdr[0] = RESP_SCREENSHOT_HDR;
    hdr[1] = (UBYTE)(width  >> 8); hdr[2] = (UBYTE)width;
    hdr[3] = (UBYTE)(height >> 8); hdr[4] = (UBYTE)height;

    if (depth > 8) {
        /* True-colour RTG screen (Picasso96/zz9000 Workbench on this A4000):
         * grab via cybergraphics.library ReadPixelArray in RECTFMT_RGB.
         * Wire: depth byte 0xFD, then width*height*3 raw RGB bytes, no
         * palette and no row padding. */
        UBYTE *rgb;
        UWORD  y;
        if (!CyberGfxBase)
            CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library", 40);
        if (!CyberGfxBase) {
            hdr[5] = 0xFE; hdr[6] = 0; hdr[7] = 0;   /* unsupported */
            send_all(hdr, sizeof(hdr));
            return;
        }
        hdr[5] = 0xFD; hdr[6] = 0; hdr[7] = 0;
        rgb = AllocVec((ULONG)width * 3 * SHOT_BAND_H, MEMF_PUBLIC);
        if (!rgb) {
            hdr[5] = 0xFE;
            send_all(hdr, sizeof(hdr));
            return;
        }
        if (send_all(hdr, sizeof(hdr))) {
            for (y = 0; y < height; y += SHOT_BAND_H) {
                UWORD bh = (UWORD)((height - y > SHOT_BAND_H) ? SHOT_BAND_H : height - y);
                ReadPixelArray(rgb, 0, 0, (UWORD)(width * 3),
                               rp, x0, y0 + y, width, bh, RECTFMT_RGB);
                if (!send_all(rgb, (ULONG)width * 3 * bh)) break;
            }
        }
        FreeVec(rgb);
        return;
    }

    hdr[5] = 0xFF;
    hdr[6] = (UBYTE)(stride >> 8); hdr[7] = (UBYTE)stride;

    chunky = AllocVec((ULONG)stride * SHOT_BAND_H, MEMF_PUBLIC);
    tmpbm  = AllocBitMap(stride, SHOT_BAND_H, depth, 0, rp->BitMap);
    if (!chunky || !tmpbm) {               /* 1.18: answer, don't leave the client waiting */
        hdr[5] = 0xFE; hdr[6] = 0; hdr[7] = 0;
        send_all(hdr, sizeof(hdr));
        goto out;
    }
    trp = *rp;
    trp.Layer  = NULL;
    trp.BitMap = tmpbm;

    ncol = (UWORD)(1UL << depth);
    GetRGB32(scr->ViewPort.ColorMap, 0, ncol, pal32);
    pal[0] = (UBYTE)(ncol >> 8); pal[1] = (UBYTE)ncol;
    for (i = 0; i < ncol; i++) {
        pal[2 + i * 3 + 0] = (UBYTE)(pal32[i * 3 + 0] >> 24);
        pal[2 + i * 3 + 1] = (UBYTE)(pal32[i * 3 + 1] >> 24);
        pal[2 + i * 3 + 2] = (UBYTE)(pal32[i * 3 + 2] >> 24);
    }

    if (!send_all(hdr, sizeof(hdr))) goto out;
    if (!send_all(pal, 2 + (ULONG)ncol * 3)) goto out;

    for (y = 0; y < height; y += SHOT_BAND_H) {
        UWORD bh = (UWORD)((height - y > SHOT_BAND_H) ? SHOT_BAND_H : height - y);
        ReadPixelArray8(rp, x0, y0 + y, x0 + width - 1, y0 + y + bh - 1, chunky, &trp);
        if (!send_all(chunky, (ULONG)stride * bh)) break;
    }

out:
    if (tmpbm)  FreeBitMap(tmpbm);
    if (chunky) FreeVec(chunky);
}

/* ---- EXEC ---------------------------------------------------------------- */

/* v1.10: the command runs in a worker process and we wait for it with a time
 * limit.  Before, do_exec() called SystemTags() itself, so a command that
 * hung (a socket wait, a lost requester, a deadlocked test) wedged the whole
 * harness: no PING, no BREAK, and on a machine without an A314 the only way
 * back was a human at the keyboard (three times on 2026-09-30).
 *
 * On timeout the command's shell process gets Ctrl-C (it is found by the name
 * we give it, NP_Name "nh_exec <n>"), and after EXEC_GRACE_SECS we answer
 * either way: rc -2 and a note after whatever output it wrote.  A command that
 * ignores Ctrl-C is ABANDONED: the worker frees its own job when it finally
 * ends, and its output file (one per job) stays behind in T:. */
struct ExecJob {
    struct Task  *parent;
    LONG          sig;
    volatile LONG rc;
    volatile UBYTE done, abandoned;
    BYTE          pri;
    char          cmd[EXEC_CMD_MAX + 1];
    char          out[32];
    char          name[24];
};

static ULONG g_jobno = 0;

static void exec_worker(void)
{
    struct ExecJob *j = (struct ExecJob *)FindTask(NULL)->tc_UserData;
    BPTR in, out;
    LONG rc = -1;

    in  = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)j->out, MODE_NEWFILE);
    if (out) {
        rc = SystemTags((STRPTR)j->cmd,
                        SYS_Input,    (Tag)in,
                        SYS_Output,   (Tag)out,
                        NP_Name,      (Tag)j->name,
                        NP_Priority,  (Tag)(LONG)j->pri,
                        NP_WindowPtr, (Tag)-1L,   /* no DOS requesters - see main() */
                        TAG_DONE);
        Close(out);
    }
    if (in) Close(in);

    Forbid();
    j->rc = rc;
    j->done = 1;
    if (j->abandoned) FreeVec(j);             /* nobody is waiting any more */
    else Signal(j->parent, 1UL << j->sig);
    /* return while still Forbid()den: this process is gone before the harness
       could exit and unload the code we are running */
}

static void do_exec(const UBYTE *cmd, UWORD len, UWORD secs, BYTE pri)
{
    struct ExecJob *j;
    struct Process *proc = NULL;
    BPTR  rd = 0;
    LONG  rc = -1, outlen = 0, sig, waited, limit;
    BOOL  timedout = FALSE, abandoned = FALSE, broke = FALSE;
    char  note[160];
    UBYTE hdr[9];
    UBYTE iobuf[1024];

    note[0] = 0;
    if (len > EXEC_CMD_MAX) len = EXEC_CMD_MAX;
    j = (struct ExecJob *)AllocVec(sizeof(*j), MEMF_PUBLIC | MEMF_CLEAR);
    sig = j ? AllocSignal(-1) : -1;
    if (j && sig >= 0) {
        memcpy(j->cmd, cmd, len);
        j->cmd[len] = 0;
        j->parent = FindTask(NULL);
        j->sig = sig;
        j->pri = pri < -20 ? -20 : pri > 19 ? 19 : pri;   /* never above the harness itself */
        g_jobno++;
        sprintf(j->out, EXEC_OUT_FMT, (unsigned long)g_jobno);
        sprintf(j->name, "nh_exec %lu", (unsigned long)g_jobno);
        SetSignal(0, 1UL << sig);
        Forbid();                             /* it can't run before it has its job */
        proc = CreateNewProcTags(NP_Entry,     (Tag)exec_worker,
                                 NP_Name,      (Tag)"netharness exec",
                                 NP_StackSize, (Tag)8192,
                                 NP_Priority,  (Tag)0,
                                 /* a CLI of its own: it copies OUR command path and
                                    current dir, which System() then hands on - without
                                    it the command saw only C: ("rx: Unknown command") */
                                 NP_Cli,       (Tag)TRUE,
                                 NP_CommandName, (Tag)"netharness_exec",   /* not "C:netharness" in Status */
                                 TAG_DONE);
        if (proc) proc->pr_Task.tc_UserData = (APTR)j;
        Permit();
    }
    if (!proc) {
        if (sig >= 0) FreeSignal(sig);
        if (j) FreeVec(j);
        sprintf(note, "netharness: could not start the command\n");
        goto reply;
    }

    /* wait: the job's signal, polled with Delay so the time limit needs no timer */
    limit = secs ? (LONG)secs * 50 : 0x7fffffffL;
    for (waited = 0; !j->done && waited < limit; waited += 5) Delay(5);
    if (!j->done) {
        struct Task *t;
        timedout = TRUE;
        Forbid();
        t = FindTask((STRPTR)j->name);
        if (t) { Signal(t, SIGBREAKF_CTRL_C); broke = TRUE; }
        Permit();
        for (waited = 0; !j->done && waited < EXEC_GRACE_SECS * 50; waited += 5) Delay(5);
    }
    Forbid();
    if (!j->done) { j->abandoned = 1; abandoned = TRUE; }
    Permit();

    if (abandoned) {
        rc = -2;
        sprintf(note, "\n*** netharness: timed out after %lu s; %s - still running as \"%s\", output in %s\n",
                (unsigned long)secs, broke ? "Ctrl-C did not stop it" : "its process was not found to break",
                j->name, j->out);
        FreeSignal(sig);                      /* the worker frees the job itself */
        goto reply;
    }
    rc = timedout ? -2 : j->rc;
    if (timedout)
        sprintf(note, "\n*** netharness: timed out after %lu s; stopped with Ctrl-C (rc %ld)\n",
                (unsigned long)secs, (long)j->rc);
    rd = Open((STRPTR)j->out, MODE_OLDFILE);
    if (rd) {
        Seek(rd, 0, OFFSET_END);
        outlen = Seek(rd, 0, OFFSET_BEGINNING);
        if (outlen < 0) outlen = 0;
    }
    FreeSignal(sig);

reply:
    {
        LONG notelen = (LONG)strlen(note), total = outlen + notelen;
        hdr[0] = RESP_EXEC;
        hdr[1] = (UBYTE)(rc >> 24); hdr[2] = (UBYTE)(rc >> 16);
        hdr[3] = (UBYTE)(rc >>  8); hdr[4] = (UBYTE)rc;
        hdr[5] = (UBYTE)(total >> 24); hdr[6] = (UBYTE)(total >> 16);
        hdr[7] = (UBYTE)(total >>  8); hdr[8] = (UBYTE)total;
        if (send_all(hdr, sizeof(hdr))) {
            LONG left = outlen;
            while (rd && left > 0) {
                LONG want = (left > (LONG)sizeof(iobuf)) ? (LONG)sizeof(iobuf) : left;
                LONG n = Read(rd, iobuf, want);
                if (n <= 0) break;
                if (!send_all(iobuf, n)) { left = -1; break; }
                left -= n;
            }
            while (left > 0) {                /* short file: pad so the length holds */
                LONG n = left > (LONG)sizeof(iobuf) ? (LONG)sizeof(iobuf) : left;
                memset(iobuf, ' ', n);
                if (!send_all(iobuf, n)) break;
                left -= n;
            }
            if (notelen && left >= 0) send_all((UBYTE *)note, notelen);
        }
    }
    if (rd) {
        Close(rd);
        DeleteFile((STRPTR)j->out);
    }
    if (proc && !abandoned) FreeVec(j);
}

/* v1.10: HELLO -> RESP_TEXT "netharness <version>" */
static const char *own_path(void);

static void do_hello(void)
{
    char  txt[220];
    UBYTE h[5];
    ULONG n;
    sprintf(txt, "netharness " NH_VERSION " %lu %s", (unsigned long)g_port, own_path());
    n = strlen(txt);
    h[0] = RESP_TEXT;
    h[1] = (UBYTE)(n >> 24); h[2] = (UBYTE)(n >> 16); h[3] = (UBYTE)(n >> 8); h[4] = (UBYTE)n;
    if (send_all(h, 5)) send_all((UBYTE *)txt, n);
}

/* ---- v1.3: pointer readback, semantic UI tree, regions, file transfer ----- */

static struct Screen *front_screen(void)
{
    return IntuitionBase->FirstScreen;      /* frontmost: what the monitor shows */
}

/* Where IS the pointer?  The sprite never shows up in a screenshot, so without
 * this the controller is flying blind after every move. */
static void do_pointer(void)
{
    struct Screen *scr = front_screen();
    UBYTE r[9];
    WORD x = 0, y = 0, w = 0, h = 0;
    if (scr) { x = scr->MouseX; y = scr->MouseY; w = scr->Width; h = scr->Height; }
    r[0] = RESP_POINTER;
    r[1] = (UBYTE)(x >> 8); r[2] = (UBYTE)x;
    r[3] = (UBYTE)(y >> 8); r[4] = (UBYTE)y;
    r[5] = (UBYTE)(w >> 8); r[6] = (UBYTE)w;
    r[7] = (UBYTE)(h >> 8); r[8] = (UBYTE)h;
    send_all(r, sizeof(r));
}

/* ---- text-response helper (UITREE / MENUS / SCREENS) --------------------- */

#define TEXTBUF_SIZE 16384
static char  g_text[TEXTBUF_SIZE];
static LONG  g_textlen;

static void tclear(void) { g_textlen = 0; }

static void tputs(const char *s)
{
    while (*s && g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = *s++;
}

static void tputnum(LONG v)
{
    char tmp[12]; int i = 0, j;
    if (v < 0) { if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = '-'; v = -v; }
    if (v == 0) tmp[i++] = '0';
    while (v > 0) { tmp[i++] = (char)('0' + (v % 10)); v /= 10; }
    for (j = i - 1; j >= 0 && g_textlen < TEXTBUF_SIZE - 1; j--) g_text[g_textlen++] = tmp[j];
}

/* quoted, with embedded quotes/newlines neutralised so the host can parse
 * one record per line safely */
static void tputq(const char *s)
{
    if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = '"';
    if (s) {
        while (*s && g_textlen < TEXTBUF_SIZE - 2) {
            char c = *s++;
            if (c == '"' || c == '\\') c = '\'';
            else if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            g_text[g_textlen++] = c;
        }
    }
    if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = '"';
}

static void send_text(void)
{
    UBYTE hdr[5];
    hdr[0] = RESP_TEXT;
    hdr[1] = (UBYTE)(g_textlen >> 24); hdr[2] = (UBYTE)(g_textlen >> 16);
    hdr[3] = (UBYTE)(g_textlen >>  8); hdr[4] = (UBYTE)g_textlen;
    if (send_all(hdr, sizeof(hdr)))
        send_all((const UBYTE *)g_text, g_textlen);
}

/* ---- semantic UI tree ----------------------------------------------------
 * Emitted as one record per line so the host can parse it without a parser:
 *   S <w> <h> <depth> "<screen title>"
 *   W <idx> <left> <top> <w> <h> "<window title>"
 *   G <id> <KIND> <left> <top> <w> <h> "<label>" "<contents>"
 * Gadget coords are SCREEN-absolute (window origin added, REL* flags resolved)
 * so the host can click them directly. */

static const char *gadget_kind(struct Gadget *g)
{
    switch (g->GadgetType & GTYP_GTYPEMASK) {
        case GTYP_BOOLGADGET:   return "BOOL";
        case GTYP_STRGADGET:    return "STRING";
        case GTYP_PROPGADGET:   return "PROP";
        case GTYP_CUSTOMGADGET: return "CUSTOM";
        default:                return "GADGET";
    }
}

/* Append one raw C string to the quoted label being built. */
static void tput_label_chars(const char *s)
{
    if (!s) return;
    while (*s && g_textlen < TEXTBUF_SIZE - 2) {
        char c = *s++;
        if (c == '"' || c == '\\') c = '\'';
        else if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        g_text[g_textlen++] = c;
    }
}

/* A gadget's label.  gg_GadgetText is NOT always an IntuiText: GFLG_LABELMASK
 * says which of three things it points at.  Reading a GFLG_LABELSTRING gadget
 * as an IntuiText yields an empty (or garbage) label — that's why Time
 * Prefs' Save/Use/Cancel buttons came back "" before this was handled. */
static void tput_gadget_label(struct Gadget *g)
{
    UWORD kind = (UWORD)(g->Flags & GFLG_LABELMASK);

    if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = '"';

    if (kind == GFLG_LABELSTRING) {
        tput_label_chars((const char *)g->GadgetText);
    } else if (kind == GFLG_LABELITEXT) {
        struct IntuiText *it = (struct IntuiText *)g->GadgetText;
        while (it && g_textlen < TEXTBUF_SIZE - 2) {
            tput_label_chars((const char *)it->IText);
            it = it->NextText;
            if (it && g_textlen < TEXTBUF_SIZE - 2) g_text[g_textlen++] = ' ';
        }
    }
    /* GFLG_LABELIMAGE: an Image, no text to report — leave it empty. */

    if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = '"';
}

static void do_uitree(void)
{
    struct Screen *scr = front_screen();
    struct Window *win;
    WORD widx = 0;

    tclear();
    if (!scr) { tputs("! no screen\n"); send_text(); return; }

    tputs("S "); tputnum(scr->Width); tputs(" "); tputnum(scr->Height);
    tputs(" "); tputnum((LONG)GetBitMapAttr(scr->RastPort.BitMap, BMA_DEPTH));
    tputs(" "); tputq((const char *)scr->Title); tputs("\n");

    for (win = scr->FirstWindow; win; win = win->NextWindow, widx++) {
        struct Gadget *g;
        tputs("W "); tputnum(widx);
        tputs(" "); tputnum(win->LeftEdge); tputs(" "); tputnum(win->TopEdge);
        tputs(" "); tputnum(win->Width);    tputs(" "); tputnum(win->Height);
        tputs(" "); tputq((const char *)win->Title); tputs("\n");

        for (g = win->FirstGadget; g; g = g->NextGadget) {
            /* resolve the REL* flags against the window's current size */
            WORD gl = g->LeftEdge, gt = g->TopEdge, gw = g->Width, gh = g->Height;
            if (g->Flags & GFLG_RELRIGHT)  gl += win->Width  - 1;
            if (g->Flags & GFLG_RELBOTTOM) gt += win->Height - 1;
            if (g->Flags & GFLG_RELWIDTH)  gw += win->Width;
            if (g->Flags & GFLG_RELHEIGHT) gh += win->Height;

            tputs("G "); tputnum(g->GadgetID);
            tputs(" "); tputs(gadget_kind(g));
            tputs(" "); tputnum(win->LeftEdge + gl);
            tputs(" "); tputnum(win->TopEdge  + gt);
            tputs(" "); tputnum(gw); tputs(" "); tputnum(gh);
            tputs(" "); tput_gadget_label(g);
            tputs(" ");
            if ((g->GadgetType & GTYP_GTYPEMASK) == GTYP_STRGADGET && g->SpecialInfo)
                tputq((const char *)((struct StringInfo *)g->SpecialInfo)->Buffer);
            else
                tputq("");
            tputs("\n");
        }
    }
    send_text();
}

/* Menu strip of the frontmost window that has one:
 *   M <menunum> "<menu title>"
 *   I <menunum> <itemnum> "<item text>" "<shortcut>"  */
static void do_menus(void)
{
    struct Screen *scr = front_screen();
    struct Window *win;
    struct Menu   *menu = NULL;
    WORD mnum = 0;

    tclear();
    if (scr)
        for (win = scr->FirstWindow; win; win = win->NextWindow)
            if (win->MenuStrip) { menu = win->MenuStrip; break; }

    if (!menu) { tputs("! no menu strip\n"); send_text(); return; }

    for (; menu; menu = menu->NextMenu, mnum++) {
        struct MenuItem *item;
        WORD inum = 0;
        tputs("M "); tputnum(mnum); tputs(" ");
        tputq((const char *)menu->MenuName); tputs("\n");
        for (item = menu->FirstItem; item; item = item->NextItem, inum++) {
            char sc[2];
            tputs("I "); tputnum(mnum); tputs(" "); tputnum(inum); tputs(" ");
            /* text items carry an IntuiText in ItemFill */
            if (!(item->Flags & ITEMTEXT) || !item->ItemFill) tputq("");
            else tputq((const char *)((struct IntuiText *)item->ItemFill)->IText);
            tputs(" ");
            if (item->Flags & COMMSEQ) { sc[0] = item->Command; sc[1] = 0; tputq(sc); }
            else tputq("");
            tputs("\n");
        }
    }
    send_text();
}

/* Open screens, front to back:  SC <idx> <w> <h> <depth> "<title>" */
static void do_screens(void)
{
    struct Screen *s;
    WORD i = 0;
    tclear();
    for (s = IntuitionBase->FirstScreen; s; s = s->NextScreen, i++) {
        tputs("SC "); tputnum(i);
        tputs(" "); tputnum(s->Width); tputs(" "); tputnum(s->Height);
        tputs(" "); tputnum((LONG)GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH));
        tputs(" "); tputq((const char *)s->Title); tputs("\n");
    }
    send_text();
}

/* ---- region checksum -----------------------------------------------------
 * "Has it finished redrawing?" in four bytes, instead of hauling a whole
 * frame across the wire (or guessing a fixed settle delay). */
static void do_region_sum(WORD x, WORD y, WORD w, WORD h)
{
    struct Screen *scr = front_screen();
    UBYTE  r[5];
    ULONG  sum = 2166136261UL;             /* FNV-1a seed */
    UBYTE *row = NULL;
    struct RastPort trp;
    struct BitMap  *tmpbm = NULL;

    if (scr && w > 0 && h > 0) {
        ULONG depth  = GetBitMapAttr(scr->RastPort.BitMap, BMA_DEPTH);
        UWORD stride = (UWORD)((w + 15) & ~15);
        if (depth > 8) {
            /* truecolour: checksum RGB rows straight from cybergraphics */
            if (!CyberGfxBase)
                CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library", 40);
            if (CyberGfxBase) {
                row = AllocVec((ULONG)w * 3, MEMF_PUBLIC);
                if (row) {
                    WORD yy; ULONG i;
                    for (yy = 0; yy < h; yy++) {
                        ReadPixelArray(row, 0, 0, (UWORD)(w * 3),
                                       &scr->RastPort, x, y + yy, w, 1, RECTFMT_RGB);
                        for (i = 0; i < (ULONG)w * 3; i++)
                            { sum ^= row[i]; sum *= 16777619UL; }
                    }
                    FreeVec(row);
                }
            }
        } else {
            row   = AllocVec((ULONG)stride, MEMF_PUBLIC);
            tmpbm = AllocBitMap(stride, 1, depth, 0, scr->RastPort.BitMap);
            if (row && tmpbm) {
                WORD yy; ULONG i;
                trp = scr->RastPort; trp.Layer = NULL; trp.BitMap = tmpbm;
                for (yy = 0; yy < h; yy++) {
                    ReadPixelArray8(&scr->RastPort, x, y + yy, x + w - 1, y + yy, row, &trp);
                    for (i = 0; i < (ULONG)w; i++)
                        { sum ^= row[i]; sum *= 16777619UL; }
                }
            }
            if (tmpbm) FreeBitMap(tmpbm);
            if (row)   FreeVec(row);
        }
    }
    r[0] = RESP_SUM;
    r[1] = (UBYTE)(sum >> 24); r[2] = (UBYTE)(sum >> 16);
    r[3] = (UBYTE)(sum >>  8); r[4] = (UBYTE)sum;
    send_all(r, sizeof(r));
}

/* ---- file transfer -------------------------------------------------------
 * Lets the controller deploy a freshly built binary straight onto the Amiga
 * with no file share in the middle. */
static void send_file_status(LONG status)
{
    UBYTE hdr[9];
    hdr[0] = RESP_FILE;
    hdr[1] = (UBYTE)(status >> 24); hdr[2] = (UBYTE)(status >> 16);
    hdr[3] = (UBYTE)(status >>  8); hdr[4] = (UBYTE)status;
    hdr[5] = hdr[6] = hdr[7] = hdr[8] = 0;
    send_all(hdr, sizeof(hdr));
}

/* ---- v1.14: inspection - memory, tasks, libraries ----------------------------
 * PEEK and POKE touch only memory exec knows about: a MemHeader's range (chip
 * RAM from address 0, so the vectors can be read), or the Kickstart ROM.  A
 * read of an unmapped address can hang real hardware (no DTACK), and some CIA
 * and custom registers change state when they are read - so those are refused. */

#define PEEK_MAX 32768UL

static BOOL nh_in_ram(ULONG a, ULONG len)
{
    struct MemHeader *mh;
    ULONG end = a + len;
    BOOL ok = FALSE;
    if (!len || end < a) return FALSE;
    Forbid();
    for (mh = (struct MemHeader *)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ;
         mh = (struct MemHeader *)mh->mh_Node.ln_Succ) {
        ULONG lo = (ULONG)mh->mh_Lower, hi = (ULONG)mh->mh_Upper;
        if ((mh->mh_Attributes & MEMF_CHIP) && lo < 0x10000UL) lo = 0;
        if (a >= lo && end <= hi) { ok = TRUE; break; }
    }
    Permit();
    return ok;
}

static BOOL nh_in_rom(ULONG a, ULONG len)
{
    ULONG end = a + len, romsize;
    if (!len || end < a) return FALSE;
    if (a >= 0xF80000UL && end <= 0x1000000UL) return TRUE;
    romsize = *(volatile ULONG *)0xFFFFECUL;          /* the size field at the end of every Kickstart */
    return romsize == 0x100000UL && a >= 0xE00000UL && end <= 0xE80000UL;   /* a 1 MB ROM's low half */
}

static void send_block_status(LONG status, ULONG len)
{
    UBYTE hdr[9];
    hdr[0] = RESP_FILE;
    hdr[1] = (UBYTE)(status >> 24); hdr[2] = (UBYTE)(status >> 16);
    hdr[3] = (UBYTE)(status >> 8);  hdr[4] = (UBYTE)status;
    hdr[5] = (UBYTE)(len >> 24); hdr[6] = (UBYTE)(len >> 16);
    hdr[7] = (UBYTE)(len >> 8);  hdr[8] = (UBYTE)len;
    send_all(hdr, sizeof(hdr));
}

static void do_peek(ULONG addr, ULONG len)
{
    if (len > PEEK_MAX) { send_block_status(-2, 0); return; }
    if (!nh_in_ram(addr, len) && !nh_in_rom(addr, len)) { send_block_status(-1, 0); return; }
    send_block_status(0, len);
    {   /* through a bounce buffer: WinUAE's socket emulation won't send straight from low memory */
        static UBYTE bounce[1024];
        while (len) {
            ULONG n = len > sizeof(bounce) ? sizeof(bounce) : len;
            CopyMem((APTR)addr, bounce, n);
            if (!send_all(bounce, n)) break;
            addr += n; len -= n;
        }
    }
}

static void do_poke(ULONG addr, const UBYTE *data, ULONG len)
{
    g_textlen = 0;
    if (!nh_in_ram(addr, len)) tputs("REFUSED not RAM exec knows about");
    else {
        CopyMem((APTR)data, (APTR)addr, len);
        CacheClearU();                                 /* in case it was code */
        tputs("OK "); tputnum((LONG)len);
    }
    send_text();
}

static void tputhex(ULONG v)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    tputs("0x");
    for (i = 28; i >= 0; i -= 4)
        if (g_textlen < TEXTBUF_SIZE - 1) g_text[g_textlen++] = hx[(v >> i) & 15];
}

/* copy a BSTR (BCPL string) into a C buffer */
static void bstr_copy(BSTR b, char *out, int max)
{
    UBYTE *p = (UBYTE *)BADDR(b);
    int n = p ? p[0] : 0, i;
    if (n > max - 1) n = max - 1;
    for (i = 0; i < n; i++) out[i] = (char)p[1 + i];
    out[n] = 0;
}

#define NH_MAXTASKS 96
#define NH_MAXSEGS  8
struct nh_task {
    ULONG addr, sigwait, stack, used, seg[NH_MAXSEGS][2];
    UBYTE type, state, nseg;
    BYTE  pri;
    char  name[40], cmd[40];
};
static struct nh_task g_tasks[NH_MAXTASKS];

/* called under Disable(): copy what we need, quickly */
static int grab_task(int n, struct Task *t)
{
    struct nh_task *x;
    if (n >= NH_MAXTASKS || !t) return n;
    x = &g_tasks[n];
    memset(x, 0, sizeof(*x));
    x->addr = (ULONG)t;
    x->type = t->tc_Node.ln_Type;
    x->pri = t->tc_Node.ln_Pri;
    x->state = t->tc_State;
    x->sigwait = t->tc_SigWait;
    x->stack = (ULONG)t->tc_SPUpper - (ULONG)t->tc_SPLower;
    {
        ULONG sp = (t == FindTask(NULL)) ? (ULONG)&x : (ULONG)t->tc_SPReg;
        x->used = (sp >= (ULONG)t->tc_SPLower && sp <= (ULONG)t->tc_SPUpper) ? (ULONG)t->tc_SPUpper - sp : 0;
    }
    if (t->tc_Node.ln_Name) strncpy(x->name, t->tc_Node.ln_Name, sizeof(x->name) - 1);
    if (x->type == NT_PROCESS) {
        struct Process *pr = (struct Process *)t;
        struct CommandLineInterface *cli = (struct CommandLineInterface *)BADDR(pr->pr_CLI);
        BPTR seg = 0;
        if (cli && cli->cli_Module) {
            bstr_copy(cli->cli_CommandName, x->cmd, sizeof(x->cmd));
            seg = cli->cli_Module;
        } else if (pr->pr_SegList) {
            BPTR *arr = (BPTR *)BADDR(pr->pr_SegList);
            if (arr && arr[0] >= 3) seg = arr[3];      /* NP_Seglist / a Workbench program */
        }
        while (seg && x->nseg < NH_MAXSEGS) {
            ULONG *p = (ULONG *)BADDR(seg);
            x->seg[x->nseg][0] = (ULONG)(p + 1);
            x->seg[x->nseg][1] = p[-1] >= 8 ? p[-1] - 8 : 0;
            x->nseg++;
            seg = (BPTR)*p;
        }
    }
    return n + 1;
}

static void do_tasks(void)
{
    struct Node *nd;
    int n = 0, i, j;
    static const char *st[] = { "INVALID", "ADDED", "RUN", "READY", "WAIT", "EXCEPT", "REMOVED" };
    Disable();
    n = grab_task(n, FindTask(NULL));
    for (nd = SysBase->TaskReady.lh_Head; nd->ln_Succ; nd = nd->ln_Succ) n = grab_task(n, (struct Task *)nd);
    for (nd = SysBase->TaskWait.lh_Head; nd->ln_Succ; nd = nd->ln_Succ) n = grab_task(n, (struct Task *)nd);
    Enable();
    g_textlen = 0;
    for (i = 0; i < n; i++) {
        struct nh_task *x = &g_tasks[i];
        tputs("T "); tputhex(x->addr);
        tputs(x->type == NT_PROCESS ? " PROC " : " TASK ");
        tputnum(x->pri); tputs(" ");
        tputs(x->state < 7 ? st[x->state] : "?"); tputs(" ");
        tputhex(x->sigwait); tputs(" ");
        tputnum((LONG)x->stack); tputs(" "); tputnum((LONG)x->used); tputs(" ");
        tputq(x->name); tputs(" "); tputq(x->cmd); tputs("\n");
        for (j = 0; j < x->nseg; j++) {
            tputs("S "); tputhex(x->addr); tputs(" "); tputnum(j); tputs(" ");
            tputhex(x->seg[j][0]); tputs(" "); tputnum((LONG)x->seg[j][1]); tputs("\n");
        }
    }
    send_text();
}

static void do_libs(UBYTE kind)
{
    struct List *l = kind == 1 ? &SysBase->DeviceList : kind == 2 ? &SysBase->ResourceList : &SysBase->LibList;
    struct Node *nd;
    g_textlen = 0;
    Forbid();
    for (nd = l->lh_Head; nd->ln_Succ && g_textlen < TEXTBUF_SIZE - 200; nd = nd->ln_Succ) {
        struct Library *lb = (struct Library *)nd;
        tputs("L "); tputhex((ULONG)lb); tputs(" ");
        tputnum(lb->lib_Version); tputs(" "); tputnum(lb->lib_Revision); tputs(" ");
        tputnum(lb->lib_OpenCnt); tputs(" "); tputnum(lb->lib_Flags); tputs(" ");
        tputnum(lb->lib_NegSize); tputs(" "); tputnum(lb->lib_PosSize); tputs(" ");
        tputq(nd->ln_Name); tputs(" ");
        tputq(kind == 2 && !lb->lib_IdString ? "" : (const char *)lb->lib_IdString); tputs("\n");
    }
    Permit();
    send_text();
}

/* ---- v1.15: crash capture --------------------------------------------------------------
 * nhcrash.S is a task trap handler.  CRASH ON copies it into memory that is never freed
 * (tasks keep a pointer to it, so it must outlive this harness), makes it exec's default
 * (SysBase->TaskTrapCode) and points every existing task still on exec's default at it.
 * It records the crash and passes on to the previous handler, so the usual Software
 * Failure requester still appears.  A later harness finds the block by its semaphore. */

extern UBYTE nh_blob[], nh_blob_end[], nh_trap[], nh_semname[];

#define CR_MAGIC   0x4E484352UL
#define CR_MODE    4
#define CR_OLD     8
#define CR_COUNT   12
#define CR_SEM     16
#define CR_RECS    64
#define CR_RECSZ   240
#define CR_NRECS   4

/* the offsets nhcrash.S was written against */
typedef char nh_chk_thistask[offsetof(struct ExecBase, ThisTask) == 276 ? 1 : -1];
typedef char nh_chk_splower[offsetof(struct Task, tc_SPLower) == 58 ? 1 : -1];
typedef char nh_chk_spupper[offsetof(struct Task, tc_SPUpper) == 62 ? 1 : -1];
typedef char nh_chk_lnname[offsetof(struct Node, ln_Name) == 10 ? 1 : -1];
typedef char nh_chk_attn[offsetof(struct ExecBase, AttnFlags) == 296 ? 1 : -1];
typedef char nh_chk_sem[sizeof(struct SignalSemaphore) <= CR_RECS - CR_SEM ? 1 : -1];

static UBYTE *crash_find(void)
{
    struct SignalSemaphore *sem;
    Forbid();
    sem = FindSemaphore((STRPTR)"NetHarness.crash");
    Permit();
    if (!sem) return NULL;
    return (UBYTE *)sem - CR_SEM;
}

/* point tasks using handler `from` at handler `to` */
static void crash_retarget(APTR from, APTR to)
{
    struct Node *nd;
    Disable();
    if (((struct Task *)FindTask(NULL))->tc_TrapCode == from) ((struct Task *)FindTask(NULL))->tc_TrapCode = to;
    for (nd = SysBase->TaskReady.lh_Head; nd->ln_Succ; nd = nd->ln_Succ)
        if (((struct Task *)nd)->tc_TrapCode == from) ((struct Task *)nd)->tc_TrapCode = to;
    for (nd = SysBase->TaskWait.lh_Head; nd->ln_Succ; nd = nd->ln_Succ)
        if (((struct Task *)nd)->tc_TrapCode == from) ((struct Task *)nd)->tc_TrapCode = to;
    Enable();
}

static const char *crash_on(ULONG mode)
{
    UBYTE *b = crash_find();
    APTR trap;
    if (!b) {
        ULONG size = (ULONG)(nh_blob_end - nh_blob);
        struct SignalSemaphore *sem;
        if (!(b = AllocMem(size, MEMF_PUBLIC | MEMF_CLEAR))) return "no memory";
        CopyMem(nh_blob, b, size);
        sem = (struct SignalSemaphore *)(b + CR_SEM);
        memset(sem, 0, sizeof(*sem));
        sem->ss_Link.ln_Name = (char *)(b + (nh_semname - nh_blob));
        sem->ss_Link.ln_Pri = 0;
        AddSemaphore(sem);
        CacheClearU();
    }
    trap = (APTR)(b + (nh_trap - nh_blob));
    *(volatile ULONG *)(b + CR_MODE) = mode;
    Forbid();
    if (SysBase->TaskTrapCode != trap) {
        *(APTR *)(b + CR_OLD) = SysBase->TaskTrapCode;
        SysBase->TaskTrapCode = trap;
    }
    Permit();
    crash_retarget(*(APTR *)(b + CR_OLD), trap);
    return NULL;
}

static void crash_off(void)
{
    UBYTE *b = crash_find();
    APTR trap, old;
    if (!b) return;
    trap = (APTR)(b + (nh_trap - nh_blob));
    old = *(APTR *)(b + CR_OLD);
    Forbid();
    if (SysBase->TaskTrapCode == trap) SysBase->TaskTrapCode = old;
    Permit();
    crash_retarget(trap, old);             /* the block stays: a task may still be inside it */
}

static ULONG getl(const UBYTE *p) { return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3]; }

static void tputhexbytes(const UBYTE *p, int n)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n && g_textlen < TEXTBUF_SIZE - 3; i++) {
        g_text[g_textlen++] = hx[p[i] >> 4];
        g_text[g_textlen++] = hx[p[i] & 15];
    }
}

static void do_crash(UBYTE op)
{
    UBYTE *b;
    const char *err = NULL;
    if (op == 1 || op == 4) err = crash_on(op == 1 ? 1 : 0);
    else if (op == 2) crash_off();
    b = crash_find();
    if (op == 3 && b) {
        Disable();
        *(ULONG *)(b + CR_COUNT) = 0;
        memset(b + CR_RECS, 0, CR_RECSZ * CR_NRECS);
        Enable();
    }
    g_textlen = 0;
    if (err) { tputs("ERROR "); tputs(err); tputs("\n"); }
    if (!b) { tputs("STATE off count 0\n"); send_text(); return; }
    {
        ULONG count, i, first;
        static UBYTE rec[CR_RECSZ];
        tputs("STATE ");
        tputs(SysBase->TaskTrapCode == (APTR)(b + (nh_trap - nh_blob)) ? "on" : "off");
        count = *(ULONG *)(b + CR_COUNT);
        tputs(" count "); tputnum((LONG)count);
        tputs(" mode "); tputs(*(ULONG *)(b + CR_MODE) ? "suspend" : "pass");
        tputs(" cpu "); tputnum((LONG)SysBase->AttnFlags);
        tputs("\n");
        first = count > CR_NRECS ? count - CR_NRECS : 0;
        for (i = count; i > first; i--) {               /* newest first */
            const UBYTE *r = b + CR_RECS + ((i - 1) % CR_NRECS) * CR_RECSZ;
            int j;
            Disable();
            CopyMem((APTR)r, rec, CR_RECSZ);
            Enable();
            tputs("R "); tputnum((LONG)getl(rec + 232)); tputs(" ");
            tputnum((LONG)getl(rec + 0)); tputs(" ");
            tputhex(getl(rec + 4)); tputs(" ");
            tputhex(getl(rec + 8)); tputs(" ");
            rec[231] = 0; tputq((const char *)(rec + 200));
            tputs(getl(rec + 236) ? " suspended" : " passed"); tputs("\n");
            tputs("G");
            for (j = 0; j < 15; j++) { tputs(" "); tputhex(getl(rec + 12 + j * 4)); }
            tputs("\nF "); tputhexbytes(rec + 72, 64);
            tputs("\nK "); tputhexbytes(rec + 136, 64);
            tputs("\n");
        }
    }
    send_text();
}

/* ---- v1.16: the leak tracker ------------------------------------------------------------
 * nhleak.S holds SetFunction() stubs for AllocMem/FreeMem/AllocVec/FreeVec in a never-freed
 * block (exec's vectors point into it).  They always call the real function, and call
 * lk_hook() below while this harness has it installed.  LEAK START <name> records every
 * allocation made by a task running a command called <name> (or a task of that name); a free
 * by ANY task removes the entry.  What is left when the program has ended is what it leaked.
 * The hook runs on whatever task allocates - some have tiny stacks - so it is kept small,
 * and it never allocates (that would come straight back here). */

extern UBYTE lk_blob[], lk_blob_end[], lk_allocmem[], lk_freemem[], lk_allocvec[], lk_freevec[], lk_semname[];

#define LK_HOOK   4
#define LK_BUSY   8
#define LK_OLD    12
#define LK_SEM    28
#define LK_SLOTS  4096                 /* a power of 2 */
#define LK_SEGS   16

struct lk_ent { ULONG addr, size, pc, pc2, task, seq; UBYTE kind; UBYTE pad[3]; };
static struct lk_ent lk_tab[LK_SLOTS];
static UBYTE *lk_b;
static volatile ULONG lk_on, lk_seq, lk_live, lk_allocs, lk_frees, lk_dropped;
static char lk_name[40];
static ULONG lk_seg[LK_SEGS][2], lk_segtask[LK_SEGS];
static int lk_nseg;
static const LONG lk_lvo[4] = { -198, -210, -684, -690 };   /* AllocMem FreeMem AllocVec FreeVec */

static BOOL lk_namematch(const char *s, int n)
{
    /* the last path part of s (n chars) equals lk_name, case-insensitive */
    int i, start = 0, k;
    for (i = 0; i < n; i++) if (s[i] == ':' || s[i] == '/') start = i + 1;
    k = n - start;
    if (k != (int)strlen(lk_name)) return FALSE;
    for (i = 0; i < k; i++) {
        char a = s[start + i], b = lk_name[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return FALSE;
    }
    return TRUE;
}

/* is this task running the program we track?  (and note its code the first time) */
static BOOL lk_tracked(struct Task *t)
{
    BPTR seg = 0;
    BOOL hit = FALSE;
    int i;
    if (t->tc_Node.ln_Type == NT_PROCESS) {
        struct CommandLineInterface *cli = (struct CommandLineInterface *)BADDR(((struct Process *)t)->pr_CLI);
        if (cli && cli->cli_Module) {
            UBYTE *b = (UBYTE *)BADDR(cli->cli_CommandName);
            if (b && lk_namematch((const char *)b + 1, b[0])) { hit = TRUE; seg = cli->cli_Module; }
        }
    }
    if (!hit && t->tc_Node.ln_Name && lk_namematch(t->tc_Node.ln_Name, strlen(t->tc_Node.ln_Name))) {
        hit = TRUE;
        if (t->tc_Node.ln_Type == NT_PROCESS && ((struct Process *)t)->pr_SegList) {
            BPTR *arr = (BPTR *)BADDR(((struct Process *)t)->pr_SegList);
            if (arr && arr[0] >= 3) seg = arr[3];
        }
    }
    if (hit && seg) {
        for (i = 0; i < lk_nseg; i++) if (lk_segtask[i] == (ULONG)t && lk_seg[i][0] == (ULONG)BADDR(seg) + 4) break;
        if (i == lk_nseg)                       /* a new run of the program: note where its code is */
            while (seg && lk_nseg < LK_SEGS) {
                ULONG *p = (ULONG *)BADDR(seg);
                lk_seg[lk_nseg][0] = (ULONG)(p + 1);
                lk_seg[lk_nseg][1] = p[-1] >= 8 ? p[-1] - 8 : 0;
                lk_segtask[lk_nseg++] = (ULONG)t;
                seg = (BPTR)*p;
            }
    }
    return hit;
}

/* is v a return address - is the instruction just before it a JSR or BSR?  (A pointer to a
   string or table in the program's code would otherwise pass for one.) */
static BOOL lk_is_retaddr(ULONG v, ULONG lo)
{
    UWORD w2 = v - 2 >= lo ? *(UWORD *)(v - 2) : 0;          /* 2-byte calls */
    UWORD w4 = v - 4 >= lo ? *(UWORD *)(v - 4) : 0;          /* 4-byte calls */
    UWORD w6 = v - 6 >= lo ? *(UWORD *)(v - 6) : 0;          /* 6-byte calls */
    if ((w2 & 0xFFF8) == 0x4E90) return TRUE;                 /* jsr (An) */
    if ((w2 & 0xFF00) == 0x6100 && (w2 & 0xFF) != 0 && (w2 & 0xFF) != 0xFF) return TRUE;   /* bsr.b */
    if ((w4 & 0xFFF8) == 0x4EA8 || (w4 & 0xFFF8) == 0x4EB0) return TRUE;   /* jsr d16(An) / d8(An,Xn) */
    if (w4 == 0x4EB8 || w4 == 0x4EBA || w4 == 0x4EBB || w4 == 0x6100) return TRUE;   /* jsr abs.w / (pc) / bsr.w */
    if (w6 == 0x4EB9 || w6 == 0x61FF) return TRUE;            /* jsr abs.l / bsr.l */
    return FALSE;
}

/* the first return address on the stack that is inside the program's own code */
static ULONG lk_callsite(struct Task *t, ULONG *sp)
{
    int n, i;
    for (n = 0; n < 96 && (ULONG)(sp + 1) <= (ULONG)t->tc_SPUpper; n++, sp++) {
        ULONG v = *sp;
        if (v & 1) continue;
        for (i = 0; i < lk_nseg; i++)
            if (lk_segtask[i] == (ULONG)t && v > lk_seg[i][0] && v < lk_seg[i][0] + lk_seg[i][1] &&
                lk_is_retaddr(v, lk_seg[i][0])) return v;
    }
    return 0;
}

static void lk_hook(LONG kind, ULONG addr, ULONG size, ULONG pc)
{
    ULONG h, n;
    if (!lk_on || !addr) return;
    Forbid();
    if (kind == 1 || kind == 3) {
        struct Task *t = SysBase->ThisTask;
        if (lk_tracked(t)) {
            ULONG marker;
            lk_allocs++;
            h = (addr >> 3) & (LK_SLOTS - 1);
            for (n = 0; n < LK_SLOTS && lk_tab[h].addr; n++) h = (h + 1) & (LK_SLOTS - 1);
            if (n == LK_SLOTS) lk_dropped++;
            else {
                lk_tab[h].addr = addr; lk_tab[h].size = size; lk_tab[h].pc = pc;
                lk_tab[h].pc2 = lk_callsite(t, &marker);
                lk_tab[h].task = (ULONG)t; lk_tab[h].seq = ++lk_seq; lk_tab[h].kind = (UBYTE)kind;
                lk_live++;
            }
        }
    } else {
        h = (addr >> 3) & (LK_SLOTS - 1);
        for (n = 0; n < LK_SLOTS && lk_tab[h].addr; n++) {
            if (lk_tab[h].addr == addr) {
                /* linear probing: pull the following run back over the hole */
                ULONG j = h, k;
                lk_tab[h].addr = 0;
                lk_frees++; lk_live--;
                for (;;) {
                    j = (j + 1) & (LK_SLOTS - 1);
                    if (!lk_tab[j].addr) break;
                    k = (lk_tab[j].addr >> 3) & (LK_SLOTS - 1);
                    if ((h <= j) ? (h < k && k <= j) : (h < k || k <= j)) continue;
                    lk_tab[h] = lk_tab[j]; lk_tab[j].addr = 0; h = j;
                }
                break;
            }
            h = (h + 1) & (LK_SLOTS - 1);
        }
    }
    Permit();
}

static UBYTE *lk_find(void)
{
    struct SignalSemaphore *sem;
    Forbid();
    sem = FindSemaphore((STRPTR)"NetHarness.leak");
    Permit();
    return sem ? (UBYTE *)sem - LK_SEM : NULL;
}

/* this harness is going away: no task may be left inside lk_hook's code */
static void lk_detach(void)
{
    UBYTE *b = lk_find();
    int i;
    lk_on = 0;
    if (!b || *(APTR *)(b + LK_HOOK) != (APTR)lk_hook) return;
    Forbid();
    *(APTR volatile *)(b + LK_HOOK) = NULL;
    Permit();
    for (i = 0; i < 100 && *(volatile ULONG *)(b + LK_BUSY); i++) Delay(1);
}

static const char *lk_install(void)
{
    UBYTE *b = lk_find();
    APTR stub[4];
    int i;
    if (!b) {
        ULONG size = (ULONG)(lk_blob_end - lk_blob);
        struct SignalSemaphore *sem;
        if (!(b = AllocMem(size, MEMF_PUBLIC | MEMF_CLEAR))) return "no memory";
        CopyMem(lk_blob, b, size);
        sem = (struct SignalSemaphore *)(b + LK_SEM);
        memset(sem, 0, sizeof(*sem));
        sem->ss_Link.ln_Name = (char *)(b + (lk_semname - lk_blob));
        AddSemaphore(sem);
        CacheClearU();
    }
    lk_b = b;
    stub[0] = b + (lk_allocmem - lk_blob); stub[1] = b + (lk_freemem - lk_blob);
    stub[2] = b + (lk_allocvec - lk_blob); stub[3] = b + (lk_freevec - lk_blob);
    Forbid();
    for (i = 0; i < 4; i++) {
        APTR cur = *(APTR *)((UBYTE *)SysBase + lk_lvo[i] + 2);      /* the JMP's target */
        if (cur != stub[i]) {
            APTR old = SetFunction((struct Library *)SysBase, lk_lvo[i], (APTR)stub[i]);
            *(APTR *)(b + LK_OLD + 4 * i) = old;
        }
    }
    *(APTR volatile *)(b + LK_HOOK) = (APTR)lk_hook;
    Permit();
    CacheClearU();
    return NULL;
}

/* put exec's own functions back where nobody has patched over us since */
static void lk_uninstall(void)
{
    UBYTE *b = lk_find();
    APTR stub[4];
    int i;
    lk_detach();
    if (!b) return;
    stub[0] = b + (lk_allocmem - lk_blob); stub[1] = b + (lk_freemem - lk_blob);
    stub[2] = b + (lk_allocvec - lk_blob); stub[3] = b + (lk_freevec - lk_blob);
    Forbid();
    for (i = 0; i < 4; i++)
        if (*(APTR *)((UBYTE *)SysBase + lk_lvo[i] + 2) == stub[i])
            SetFunction((struct Library *)SysBase, lk_lvo[i], *(APTR *)(b + LK_OLD + 4 * i));
    Permit();
    CacheClearU();
}

static BOOL lk_atexit_done;

static void do_leak(UBYTE op, const UBYTE *name, UBYTE nlen)
{
    const char *err = NULL;
    ULONG i, shown = 0;
    if (op == 1) {
        if (nlen > sizeof(lk_name) - 1) nlen = sizeof(lk_name) - 1;
        Forbid();
        lk_on = 0;
        memset(lk_tab, 0, sizeof(lk_tab));
        memcpy(lk_name, name, nlen); lk_name[nlen] = 0;
        lk_seq = lk_live = lk_allocs = lk_frees = lk_dropped = 0;
        lk_nseg = 0;
        Permit();
        if (!lk_atexit_done) { atexit(lk_detach); lk_atexit_done = TRUE; }
        if (!(err = lk_install())) lk_on = 1;
    } else if (op == 2) lk_on = 0;
    else if (op == 3) lk_uninstall();
    g_textlen = 0;
    if (err) { tputs("ERROR "); tputs(err); tputs("\n"); }
    tputs("STATE "); tputs(lk_on ? "on" : "off");
    tputs(" allocs "); tputnum((LONG)lk_allocs); tputs(" frees "); tputnum((LONG)lk_frees);
    tputs(" live "); tputnum((LONG)lk_live); tputs(" dropped "); tputnum((LONG)lk_dropped);
    tputs(" name "); tputq(lk_name); tputs("\n");
    for (i = 0; i < (ULONG)lk_nseg; i++) {
        tputs("S "); tputhex(lk_segtask[i]); tputs(" "); tputhex(lk_seg[i][0]); tputs(" "); tputnum((LONG)lk_seg[i][1]); tputs("\n");
    }
    for (i = 0; i < LK_SLOTS && g_textlen < TEXTBUF_SIZE - 120; i++) {
        struct lk_ent e;
        Forbid(); e = lk_tab[i]; Permit();
        if (!e.addr) continue;
        tputs("A "); tputnum((LONG)e.seq); tputs(" "); tputnum(e.kind); tputs(" ");
        tputhex(e.addr); tputs(" "); tputnum((LONG)e.size); tputs(" ");
        tputhex(e.pc); tputs(" "); tputhex(e.pc2); tputs(" "); tputhex(e.task); tputs("\n");
        shown++;
    }
    if (shown < lk_live) { tputs("MORE "); tputnum((LONG)(lk_live - shown)); tputs("\n"); }
    send_text();
}

/* ---- v1.17: the hardware, as the OS sees it ------------------------------------------------
 * Most custom-chip registers are write-only, so the copper list, sprites and palette come from
 * graphics.library's own records; the PC side decodes them (and reads the copper list and the
 * sprite data with PEEK - they are in chip RAM).  The few registers that CAN be read without
 * side effects are read here: DMACONR, VPOSR, VHPOSR, ADKCONR, INTENAR, INTREQR, DENISEID. */

static void do_gfx(UBYTE op)
{
    struct Screen *scr;
    g_textlen = 0;
    if (op == 1) {
        static ULONG rgb[256 * 3];
        ULONG n, i;
        Forbid();
        scr = IntuitionBase->FirstScreen;
        if (scr && scr->ViewPort.ColorMap) {
            n = scr->ViewPort.ColorMap->Count;
            if (n > 256) n = 256;
            GetRGB32(scr->ViewPort.ColorMap, 0, n, rgb);
            Permit();
            tputs("SCREEN "); tputq((const char *)scr->Title); tputs(" "); tputnum((LONG)n); tputs("\n");
            for (i = 0; i < n; i++) {
                tputs("P "); tputnum((LONG)i); tputs(" ");
                tputnum((LONG)(rgb[i * 3] >> 24)); tputs(" ");
                tputnum((LONG)(rgb[i * 3 + 1] >> 24)); tputs(" ");
                tputnum((LONG)(rgb[i * 3 + 2] >> 24)); tputs("\n");
            }
        } else { Permit(); tputs("SCREEN \"\" 0\n"); }
        send_text();
        return;
    }
    {
        volatile UWORD *cust = (volatile UWORD *)0xDFF000;
        struct SimpleSprite **ss;
        int i;
        tputs("GFX "); tputhex((ULONG)GfxBase);
        tputs(" lof "); tputhex((ULONG)GfxBase->LOFlist);
        tputs(" shf "); tputhex((ULONG)GfxBase->SHFlist);
        tputs(" view "); tputhex((ULONG)GfxBase->ActiView);
        tputs(" copinit "); tputhex((ULONG)GfxBase->copinit);
        tputs(" chiprev "); tputnum(GfxBase->ChipRevBits0);
        tputs(" display "); tputnum(GfxBase->DisplayFlags);
        tputs(" interlace "); tputnum(GfxBase->ActiView ? (GfxBase->ActiView->Modes & LACE) != 0 : 0);
        tputs("\n");
        tputs("REGS dmaconr "); tputhex(cust[0x002 / 2]);
        tputs(" vposr "); tputhex(cust[0x004 / 2]);
        tputs(" vhposr "); tputhex(cust[0x006 / 2]);
        tputs(" adkconr "); tputhex(cust[0x010 / 2]);
        tputs(" intenar "); tputhex(cust[0x01C / 2]);
        tputs(" intreqr "); tputhex(cust[0x01E / 2]);
        tputs(" deniseid "); tputhex(cust[0x07C / 2]);
        tputs("\n");
        ss = GfxBase->SimpleSprites;
        for (i = 0; i < 8; i++) {
            struct SimpleSprite *sp = ss ? ss[i] : NULL;
            tputs("SS "); tputnum(i); tputs(" "); tputhex((ULONG)sp);
            if (sp) {
                tputs(" "); tputnum(sp->x); tputs(" "); tputnum(sp->y);
                tputs(" "); tputnum(sp->height); tputs(" "); tputnum(sp->num);
                tputs(" "); tputhex((ULONG)sp->posctldata);
            }
            tputs("\n");
        }
        Forbid();
        scr = IntuitionBase->FirstScreen;
        if (scr) {
            tputs("FRONT "); tputq((const char *)scr->Title); tputs(" ");
            tputnum(scr->Width); tputs(" "); tputnum(scr->Height); tputs(" ");
            tputnum(scr->BitMap.Depth); tputs(" ");
            tputhex(GetVPModeID(&scr->ViewPort)); tputs("\n");
        }
        Permit();
    }
    send_text();
}

static void do_getfile(const UBYTE *p, UWORD plen)
{
    char  path[256];
    BPTR  fh;
    LONG  len;
    UBYTE hdr[9], iobuf[1024];

    if (plen > 255) plen = 255;
    memcpy(path, p, plen); path[plen] = 0;

    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (!fh) { send_file_status(-1); return; }
    Seek(fh, 0, OFFSET_END);
    len = Seek(fh, 0, OFFSET_BEGINNING);
    if (len < 0) len = 0;

    hdr[0] = RESP_FILE;
    hdr[1] = hdr[2] = hdr[3] = hdr[4] = 0;          /* status 0 = ok */
    hdr[5] = (UBYTE)(len >> 24); hdr[6] = (UBYTE)(len >> 16);
    hdr[7] = (UBYTE)(len >>  8); hdr[8] = (UBYTE)len;
    if (send_all(hdr, sizeof(hdr))) {
        LONG left = len;
        while (left > 0) {
            LONG want = (left > (LONG)sizeof(iobuf)) ? (LONG)sizeof(iobuf) : left;
            LONG n = Read(fh, iobuf, want);
            if (n <= 0) break;
            if (!send_all(iobuf, n)) break;
            left -= n;
        }
    }
    Close(fh);
}

/* A file is far bigger than the 1 KB command buffer, so PUTFILE STREAMS: the
 * caller hands over whatever data already arrived in the buffer, and we pull
 * the remainder straight off the socket. */
static void do_putfile(const UBYTE *p, UWORD plen,
                       const UBYTE *have, ULONG havelen, ULONG dlen)
{
    char  path[256];
    BPTR  fh;
    ULONG left;
    UBYTE iobuf[1024];
    BOOL  ok = TRUE;

    if (plen > 255) plen = 255;
    memcpy(path, p, plen); path[plen] = 0;

    fh = Open((STRPTR)path, MODE_NEWFILE);
    if (!fh) {
        /* still have to drain the payload or the stream desyncs */
        left = dlen - havelen;
        while (left > 0) {
            LONG want = (left > sizeof(iobuf)) ? (LONG)sizeof(iobuf) : (LONG)left;
            LONG n = recv(g_client, (APTR)iobuf, want, 0);
            if (n <= 0) break;
            left -= n;
        }
        send_file_status(-1);
        return;
    }

    if (havelen && Write(fh, (APTR)have, (LONG)havelen) != (LONG)havelen) ok = FALSE;

    left = dlen - havelen;
    while (left > 0) {
        LONG want = (left > sizeof(iobuf)) ? (LONG)sizeof(iobuf) : (LONG)left;
        LONG n = recv(g_client, (APTR)iobuf, want, 0);
        if (n <= 0) { ok = FALSE; break; }
        if (Write(fh, iobuf, n) != n) { ok = FALSE; break; }
        left -= n;
    }
    Close(fh);
    send_file_status(ok ? 0 : -2);
}

/* ---- flush filesystems before a reset --------------------------------------
 * ColdReboot() resets the machine INSTANTLY.  Any data still sitting in a
 * filesystem's dirty buffers is lost - which silently threw away every file
 * written shortly before a REBOOT (a library copied into LIBS: reverted to its
 * previous contents after the reset, costing a long debugging detour on
 * 2026-07-25).  Send ACTION_FLUSH to every mounted filesystem handler first.
 *
 * The handler ports are collected under the DosList lock and the packets sent
 * AFTER unlocking: DoPkt() waits for a reply, and blocking while holding the
 * DosList lock can deadlock against the handler itself. */
#define ACTION_FLUSH 27
#define MAX_FLUSH_PORTS 24

static void flush_all_filesystems(void)
{
    struct MsgPort *ports[MAX_FLUSH_PORTS];
    UWORD n = 0, i;
    struct DosList *dl;

    dl = LockDosList(LDF_DEVICES | LDF_READ);
    if (dl) {
        while ((dl = NextDosEntry(dl, LDF_DEVICES | LDF_READ)) != NULL) {
            if (dl->dol_Task && n < MAX_FLUSH_PORTS)
                ports[n++] = dl->dol_Task;
        }
        UnLockDosList(LDF_DEVICES | LDF_READ);
    }
    for (i = 0; i < n; i++)
        DoPkt(ports[i], ACTION_FLUSH, 0, 0, 0, 0, 0);
    Delay(25);   /* 0.5s: let drivers push their own write caches out */
}

/* ---- RELOAD: restart the harness in place, WITHOUT rebooting the machine ---
 * `REBOOT` calls ColdReboot(), and some machines do not survive a warm CPU
 * reset: the A2000 here lands on a grey screen and needs a power cycle (a
 * classic symptom on boxes whose accelerator/SCSI controller does not
 * reinitialise on reset). Rebooting merely to swap a binary was always
 * heavy-handed anyway, so RELOAD does the same job in place:
 *   1. apply a staged C:netharness.new (exactly what C:nhboot does at boot)
 *      WHILE STILL SERVING, so a failed copy leaves us alive to report it,
 *   2. free the listening port,
 *   3. launch the replacement and exit.
 * The incoming instance retries bind for 60s, which covers the handover, and
 * SO_REUSEADDR is already set. */

static BOOL g_reload = FALSE;
static void release_single(void);           /* v1.10, below with the port setup */

static BOOL file_exists(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    if (!l) return FALSE;
    UnLock(l);
    return TRUE;
}

/* Run a DOS command synchronously with output discarded; returns its rc. */
static LONG run_quiet(const char *cmd)
{
    BPTR in, out;
    LONG rc;
    in  = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    rc = SystemTags((STRPTR)cmd,
                    SYS_Input,    (Tag)in,
                    SYS_Output,   (Tag)out,
                    NP_WindowPtr, (Tag)-1L,
                    TAG_DONE);
    /* this dos.library does not close SYS_Input/SYS_Output for us */
    if (out) Close(out);
    if (in)  Close(in);
    return rc;
}

/* v1.10: the binary we were started from ("WorkBench:netharness" on the
 * WinUAE machines, "DH0:TestSuite/netharness" on the A1200, ...), so RELOAD
 * updates and restarts THAT file, on OUR port.  It used to hard-code
 * C:netharness and no port: on a harness serving 7801 next to one on 7800 the
 * replacement would have tried 7800 and never come back. */
static char g_prog[160];

static const char *own_path(void)
{
    if (!g_prog[0]) {
        if (!GetProgramName((STRPTR)g_prog, sizeof(g_prog)) || !g_prog[0])
            strcpy(g_prog, BINARY_PATH);
    }
    return g_prog;
}

static void do_reload(void)
{
    UBYTE hdr[2];
    char  newf[180], cmd[400];
    const char *prog = own_path();

    /* 1. apply a staged <prog>.new while we are still able to answer. */
    sprintf(newf, "%s.new", prog);
    if (file_exists(newf)) {
        sprintf(cmd, "C:Copy \"%s\" \"%s\" CLONE", newf, prog);
        if (run_quiet(cmd) != 0) {
            nh_log("reload: copy of .new FAILED, staying on the old build", 0);
            hdr[0] = RESP_ACK; hdr[1] = 0;      /* 0 = refused, still running */
            send_all(hdr, 2);
            return;
        }
        sprintf(cmd, "C:Delete \"%s\" QUIET", newf);
        run_quiet(cmd);
        sprintf(cmd, "C:Protect \"%s\" +e", prog);
        run_quiet(cmd);
        nh_log("reload: applied staged update", 0);
    }

    hdr[0] = RESP_ACK; hdr[1] = 1;              /* 1 = reloading now */
    send_all(hdr, 2);

    /* 2. free the port before the replacement tries to bind. */
    if (g_client >= 0) { CloseSocket(g_client); g_client = -1; }
    if (g_listen >= 0) { CloseSocket(g_listen); g_listen = -1; }

    /* 3. hand off. `run` returns immediately, so this does not block us.
       The single-instance port goes first, or the replacement would exit. */
    release_single();
    sprintf(cmd, "run >NIL: \"%s\" %lu", prog, (unsigned long)g_port);
    run_quiet(cmd);
    nh_log("reload: handed off, exiting", 0);
    g_reload = TRUE;
}

/* ---- command stream reassembly -------------------------------------------
 * TCP is a byte stream: commands can arrive split across, or several per,
 * recv().  Accumulate and parse out complete commands - same pattern (and
 * same hard-won reason) as the A314 harness. */

#define CMDBUF_SIZE 1024
static UBYTE cmdbuf[CMDBUF_SIZE];
static WORD  cmdbuf_len = 0;

/* Returns bytes consumed for one complete command, 0 if incomplete, or -1 for
 * a command that can never fit in cmdbuf.  Lengths are checked as LONG: a
 * 16-bit length near 65535 cast to WORD goes negative, which used to pass the
 * "complete?" test and walk the parser backwards out of cmdbuf.  An oversized
 * command drops the client - its payload would otherwise be parsed as
 * commands once it arrived. */
static WORD dispatch_one(const UBYTE *b, WORD avail)
{
    switch (b[0]) {
        case CMD_MOUSE_MOVE:
            if (avail < 5) return 0;
            {
                WORD dx = (WORD)((b[1] << 8) | b[2]);
                WORD dy = (WORD)((b[3] << 8) | b[4]);
                do_mouse_move(dx, dy);
            }
            send_ack();
            return 5;
        case CMD_MOUSE_BUTTON:
            if (avail < 3) return 0;
            do_mouse_button(b[1], b[2]);
            send_ack();
            return 3;
        case CMD_KEY:
            if (avail < 3) return 0;
            do_key(b[1], b[2]);
            send_ack();
            return 3;
        case CMD_HOME_MOUSE:
            do_home_mouse();
            send_ack();
            return 1;
        case CMD_RESET_INPUT:
            do_reset_input();
            send_ack();
            return 1;
        case CMD_SCREENSHOT:
            do_screenshot_region(0, 0, 0, 0);   /* 0 w/h = whole screen */
            return 1;
        case CMD_SHOT_REGION:
            if (avail < 9) return 0;
            do_screenshot_region((WORD)((b[1] << 8) | b[2]), (WORD)((b[3] << 8) | b[4]),
                                 (WORD)((b[5] << 8) | b[6]), (WORD)((b[7] << 8) | b[8]));
            return 9;
        case CMD_POINTER:
            do_pointer();
            return 1;
        case CMD_UITREE:
            do_uitree();
            return 1;
        case CMD_MENUS:
            do_menus();
            return 1;
        case CMD_SCREENS:
            do_screens();
            return 1;
        case CMD_REGION_SUM:
            if (avail < 9) return 0;
            do_region_sum((WORD)((b[1] << 8) | b[2]), (WORD)((b[3] << 8) | b[4]),
                          (WORD)((b[5] << 8) | b[6]), (WORD)((b[7] << 8) | b[8]));
            return 9;
        case CMD_GETFILE:
            if (avail < 3) return 0;
            {
                UWORD plen = (UWORD)((b[1] << 8) | b[2]);
                if (3L + plen > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 3L + plen) return 0;
                do_getfile(b + 3, plen);
                return (WORD)(3 + plen);
            }
        case CMD_PUTFILE:
            if (avail < 3) return 0;
            {
                UWORD plen = (UWORD)((b[1] << 8) | b[2]);
                ULONG dlen, have;
                WORD  hdrlen;
                if (3L + plen + 4 > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 3L + plen + 4) return 0;
                hdrlen = (WORD)(3 + plen + 4);
                dlen = ((ULONG)b[3 + plen] << 24) | ((ULONG)b[4 + plen] << 16) |
                       ((ULONG)b[5 + plen] << 8)  |  (ULONG)b[6 + plen];
                /* hand over what's buffered; do_putfile pulls the rest itself */
                have = (ULONG)(avail - hdrlen);
                if (have > dlen) have = dlen;
                do_putfile(b + 3, plen, b + hdrlen, have, dlen);
                return (WORD)(hdrlen + have);
            }
        case CMD_REBOOT:
            flush_all_filesystems();   /* MUST precede ColdReboot - see below */
            ColdReboot();
            return 1;   /* unreachable */
        case CMD_EXEC:
            if (avail < 3) return 0;
            {
                UWORD clen = (UWORD)((b[1] << 8) | b[2]);
                if (3L + clen > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 3L + clen) return 0;
                do_exec(b + 3, clen, EXEC_DEFAULT_SECS, 0);
                return (WORD)(3 + clen);
            }
        case CMD_EXEC_T:
            if (avail < 5) return 0;
            {
                UWORD secs = (UWORD)((b[1] << 8) | b[2]);
                UWORD clen = (UWORD)((b[3] << 8) | b[4]);
                if (5L + clen > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 5L + clen) return 0;
                do_exec(b + 5, clen, secs, 0);
                return (WORD)(5 + clen);
            }
        case CMD_EXEC_P:
            if (avail < 6) return 0;
            {
                UWORD secs = (UWORD)((b[2] << 8) | b[3]);
                UWORD clen = (UWORD)((b[4] << 8) | b[5]);
                if (6L + clen > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 6L + clen) return 0;
                do_exec(b + 6, clen, secs, (BYTE)b[1]);
                return (WORD)(6 + clen);
            }
        case CMD_HELLO:
            do_hello();
            return 1;
        case CMD_PEEK:
            if (avail < 7) return 0;
            do_peek(((ULONG)b[1] << 24) | ((ULONG)b[2] << 16) | ((ULONG)b[3] << 8) | b[4],
                    ((ULONG)b[5] << 8) | b[6]);
            return 7;
        case CMD_POKE:
            if (avail < 7) return 0;
            {
                ULONG addr = ((ULONG)b[1] << 24) | ((ULONG)b[2] << 16) | ((ULONG)b[3] << 8) | b[4];
                UWORD dlen = (UWORD)((b[5] << 8) | b[6]);
                if (7L + dlen > CMDBUF_SIZE) return -1;
                if ((LONG)avail < 7L + dlen) return 0;
                do_poke(addr, b + 7, dlen);
                return (WORD)(7 + dlen);
            }
        case CMD_TASKS:
            do_tasks();
            return 1;
        case CMD_CRASH:
            if (avail < 2) return 0;
            do_crash(b[1]);
            return 2;
        case CMD_GFX:
            if (avail < 2) return 0;
            do_gfx(b[1]);
            return 2;
        case CMD_LEAK:
            if (avail < 3) return 0;
            if ((LONG)avail < 3L + b[2]) return 0;
            do_leak(b[1], b + 3, b[2]);
            return (WORD)(3 + b[2]);
        case CMD_LIBS:
            if (avail < 2) return 0;
            do_libs(b[1]);
            return 2;
        case CMD_PING:
            send_ack();
            return 1;
        case CMD_RELOAD:
            do_reload();
            return 1;
        default:
            /* Unknown byte: drop and resync rather than jam the stream. */
            return 1;
    }
}

/* ---- TCP server bring-up -------------------------------------------------
 * Retried from scratch each round: on a cold boot this may run before
 * Roadshow's interfaces are up (OpenLibrary starts the stack, but bind can
 * still fail early).  v1.7: retries FOREVER - 2s apart for the first minute,
 * then every 10s - so the harness self-connects whenever the network path
 * eventually appears (a314 Pi finishing its own boot, WiFi rejoin, stack
 * restart) instead of giving up after 60s and needing a manual run.
 * CTRL-C still aborts the wait. */

#define BRINGUP_FAST_ATTEMPTS  30
#define BRINGUP_FAST_DELAY     100     /* Delay() ticks: 2s */
#define BRINGUP_SLOW_DELAY     500     /* Delay() ticks: 10s */


/* ---- v1.10: one harness per port ------------------------------------------
 * A machine that starts the harness twice (the A1200's User-Startup had two
 * lines) used to keep the second copy alive forever, retrying bind every 10s.
 * A running harness now owns a public port "NetHarness.<tcp port>"; a new one
 * that finds it - and finds its owner still alive - exits at once.  RELOAD
 * gives the port up before it launches the replacement, and a port left by a
 * crashed instance (owner gone) is taken over. */
static struct MsgPort *g_single = NULL;
static char g_single_name[24];

static BOOL task_alive(struct Task *t)
{
    struct Node *n;
    BOOL found = FALSE;
    if (!t) return FALSE;
    Disable();                                /* the lists change in interrupts */
    if ((struct Task *)SysBase->ThisTask == t) found = TRUE;
    for (n = SysBase->TaskReady.lh_Head; !found && n->ln_Succ; n = n->ln_Succ)
        if ((struct Task *)n == t) found = TRUE;
    for (n = SysBase->TaskWait.lh_Head; !found && n->ln_Succ; n = n->ln_Succ)
        if ((struct Task *)n == t) found = TRUE;
    Enable();
    return found;
}

static BOOL claim_single(void)
{
    struct MsgPort *old;
    sprintf(g_single_name, "NetHarness.%lu", (unsigned long)g_port);
    g_single = CreateMsgPort();
    if (!g_single) return TRUE;               /* can't tell - run anyway */
    g_single->mp_Node.ln_Name = g_single_name;
    g_single->mp_Node.ln_Pri  = 0;
    Forbid();
    old = FindPort((STRPTR)g_single_name);
    if (old && task_alive((struct Task *)old->mp_SigTask)) {
        Permit();
        DeleteMsgPort(g_single);
        g_single = NULL;
        return FALSE;
    }
    if (old) RemPort(old);                    /* left behind by a crashed instance */
    AddPort(g_single);
    Permit();
    return TRUE;
}

static void release_single(void)
{
    if (!g_single) return;
    RemPort(g_single);
    DeleteMsgPort(g_single);
    g_single = NULL;
}

static BOOL server_up(void)
{
    volatile UBYTE sabuf[16];   /* raw sockaddr_in - see the note below */
    LONG one = 1;
    UWORD i;

    if (!SocketBase) {
        SocketBase = OpenLibrary((STRPTR)"bsdsocket.library", 4);
        if (!SocketBase) return FALSE;
    }

    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen < 0) return FALSE;

    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, (APTR)&one, sizeof(one));

    /* Build the sockaddr as VOLATILE BYTES rather than struct fields: at -O2
     * this compiler can merge the adjacent 16-bit stores of sin_family and
     * sin_port into one 32-bit store and drop the family, leaving a sockaddr
     * the stack rejects with EAFNOSUPPORT.  Layout is family(2) port(2)
     * addr(4), big-endian throughout on 68k; addr 0 = INADDR_ANY. */
    for (i = 0; i < 16; i++) sabuf[i] = 0;
    sabuf[1] = AF_INET;
    sabuf[2] = (UBYTE)(g_port >> 8);
    sabuf[3] = (UBYTE)g_port;

    if (bind(g_listen, (struct sockaddr *)sabuf, 16) < 0 ||
        listen(g_listen, 1) < 0) {
        CloseSocket(g_listen);
        g_listen = -1;
        return FALSE;
    }
    return TRUE;
}

/* ---- main ----------------------------------------------------------------- */

int main(int argc, char **argv)
{
    UBYTE readbuf[512];
    LONG  n, idle_secs = 0;
    int   i;
    LONG  old_priority;

    /* Optional port argument. Running a NEW build on a spare port next to the
     * live one is the safe way to test changes: never hot-swap the harness
     * that is currently carrying your only remote control. */
    if (argc > 1 && argv[1]) {
        UWORD p = 0;
        const char *s = argv[1];
        while (*s >= '0' && *s <= '9') p = (UWORD)(p * 10 + (*s++ - '0'));
        if (p) g_port = p;
    }

    if (!claim_single()) {
        printf("netharness: another netharness already serves port %lu - exiting\n", (unsigned long)g_port);
        return 5;
    }
    {
        struct DateStamp ds;
        DateStamp(&ds);                       /* job numbers differ across restarts */
        g_jobno = (ULONG)ds.ds_Minute * 3000UL + (ULONG)ds.ds_Tick;
    }
    run_quiet("C:Delete T:netharness.out.#? QUIET");   /* leftovers of abandoned jobs */
    own_path();                               /* remember where we were started from */

    /* Modest boost: stay responsive above busy apps, but EXEC children are
     * explicitly started at 0 so they can't be starved by us either. */
    old_priority = SetTaskPri(FindTask(NULL), 20);

    /* pr_WindowPtr = -1: make DOS FAIL instead of putting up a requester.
     * Without this, any command touching a missing volume ("Please insert
     * volume NAS: in any drive") blocks forever inside our synchronous
     * System() call - and because this harness is single-threaded, that
     * wedges the ENTIRE remote channel with no way to click the requester
     * away (hit for real on 2026-07-25; needed a human at the machine).
     * EXEC children inherit this. */
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1L;

    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 37);
    GfxBase       = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 37);
    if (!IntuitionBase || !GfxBase) {
        printf("netharness: failed to open intuition/graphics\n");
        goto cleanup_libs;
    }

    if (!input_open()) {
        printf("netharness: failed to open input.device\n");
        goto cleanup_libs;
    }

bring_up:
    for (i = 0; ; i++) {
        if (server_up()) break;
        if (CheckSignal(SIGBREAKF_CTRL_C)) {
            printf("netharness: CTRL-C while waiting for the network - exiting\n");
            nh_log("CTRL-C during bring-up wait", 0);
            goto cleanup_input;
        }
        if (i == BRINGUP_FAST_ATTEMPTS) {
            printf("netharness: network not up yet - will keep retrying every 10s\n");
            nh_log("bind still failing - entering slow retry, errno",
                   SocketBase ? Errno() : -1);
        }
        Delay(i < BRINGUP_FAST_ATTEMPTS ? BRINGUP_FAST_DELAY : BRINGUP_SLOW_DELAY);
    }
    printf("netharness: listening on port %d\n", (int)g_port);
    nh_log("netharness " NH_VERSION " listening on port", (LONG)g_port);
    g_stack_lost = 0;

    for (;;) {
        UBYTE peer[16];
        socklen_t peerlen = (socklen_t)sizeof(peer);
        /* Real addr buffer, not NULL: WinUAE's bsdsocket_emu tolerates
         * accept(s,NULL,NULL) but a real stack may EFAULT on it.  And on ANY
         * accept failure, sleep before retrying — a tight retry loop at our
         * boosted priority would busy-lock the whole machine. */
        if (g_reload) break;          /* handed off: do not accept() a closed fd */
        /* A stray instance used to be unkillable: blocked in accept()/Delay()
         * it never noticed a Shell `break`, so it had to be rebooted away.
         * Check the break signal on every pass round the accept loop. */
        if (CheckSignal(SIGBREAKF_CTRL_C)) {
            nh_log("CTRL-C: exiting", 0);
            break;
        }
        /* Block on the socket AND the break signal, never on accept() alone -
         * see wait_readable(): a blocking accept() here is what made
         * NetShutdown time out and defer its teardown. */
        {
            WORD w = wait_readable(g_listen);
            if (w == -2) break;         /* stack gone: start over below */
            if (w < 0) { nh_log("shutdown requested: exiting", 0); g_shutdown = 1; break; }
            if (w == 0) continue;       /* nothing pending - re-check signals */
        }
        g_client = accept(g_listen, (struct sockaddr *)peer, &peerlen);
        if (g_client < 0) {
            LONG e = Errno();
            nh_log("accept failed, errno", e);
            if (stack_gone(e)) { g_stack_lost = 1; break; }
            if (CheckSignal(SIGBREAKF_CTRL_C)) { nh_log("CTRL-C: exiting", 0); break; }
            Delay(50);   /* 1s */
            continue;
        }
        /* peer is a BSD sockaddr_in: len(1) family(1) port(2) addr(4) */
        if (!peer_allowed(peer + 4)) {
            char why[80];
            sprintf(why, "rejected %lu.%lu.%lu.%lu (not in ENV:" ALLOW_VAR "), port",
                    (unsigned long)peer[4], (unsigned long)peer[5], (unsigned long)peer[6], (unsigned long)peer[7]);
            nh_log(why, (LONG)g_port);
            CloseSocket(g_client);
            g_client = -1;
            continue;
        }
        nh_log("client connected, fd", g_client);
        cmdbuf_len = 0;
        g_client_dead = 0;

        idle_secs = 0;
        for (;;) {
            /* Same reasoning as the accept() above: a blocking recv() would
             * hold bsdsocket open across a shutdown request. */
            {
                WORD w = wait_readable(g_client);
                if (w == -2) break;     /* stack gone */
                if (w < 0) { nh_log("shutdown requested: dropping client", 0); g_shutdown = 1; break; }
                if (w == 0) {
                    /* 1.19: a connection the stack reset under us never turns
                     * readable, and we serve ONE client: the harness was deaf
                     * for the whole idle limit (A500, PrismNet, 2026-12-11).
                     * A failed send drops the client at once, and a silent
                     * client gives way to a new connection. */
                    if (g_client_dead) { nh_log("send failed: dropping client", 0); break; }
                    if (idle_secs + 1 >= CLIENT_YIELD_SECS && listen_pending()) {
                        nh_log("new client waiting: dropping the silent one after s", idle_secs + 1);
                        break;
                    }
                    /* idle-client reaper: a controller that died without a
                     * FIN (link drop) would otherwise hold this slot forever
                     * - and the harness serves ONE client at a time */
                    if (++idle_secs >= CLIENT_IDLE_SECS) {
                        nh_log("client idle too long, dropping", idle_secs);
                        break;
                    }
                    continue;   /* idle - keep waiting */
                }
                idle_secs = 0;
            }
            /* only take what fits: the unparsed tail is always one partial
             * command (<= CMDBUF_SIZE), so a legit stream can't overflow */
            {
                LONG room = CMDBUF_SIZE - cmdbuf_len;
                if (room > (LONG)sizeof(readbuf)) room = sizeof(readbuf);
                n = recv(g_client, (APTR)readbuf, room, 0);
            }
            if (n < 0 && stack_gone(Errno())) { g_stack_lost = 1; break; }
            if (n <= 0) break;    /* client gone */
            if (g_reload) break;  /* handed off to the replacement */

            if (cmdbuf_len + n > CMDBUF_SIZE) {
                /* every valid command fits, so this is garbage or hostile;
                 * resyncing mid-stream could run payload bytes as commands */
                nh_log("command buffer overflow, dropping client", cmdbuf_len + n);
                break;
            }
            memcpy(cmdbuf + cmdbuf_len, readbuf, n);
            cmdbuf_len += (WORD)n;

            {
                WORD pos = 0, consumed = 0;
                while (pos < cmdbuf_len) {
                    consumed = dispatch_one(cmdbuf + pos, cmdbuf_len - pos);
                    if (consumed <= 0) break;
                    pos += consumed;
                }
                if (consumed < 0) {
                    nh_log("oversized command, dropping client", cmdbuf[pos]);
                    break;
                }
                if (pos > 0) {
                    WORD remaining = cmdbuf_len - pos;
                    if (remaining > 0) memmove(cmdbuf, cmdbuf + pos, remaining);
                    cmdbuf_len = remaining;
                }
            }
        }

        if (g_client >= 0) CloseSocket(g_client);
        g_client = -1;
        if (g_reload) break;          /* replacement is taking over; exit */
        if (g_shutdown) break;        /* stack going away; release it promptly */
        if (g_stack_lost) break;
        /* loop back to accept() for the next controller connection */
    }

    /* 1.13: the stack died under us - let go of it completely and wait for
     * it to come back, exactly as at boot. */
    if (g_stack_lost && !g_reload && !g_shutdown) {
        printf("netharness: network stack lost - waiting for it to come back\n");
        nh_log("network stack lost, errno", SocketBase ? Errno() : -1);
        if (g_client >= 0) { CloseSocket(g_client); g_client = -1; }
        if (g_listen >= 0) { CloseSocket(g_listen); g_listen = -1; }
        if (SocketBase) { CloseLibrary(SocketBase); SocketBase = NULL; }
        Delay(BRINGUP_FAST_DELAY);
        goto bring_up;
    }

    /* not reached in normal operation */
cleanup_input:
    input_close();
cleanup_libs:
    /* Release the listening socket BEFORE the library, so a NetShutdown that is
     * waiting on us can proceed the moment we exit. (Not on the RELOAD path -
     * there the replacement instance inherits the fd.) */
    if (!g_reload && g_listen >= 0) { CloseSocket(g_listen); g_listen = -1; }
    if (SocketBase)    CloseLibrary(SocketBase);
    if (GfxBase)       CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    release_single();
    SetTaskPri(FindTask(NULL), old_priority);
    return 0;
}
