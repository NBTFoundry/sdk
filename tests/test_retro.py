# SPDX-License-Identifier: MPL-2.0
"""The libretro host (libnbt-retro) with tests/fake_core.c, under Xvfb: the
game list from the files folder, the pad's bindings by family, the pause
menu from a pad and from the iDrive controller, save states, battery saves,
the settings feeding core variables, disc swaps, the system folder and
--game."""

import os
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import tempfile
import time
import unittest

BUILD_DIR = os.environ.get(
    "NBT_SDK_BUILD_DIR", os.path.join(os.path.dirname(__file__), "..", "build")
)
APP = os.path.join(BUILD_DIR, "nbt-retro-fake")

SOUTH, EAST, VIEW, MENU, UP, DOWN = 1 << 0, 1 << 1, 1 << 6, 1 << 7, 1 << 11, 1 << 12
PUSH, BACK = 1 << 0, 1 << 2
XBOX, DUALSHOCK4 = 1, 2


def xvfb():
    r, w = os.pipe()
    proc = subprocess.Popen(
        ["Xvfb", "-displayfd", str(w), "-screen", "0", "1280x480x24", "-nolisten", "tcp"],
        pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    number = b""
    while not number.endswith(b"\n"):
        ready, _, _ = select.select([r], [], [], 10)
        chunk = os.read(r, 1) if ready else b""
        if not chunk:
            break
        number += chunk
    os.close(r)
    return proc, ":" + number.decode().strip()


class App:
    """The application with its stdout (the fake core's events) read by line."""

    def __init__(self, env, pass_fds, args=(), page=None):
        full = {k: v for k, v in os.environ.items() if not k.startswith("NBT_")}
        full.update(env)
        command = [APP, *args]
        if page is not None:  # the phone page's file as descriptor 11
            full["NBT_TEST_PAGE"] = page
            command = ["bash", "-c", 'exec "$0" "$@" 11<>"$NBT_TEST_PAGE"', *command]
        self.proc = subprocess.Popen(command, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, env=full, pass_fds=pass_fds)
        self.lines, self.buf = [], b""

    def wait(self, pattern, timeout=8.0):
        regex, deadline = re.compile(pattern), time.monotonic() + timeout
        while True:
            while b"\n" in self.buf:
                raw, self.buf = self.buf.split(b"\n", 1)
                self.lines.append(raw.decode())
            for i, line in enumerate(self.lines):
                if regex.search(line):
                    del self.lines[: i + 1]
                    return line
            if self.proc.stdout.closed:  # after stop(): only what it printed
                raise AssertionError(f"no line matching {pattern!r}; saw {self.lines!r}")
            fd = self.proc.stdout.fileno()
            left = deadline - time.monotonic()
            ready, _, _ = select.select([fd], [], [], max(0.0, left)) if left > 0 else ([], [], [])
            chunk = os.read(fd, 4096) if ready else b""
            if not chunk:
                raise AssertionError(f"no line matching {pattern!r}; saw {self.lines!r}")
            self.buf += chunk

    def stop(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
        out, err = self.proc.communicate(timeout=10)
        self.buf += out
        self.stderr = err.decode()
        return self.proc.returncode


@unittest.skipUnless(os.access(APP, os.X_OK), f"{APP} not built")
@unittest.skipUnless(shutil.which("Xvfb"), "Xvfb not installed")
class RetroHostTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="nbt-retro-")
        self.files = os.path.join(self.tmp, "files")
        self.data = os.path.join(self.tmp, "data")
        os.mkdir(self.files, 0o700)
        os.mkdir(self.data, 0o700)
        for name, data in (("Alpha.fake", b"ROMDATA"), ("Beta.FK", b"B"), ("notes.txt", b"x")):
            with open(os.path.join(self.files, name), "wb") as f:
                f.write(data)
        self.x, self.display = xvfb()
        self.pad_app, self.pad = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.knob_app, self.knob = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.seq = {"pad": 0, "knob": 0}
        self.rotation = 0

    def tearDown(self):
        for s in (self.pad_app, self.pad, self.knob_app, self.knob):
            s.close()
        self.x.terminate()
        self.x.wait(timeout=5)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def start(self, *args, page=None, extra_fds=(), **settings):
        env = {
            "NBT_LAUNCH": "user", "DISPLAY": self.display, "LIBGL_ALWAYS_SOFTWARE": "1",
            "NBT_NO_AUDIO": "1", "NBT_FILES_DIR": self.files, "NBT_DATA_DIR": self.data,
            "NBT_BRIDGE_CAPS": "controller,gamepad",
            "NBT_GAMEPAD_FD": str(self.pad_app.fileno()),
            "NBT_CONTROLLER_FD": str(self.knob_app.fileno()),
        }
        env.update({k: v for k, v in settings.items() if k.startswith("NBT_TEST_")})
        env.update({"NBT_SETTING_" + k.upper(): v for k, v in settings.items()
                    if not k.startswith("NBT_TEST_")})
        if page is not None:
            env.update({"NBT_COMPANION_FD": "11", "NBT_COMPANION_EVENTS": page + ".events"})
        app = App(env, (self.pad_app.fileno(), self.knob_app.fileno(), *extra_fds), args, page)
        app.wait(r"^init$")
        return app

    def page_events(self, page, *events):
        """The phone's taps, as NBT Manager's worker writes them (all so far)."""
        self.phone = getattr(self, "phone", [])
        for event, value in events:
            self.phone.append(f"{len(self.phone) + 1}\t{event}\t{value}\n")
        with open(page + ".events.new", "w") as f:
            f.write("".join(self.phone[-16:]))
        os.rename(page + ".events.new", page + ".events")

    def wait_page(self, page, text, timeout=8.0):
        deadline = time.monotonic() + timeout
        while True:
            with open(page) as f:
                shown = f.read()
            if text in shown:
                return shown
            if time.monotonic() > deadline:
                raise AssertionError(f"{text!r} not on the page:\n{shown}")
            time.sleep(0.05)

    def test_the_phone_page_starts_pauses_saves_and_closes_a_game(self):
        page = os.path.join(self.tmp, "page")
        open(page, "w").close()
        app = self.start(page=page)
        shown = self.wait_page(page, "list\tgames\tGames\t2\t0\t0\tAlpha.fake\t1\tBeta.FK\n")
        self.assertIn("text\tChoose a game.\n", shown)
        self.assertNotIn("button\tpause", shown)
        self.page_events(page, ("games", "1"))
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Beta.FK size=1"), line)
        self.wait_page(page, "text\tPlaying: Beta.FK\n")
        self.page_events(page, ("pause", ""))
        self.wait_page(page, "button\tresume\tResume\n")
        self.page_events(page, ("slot", "3"), ("save", ""))
        app.wait(r"^serialize$")
        shown = self.wait_page(page, "text\tState saved in slot 3\n")  # written by then
        self.assertTrue(os.path.isfile(os.path.join(self.data, "states", "Beta.FK.state3")))
        self.assertIn("button\tsave\tSave state (slot 3)\n", shown)
        self.assertIn("choice\tslot\tSlot\t3\t1,2,3,4\n", shown)
        self.page_events(page, ("load", ""), ("reset", ""), ("resume", ""))
        app.wait(r"^unserialize frame=\d+$")
        app.wait(r"^reset$")
        self.wait_page(page, "button\tpause\tPause\n")
        self.page_events(page, ("close", ""))
        app.wait(r"^unload$")
        self.wait_page(page, "text\tChoose a game.\n")
        self.page_events(page, ("games", "7"), ("games", "@5"), ("reset", ""))  # none of them apply
        time.sleep(1.0)
        self.assertIn("\tGames\t2\t0\t", self.wait_page(page, "list\tgames"))
        self.assertEqual(app.stop(), 0, app.stderr)
        self.assertEqual([l for l in app.lines if l.startswith(("load ", "reset"))], [])

    def test_the_phone_pages_through_a_long_game_list(self):
        for i in range(120):
            with open(os.path.join(self.files, f"Game {i:03}.fake"), "wb") as f:
                f.write(b"G")
        page = os.path.join(self.tmp, "page")
        open(page, "w").close()
        app = self.start(page=page)
        first = self.wait_page(page, "list\tgames\tGames\t122\t0\t0\tAlpha.fake\t")
        rows = first.split("list\t", 1)[1].rstrip("\n").split("\t")[4:]
        self.assertEqual(len(rows) // 2, 50)
        self.page_events(page, ("games", "@100"))
        shown = self.wait_page(page, "\tGames\t122\t100\t100\t")
        rows = shown.split("list\t", 1)[1].split("\n", 1)[0].split("\t")[4:]
        self.assertEqual(rows[:2], ["100", "Game 098.fake"])
        self.assertEqual(len(rows) // 2, 22)
        self.page_events(page, ("games", "121"))
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Game 119.fake size=1"), line)
        self.assertEqual(app.stop(), 0, app.stderr)

    def press(self, buttons=0, family=XBOX, hold=0.12, pad=1, connected=1):
        """Pad `pad`'s state (byte 1 numbers the pad: bridge 1.23)."""
        key = "pad" if pad == 1 else f"pad{pad}"
        self.seq[key] = self.seq.get(key, 0) + 1
        self.pad.send(struct.pack("<BBBBIIhhhhHH", 1, pad, connected,
                                  family if connected else 0, self.seq[key],
                                  buttons if connected else 0, 0, 0, 0, 0, 0, 0))
        time.sleep(hold)

    def both(self, first=0, second=0, connected=1):
        """Player 1's Xbox pad and player 2's DualShock 4, each sending its state."""
        self.press(first, XBOX, hold=0.02)
        self.press(second, DUALSHOCK4, pad=2, connected=connected)

    def test_a_second_pad_plays_port_1_by_its_own_family(self):
        app = self.start()
        self.both()
        self.both(SOUTH)
        self.both()
        app.wait(r"^load ")
        # (The first frames may still see the south press that chose the game.)
        # Mixed pads: the DualShock 4's Circle is the SNES pad's A, on port 1 only.
        self.both(0, EAST)
        app.wait(r"^input2 mask=0100$")
        self.both()
        app.wait(r"^input2 mask=0000$")
        # Player 1's B (east) on port 0.
        self.both(EAST)
        app.wait(r"^input mask=0100$")
        self.both()
        app.wait(r"^input mask=0000$")
        # Player 2's Share + Options opens the pause menu, and moves it: down,
        # then save a state.
        self.both(0, VIEW | MENU)
        self.both()
        self.both(0, DOWN)
        self.both()
        self.both(0, SOUTH)
        self.both()
        app.wait(r"^serialize$")
        # The second pad unplugged.
        self.both(connected=0)
        self.both(connected=0)
        self.assertEqual(app.stop(), 0)
        self.assertIn("Gamepad 2 connected: DualShock 4", app.stderr)
        self.assertIn("Gamepad 2 unplugged", app.stderr)

    def knob_state(self, keys=0, turn=0, hold=0.12):
        self.seq["knob"] += 1
        self.rotation += turn
        self.knob.send(struct.pack("<BBBBIIi", 0x43, 1, 1, 0, self.seq["knob"], keys, self.rotation))
        time.sleep(hold)

    def screen(self):
        """The Xvfb screen's pixels (xwd's dump after its header)."""
        dump = subprocess.run(["xwd", "-root", "-silent", "-display", self.display],
                              check=True, stdout=subprocess.PIPE).stdout
        header_size, = struct.unpack(">I", dump[:4])
        ncolors, = struct.unpack(">I", dump[76:80])
        return dump[header_size + 12 * ncolors:]

    # CI installs xwd (x11-apps): there, this test never skips.
    @unittest.skipUnless(shutil.which("xwd") or os.environ.get("CI"), "xwd not installed")
    def test_the_menu_cursor_arrives_without_more_input(self):
        # The cursor slides to the row a move focused (SDK 0.18.0's motion):
        # the menus are drawn until it has arrived, not up to half a second
        # later, nor only at the next move.
        app = self.start()
        self.knob_state(0, hold=1.0)  # the list shown, at rest
        rest = self.screen()
        moved = time.monotonic()
        self.knob_state(0, turn=1, hold=0.0)
        time.sleep(max(0.0, moved + 0.35 - time.monotonic()))
        soon = self.screen()
        time.sleep(max(0.0, moved + 1.35 - time.monotonic()))
        later = self.screen()
        self.assertNotEqual(rest, later)  # the move was made
        self.assertTrue(soon == later, "the cursor was still on its way after 0.35 s")
        self.assertEqual(app.stop(), 0, app.stderr)

    def test_a_game_is_played_saved_and_resumed(self):
        app = self.start(region="pal")
        # The list: the core's extensions in any case, by name; south chooses.
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Alpha.fake size=7"), line)
        # BIOS files are looked for in the files folder (system_in_files).
        self.assertEqual(app.wait(r"^system "), "system " + self.files)
        app.wait(r"^option core_region=PAL$")
        app.wait(r"^input mask=0000$")
        # An Xbox pad by position: east (B) is the SNES pad's A.
        self.press(EAST)
        app.wait(r"^input mask=0100$")
        self.press(0)
        app.wait(r"^input mask=0000$")
        # A DualShock 4 the same: Circle is A.
        self.press(0, DUALSHOCK4)
        self.press(EAST, DUALSHOCK4)
        app.wait(r"^input mask=0100$")
        self.press(0, DUALSHOCK4)
        # View + Menu: the pause menu; down, then save a state.
        self.press(VIEW | MENU)
        self.press(0)
        self.press(DOWN)
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        app.wait(r"^serialize$")
        state = os.path.join(self.data, "states", "Alpha.fake.state1")
        self.assertTrue(os.path.isfile(state))
        # The iDrive controller: a BACK hold opens the menu, two detents to
        # Load state, a push loads it.
        self.knob_state(0)
        self.knob_state(BACK, hold=0.9)
        self.knob_state(0)
        self.knob_state(0, turn=2)
        self.knob_state(PUSH)
        self.knob_state(0)
        app.wait(r"^unserialize frame=\d+$")
        self.assertEqual(app.stop(), 0)
        app.wait(r"^unload$")
        app.wait(r"^deinit$")
        save = os.path.join(self.data, "saves", "Alpha.fake.srm")
        self.assertEqual(os.path.getsize(save), 8192)
        with open(os.path.join(self.data, "last-game"), "rb") as f:
            self.assertEqual(f.read(), b"Alpha.fake")
        self.assertIn("DualShock 4 connected", app.stderr)

    def test_discs_are_swapped_from_the_pause_menu(self):
        with open(os.path.join(self.files, "Two.fake"), "wb") as f:
            f.write(b"DISCS")
        app = self.start("--game", "Two.fake")
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Two.fake size=5"), line)
        app.wait(r"^input mask=0000$")
        # The menu: Resume, Save, Load, Slot, then the disc row.
        self.press(0)
        self.press(VIEW | MENU)
        self.press(0)
        for _ in range(4):
            self.press(DOWN)
            self.press(0)
        self.press(SOUTH)
        self.press(0)
        app.wait(r"^disc eject=1$")
        app.wait(r"^disc index=1$")
        app.wait(r"^disc eject=0$")
        self.assertEqual(app.stop(), 0)
        self.assertIn("Disc 2 of 2 inserted: Side B", app.stderr)

    def test_a_slow_load_keeps_the_heartbeat_up(self):
        """The manager stops an application silent for 3 s: a load must beat from a thread."""
        with open(os.path.join(self.files, "Slow.fake"), "wb") as f:
            f.write(b"SLOW")
        ready_r, ready_w = os.pipe()
        lease = os.open(os.path.join(self.tmp, "lease"), os.O_RDWR | os.O_CREAT, 0o600)
        app = self.start("--ready-fd", str(ready_w), "--lease-fd", str(lease),
                         "--game", "Slow.fake", extra_fds=(ready_w, lease))
        os.close(ready_w)
        try:
            line = app.wait(r"^load ")
            self.assertTrue(line.endswith("/Slow.fake size=4"), line)
            time.sleep(1.8)  # past the sleep in retro_load_game
            os.set_blocking(ready_r, False)
            beats = os.read(ready_r, 4096)
            # ready, then the beats from the load (every 250 ms, about five in 1.3 s)
            self.assertGreaterEqual(len(beats), 4, beats)
        finally:
            app.stop()
            os.close(ready_r)
            os.close(lease)
        # The loading screen at the start, then the core's four steps of progress.
        m = re.search(r"loaded in (\d+) ms \(loading screen drawn (\d+) times\)", app.stderr)
        self.assertIsNotNone(m, app.stderr)
        self.assertGreaterEqual(int(m.group(1)), 1300)
        self.assertEqual(int(m.group(2)), 5)

    def test_the_core_reads_the_application_settings_and_its_time_is_logged(self):
        app = self.start("--game", "Alpha.fake", region="pal")
        app.wait(r"^load ")
        app.wait(r"^setting region=pal$")
        app.wait(r"^drawn 120 of 120$")
        self.assertEqual(app.stop(), 0)
        self.assertRegex(app.stderr, r"loaded in \d+ ms \(loading screen drawn 1 times\)")
        self.assertRegex(app.stderr, r"core: \d+ frames, \d+\.\d ms each on average, "
                                     r"\d+\.\d ms the slowest")

    def test_an_unknown_game_shows_the_list(self):
        app = self.start("--game", "Missing.fake")
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Alpha.fake size=7"), line)
        self.assertEqual(app.stop(), 0)
        self.assertIn("--game: not in the files folder", app.stderr)

    def test_a_long_back_hold_quits(self):
        app = self.start()
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        app.wait(r"^load ")
        self.knob_state(0)
        self.knob_state(BACK, hold=1.8)
        app.wait(r"^unload$")
        self.assertEqual(app.stop(), 0)

    def test_frame_skip_draws_one_frame_in_two(self):
        app = self.start(frameskip="1")
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        app.wait(r"^load ")
        app.wait(r"^drawn 60 of 120$")
        self.assertEqual(app.stop(), 0)

    def test_without_frame_skip_every_frame_is_drawn(self):
        app = self.start()
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        app.wait(r"^load ")
        app.wait(r"^drawn 120 of 120$")
        self.assertEqual(app.stop(), 0)

    def test_the_game_list_ends_with_quit(self):
        app = self.start()
        self.press(0)
        self.press(UP)  # from the first game, round to the last row
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        self.assertEqual(app.proc.wait(timeout=8), 0)
        self.assertNotIn("load ", "\n".join(app.lines))

    def test_games_named_by_the_application_in_label_order(self):
        with open(os.path.join(self.files, "Bios.fake"), "wb") as f:
            f.write(b"BIOS")
        app = self.start(NBT_TEST_DESCRIBE="1")
        # "Yankee Doodle" (Beta.FK), then "Zulu Warriors" (Alpha.fake); the
        # BIOS is left out, so the first entry is Beta's.
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Beta.FK size=1"), line)
        self.assertEqual(app.stop(), 0)
        # The last game played is focused at its place in that order.
        with open(os.path.join(self.data, "last-game"), "wb") as f:
            f.write(b"Alpha.fake")
        app = self.start(NBT_TEST_DESCRIBE="1")
        self.press(0)
        self.press(SOUTH)
        self.press(0)
        line = app.wait(r"^load ")
        self.assertTrue(line.endswith("/Alpha.fake size=7"), line)
        self.assertEqual(app.stop(), 0)

    def test_a_vertical_game_is_turned(self):
        with open(os.path.join(self.files, "Tall.fake"), "wb") as f:
            f.write(b"TURN")
        app = self.start("--game", "Tall.fake")
        app.wait(r"^rotation on$")
        app.wait(r"^drawn \d+ of 120$")
        self.assertEqual(app.stop(), 0)

    def test_an_empty_folder_says_how_to_add_games(self):
        for name in os.listdir(self.files):
            os.unlink(os.path.join(self.files, name))
        app = self.start()
        self.press(0)
        self.press(SOUTH)  # the one item: Quit
        self.assertEqual(app.stop(), 0)
        self.assertNotIn("load ", "\n".join(app.lines))


if __name__ == "__main__":
    unittest.main()
