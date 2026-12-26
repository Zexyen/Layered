"""Self-checks for the Affogato Launcher's backend (no network, no real build).

    python -m unittest discover -s launcher
    python launcher/test_affogato.py

The disc checks against the player's own images run when they are at LAYERED_AC3_DISC and
LAYERED_SL_DISC (or the paths below), and are skipped otherwise.
"""

from __future__ import annotations

import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import affogato  # noqa: E402

AC3_DISC = os.environ.get("LAYERED_AC3_DISC", "/home/kalvarez/Documents/Games/Armored Core 3 (USA).chd")
SL_DISC = os.environ.get("LAYERED_SL_DISC", "/home/kalvarez/Documents/Games/Silent Line - Armored Core (USA).chd")
AC3, SL = affogato.game_by_id("ac3"), affogato.game_by_id("ac3sl")
VERIFIED = {"path": None, "status": "verified", "size": 1, "boot": None, "region": "NTSC-U", "sha256": None, "message": ""}
MISSING = dict(VERIFIED, status="missing")


def make_launcher(root: str, **kw) -> affogato.Launcher:
    """A launcher over a temporary repo: its own exe path, data folder and UI (no games/*/game.json)."""
    os.makedirs(os.path.join(root, "scripts"))
    open(os.path.join(root, "scripts", "build_layered.py"), "w").close()      # (a source checkout: dev mode)
    launcher = affogato.Launcher(repo=root, exe=os.path.join(root, "bin", "layered"),
                                 data=os.path.join(root, "data"), **kw)
    launcher.ui = os.path.join(root, "ui")
    os.makedirs(launcher.ui)
    with open(os.path.join(launcher.ui, "index.html"), "w") as handle:
        handle.write('<meta name="affogato-token" content="{{TOKEN}}">')
    return launcher


def stub_exe(path: str, games=("ac3", "ac3sl"), record: str = None) -> None:
    """A stand-in for layered: answers --list-games, otherwise records its argv and waits a moment."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    lines = "".join("%s\\tX\\tT\\t1\\n" % g for g in games)
    with open(path, "w") as handle:
        handle.write(textwrap.dedent("""\
            #!%s
            import json, os, sys, time
            if sys.argv[1:] == ["--list-games"]:
                sys.stdout.write("%s")
                sys.exit(0)
            json.dump({"argv": sys.argv[1:], "cwd": os.getcwd()}, open(%r, "w"))
            print("started")
            time.sleep(1.5)
            sys.exit(int(os.environ.get("STUB_EXIT", "0")))
            """ % (sys.executable, lines, record or os.devnull)))
    os.chmod(path, 0o755)


def fake_discs(launcher, root, statuses=("verified", "verified")):
    """Each game's disc as a stub file with the given status."""
    paths = {}
    for gid, status in zip(affogato.GAME_IDS, statuses):
        paths[gid] = os.path.join(root, "%s.chd" % gid)
        open(paths[gid], "w").close()
    launcher.disc = lambda gid: dict(VERIFIED if statuses[affogato.GAME_IDS.index(gid)] == "verified" else MISSING,
                                     path=paths[gid])
    return paths


class Ini(unittest.TestCase):
    def test_parse_like_the_engine(self):
        data = ("\ufeffresolution = 2x \r\n# a comment=1\n\nno equals here\n  vsync\t=on\r\n"
                "=empty key\nbind.keyboard.game.cross=LEFT SHIFT\n").encode("utf-8")
        self.assertEqual(affogato.parse_ini(data),
                         {"resolution": "2x", "vsync": "on", "bind.keyboard.game.cross": "LEFT SHIFT"})

    def test_format_sorted_with_header(self):
        text = affogato.format_ini({"vsync": "on", "Zed": "1", "aspect": "4:3"}).decode()
        self.assertEqual(text, affogato.HEADER + "Zed=1\naspect=4:3\nvsync=on\n")

    def test_windows_writes_crlf_like_a_text_mode_ofstream(self):
        data = affogato.format_ini({"vsync": "on", "aspect": "4:3"}, platform="windows")
        self.assertEqual(data, affogato.HEADER.replace("\n", "\r\n").encode() + b"aspect=4:3\r\nvsync=on\r\n")
        self.assertEqual(affogato.parse_ini(data), {"vsync": "on", "aspect": "4:3"})

    def test_windows_disc_paths_in_the_ansi_code_page(self):
        with mock.patch.object(affogato, "DISC_CODEC", "cp1252"), tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            launcher._store({"disc_ac3": "C:\\Users\\José\\ac3.chd", "disc_ac3sl": "C:\\Jeux\\sl.chd",
                             "texture_pack_dir": "D:\\Área"})
            with open(launcher.settings_path, "rb") as handle:
                data = handle.read()
            self.assertIn(b"disc_ac3=C:\\Users\\Jos\xe9\\ac3.chd", data)        # what fopen opens
            self.assertIn("texture_pack_dir=D:\\Área".encode("utf-8"), data)      # fs::u8path's
            self.assertEqual(launcher.settings_object()["values"]["disc_ac3"], "C:\\Users\\José\\ac3.chd")
            with self.assertRaises(affogato.ApiError) as caught:
                launcher._store({"disc_ac3sl": "C:\\ディスク\\sl.chd"})
            self.assertEqual(caught.exception.status, 400)

    def test_round_trip_keeps_unknown_keys_and_bytes(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            path = launcher.settings_path
            os.makedirs(os.path.dirname(path))
            with open(path, "wb") as handle:     # a Windows ANSI path: not UTF-8, kept byte for byte
                handle.write(b"\xef\xbb\xbflast_game=ac3sl\n# note\ndisc_ac3=C:\\Jeux\\caf\xe9.chd\n")
            launcher.set_setting({"key": "vsync", "value": "on"})
            with open(path, "rb") as handle:
                self.assertEqual(handle.read(), affogato.HEADER.encode() +
                                 b"disc_ac3=C:\\Jeux\\caf\xe9.chd\nlast_game=ac3sl\nvsync=on\n")
            launcher.set_setting({"key": "vsync", "value": None})
            self.assertNotIn("vsync", affogato.read_settings(path))
            self.assertEqual([n for n in os.listdir(os.path.dirname(path))], ["pc_settings.ini"])


class Validation(unittest.TestCase):
    with open(os.path.join(affogato.HERE, "settings.json")) as _handle:
        catalog = json.load(_handle)

    def bad(self, key, value):
        with self.assertRaises(affogato.ApiError) as caught:
            affogato.validate(self.catalog, key, value)
        self.assertEqual(caught.exception.status, 400)

    def test_rules(self):
        ok = affogato.validate
        ok(self.catalog, "resolution", "2x")
        for aspect in ("4:3", "16:9", "auto"):
            ok(self.catalog, "aspect", aspect)
        self.bad("aspect", "21:9")
        ok(self.catalog, "master_volume", "35")
        ok(self.catalog, "bind.keyboard.game.cross", "LEFT SHIFT")
        ok(self.catalog, "bind.keyboard.game.l3", "NONE")
        ok(self.catalog, "texture_pack_dir", "/any/where")
        ok(self.catalog, "hd_textures", "on")
        ok(self.catalog, "hd_texture_scale", "2x")
        ok(self.catalog, "hdr_peak_nits", "1000")
        ok(self.catalog, "hdr_paper_white", "200")
        ok(self.catalog, "resolution", None)
        self.bad("nonsense", "1")
        self.bad(None, "1")
        self.bad("resolution", "7x")
        self.bad("resolution", 2)
        self.bad("hd_texture_scale", "8x")
        self.bad("hdr_peak_nits", "1050")
        self.bad("master_volume", "105")
        self.bad("master_volume", "33")
        self.bad("master_volume", "fifty")
        self.bad("bind.keyboard.game.cross", "F9")
        self.bad("texture_pack_dir", "two\nlines")
        self.bad("master_volume", "\u0668\u0660")          # (Arabic-Indic 80: the engine's atoi reads 0)
        ok(self.catalog, "audio_mode", "hrtf")
        self.bad("audio_mode", "surround_51")              # (the host's output is stereo only)
        ok(self.catalog, "mouse_look", "on")
        ok(self.catalog, "mouse_look", "off")
        ok(self.catalog, "mouse_free_camera", "on")
        ok(self.catalog, "mouse_sensitivity", "100")
        ok(self.catalog, "mouse_sensitivity", "200")
        ok(self.catalog, "invert_mouse_y", "on")
        for layout in ("classic", "classic_analog", "modern"):
            ok(self.catalog, "controller_layout", layout)
        self.bad("controller_layout", "dualshock")
        ok(self.catalog, "invert_look_y", "on")
        self.bad("mouse_sensitivity", "5")
        self.bad("mouse_sensitivity", "210")
        self.bad("mouse_sensitivity", "105")

    def test_catalog_has_only_what_layered_reads(self):
        titles = [t["title"] for t in self.catalog["tabs"]]
        self.assertEqual(titles, ["DISPLAY", "GRAPHICS", "AUDIO", "CONTROLS", "KEYBOARD", "SYSTEM"])
        for tab in self.catalog["tabs"]:
            for row in tab["rows"]:
                if row["kind"] == "choice":
                    self.assertIn(row["default"], row["values"], row["key"])
                    self.assertEqual(len(row["values"]), len(row["labels"]), row["key"])
                if row["kind"] == "key":
                    self.assertTrue(row["key"].startswith("bind.keyboard.game."), row["key"])
                    self.assertTrue(row["default"] == "NONE" or row["default"] in self.catalog["key_names"].values())
        rows = affogato.catalog_rows(self.catalog)
        self.assertIn("button_prompts", rows)
        self.assertIn("controller_layout", rows)
        self.assertIn("invert_look_y", rows)
        self.assertIn("mouse_look", rows)
        self.assertEqual(rows["mouse_free_camera"]["default"], "off")
        self.assertIn("mouse_sensitivity", rows)
        self.assertIn("invert_mouse_y", rows)
        # The purge keys (port/purge.cpp): unbound by default, a purge being for good in a mission.
        for key in ("purge_weapon", "purge_left_arm", "purge_extension"):
            self.assertEqual(rows["bind.keyboard.game." + key]["default"], "NONE")
            affogato.validate(self.catalog, "bind.keyboard.game." + key, "R")
            self.bad("bind.keyboard.game." + key, "F9")
        keyboard = [r for t in self.catalog["tabs"] if t["id"] == "keyboard" for r in t["rows"]]
        bound = [r["default"] for r in keyboard if r["default"] != "NONE"]
        self.assertEqual(len(bound), len(set(bound)))     # (no two inputs on one default key)
        self.assertNotIn("limiter", json.dumps(self.catalog).lower())   # (AC2's, not AC3's or Silent Line's)
        for dropped in ("native_renderer", "hud_layout", "menu_layout", "hd_fonts", "update_check", "ac2_save_dir",
                        "bind.keyboard.play.up", "renderer", "vu_fast"):
            self.assertNotIn(dropped, rows)
        for key in rows:        # (no setting names an AC2-only option or the other port)
            self.assertNotRegex(json.dumps(rows[key]), r"Deimos|Phobos|AC2")

    def test_defaults_resets_a_tab_but_not_the_mods_rows(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            for key, value in (("antialiasing", "smaa"), ("hd_textures", "off"), ("hd_texture_scale", "2x"),
                               ("texture_pack_dir", "/p"), ("vsync", "on")):
                launcher.set_setting({"key": key, "value": value})
            values = launcher.defaults({"tab": "graphics"})["settings"]["values"]
            self.assertEqual(values, {"hd_textures": "off", "hd_texture_scale": "2x",
                                      "texture_pack_dir": "/p", "vsync": "on"})
            with self.assertRaises(affogato.ApiError):
                launcher.defaults({"tab": "nope"})

    def test_texture_pack_dir_is_relative_to_the_games_working_directory(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            exe_dir = os.path.dirname(launcher.exe)
            self.assertEqual(launcher.texture_dir({}), os.path.join(launcher.folder, "texture pack"))
            self.assertEqual(launcher.texture_dir({"texture_pack_dir": "packs/hd"}), os.path.join(exe_dir, "packs/hd"))
            self.assertEqual(launcher.texture_dir({"texture_pack_dir": "/abs/hd"}), "/abs/hd")

    def test_default_data_dir_is_layereds(self):
        with mock.patch.dict(os.environ, {"XDG_DATA_HOME": "/xdg", "RECOMPLAUNCHER_DATA": ""}), \
                mock.patch.object(affogato, "PLATFORM", "linux"):
            self.assertEqual(affogato.default_data_dir("/opt/layered/layered"), "/xdg/layered")
        with mock.patch.dict(os.environ, {"RECOMPLAUNCHER_DATA": "/rl"}):
            self.assertEqual(affogato.default_data_dir("/opt/layered/layered"), "/rl")


class Disc(unittest.TestCase):
    def test_missing_not_found_unreadable(self):
        self.assertEqual(affogato.check_disc(None, AC3)["status"], "missing")
        self.assertIn("Armored Core 3", affogato.check_disc(None, AC3)["message"])
        self.assertEqual(affogato.check_disc("/no/such/disc.iso", SL)["status"], "not_found")
        with tempfile.NamedTemporaryFile(suffix=".iso") as handle:
            handle.write(os.urandom(64 * 1024))
            handle.flush()
            self.assertEqual(affogato.check_disc(handle.name, AC3)["status"], "unreadable")

    @unittest.skipUnless(os.path.exists(AC3_DISC) and os.path.exists(SL_DISC), "the player's disc images aren't here")
    def test_real_discs(self):
        for disc, game, other in ((AC3_DISC, AC3, SL), (SL_DISC, SL, AC3)):
            got = affogato.check_disc(disc, game)
            self.assertEqual((got["status"], got["boot"], got["region"], got["sha256"]),
                             ("verified", game["executable"], "NTSC-U", game["sha256"]))
            self.assertIn(game["title"], got["message"])
            wrong = affogato.check_disc(disc, other)       # (each game's disc refused for the other)
            self.assertEqual(wrong["status"], "wrong_disc")
            self.assertIn("the %s disc" % game["title"], wrong["message"])
            self.assertIn("%s needs %s" % (other["title"], other["executable"]), wrong["message"])
            bad = affogato.check_disc(disc, dict(game, sha256="0" * 64))
            self.assertEqual((bad["status"], bad["sha256"]), ("bad_hash", game["sha256"]))
            self.assertIn("checksum doesn't match", bad["message"])


class Server(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.launcher = make_launcher(self.root)
        self.server = affogato.make_server(self.launcher, 0)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        if self.launcher.game_proc:
            self.launcher.game_proc.kill()
            self.launcher.game_proc.wait()
        shutil.rmtree(self.root)

    def request(self, method, path, body=None, token=True, host=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        conn.putrequest(method, path, skip_host=True)
        conn.putheader("Host", host or "127.0.0.1:%d" % self.port)
        if token:
            conn.putheader("X-Affogato-Token", self.server.token if token is True else token)
        data = json.dumps(body).encode() if body is not None else b""
        if method == "POST":
            conn.putheader("Content-Type", "application/json")
            conn.putheader("Content-Length", str(len(data)))
        conn.endheaders(data)
        response = conn.getresponse()
        payload = response.read()
        conn.close()
        return response.status, payload

    def test_token_and_host(self):
        self.assertEqual(self.request("GET", "/api/state", token=False)[0], 403)
        self.assertEqual(self.request("GET", "/api/state", token="wrong")[0], 403)
        self.assertEqual(self.request("GET", "/api/state", host="evil.example:%d" % self.port)[0], 403)
        self.assertEqual(self.request("GET", "/", host="evil.example")[0], 403)
        self.assertEqual(self.request("POST", "/api/settings", {"key": "vsync", "value": "on"}, token=False)[0], 403)
        status, payload = self.request("GET", "/api/state", host="localhost:%d" % self.port)
        self.assertEqual(status, 200)
        state = json.loads(payload)
        self.assertEqual(state["mode"], "dev")
        self.assertEqual([g["id"] for g in state["games"]], ["ac3", "ac3sl"])
        self.assertEqual([g["disc"]["status"] for g in state["games"]], ["missing", "missing"])
        self.assertFalse(state["ready"])
        self.assertEqual([s["id"] for s in state["build"]["steps"]],
                         ["disc", "extract", "analyze", "lift", "generate", "compile"])

    def test_release_mode_disables_build(self):
        with tempfile.TemporaryDirectory() as root:
            rel = affogato.Launcher(repo=root, data=os.path.join(root, "data"))
            self.assertTrue(rel.release)
            self.assertEqual(rel.exe, os.path.join(root, affogato.EXE_NAME))
            self.assertEqual(rel.state()["mode"], "release")
            with self.assertRaises(affogato.ApiError) as caught:
                rel.start_build({"from": "start"})
            self.assertEqual(caught.exception.status, 409)

    def test_commands_drive_build_layered_for_the_verified_games(self):
        both = {"ac3": dict(VERIFIED, path="/a.chd"), "ac3sl": dict(VERIFIED, path="/s.chd")}
        cmds = self.launcher.commands(both)
        script = os.path.join(self.root, "scripts", "build_layered.py")
        self.assertEqual(cmds["extract"], [sys.executable, script, "extract", "--games", "both",
                                           "--ac3-disc", "/a.chd", "--sl-disc", "/s.chd"])
        self.assertEqual([cmds[s][2] for s in ("extract", "analyze", "lift", "generate", "compile")],
                         ["extract", "analyze", "lift", "generate", "build"])
        self.assertNotIn("--verify", cmds["lift"])
        only_sl = self.launcher.commands({"ac3": dict(MISSING), "ac3sl": dict(VERIFIED, path="/s.chd")})
        self.assertEqual(only_sl["compile"][3:], ["--games", "ac3sl", "--sl-disc", "/s.chd"])
        verified = make_launcher(os.path.join(self.root, "v"), verify_lift=True)
        self.assertIn("--verify", verified.commands(both)["lift"])
        with self.assertRaises(affogato.ApiError) as caught:     # (no verified disc: nothing to build)
            self.launcher.start_build({"from": "start"})
        self.assertEqual(caught.exception.status, 400)

    def test_page_and_static_whitelist(self):
        status, page = self.request("GET", "/", token=False)
        self.assertEqual(status, 200)
        self.assertIn(self.server.token.encode(), page)
        self.assertNotIn(b"{{TOKEN}}", page)
        shutil.copytree(os.path.join(affogato.REPO, "assets"), os.path.join(self.root, "assets"))
        shutil.copytree(os.path.join(affogato.REPO, "docs", "brand"), os.path.join(self.root, "docs", "brand"))
        self.assertEqual(self.request("GET", "/logo.svg", token=False)[0], 200)
        self.assertEqual(self.request("GET", "/icon.png", token=False)[0], 200)
        for path in ("/../launcher/affogato.py", "/fonts/x", "/launcher/affogato.py", "/fonts/../index.html",
                     "/%2e%2e/README.md", "/settings.json"):
            self.assertEqual(self.request("GET", path, token=False)[0], 404, path)

    def test_settings_and_disc_api(self):
        status, payload = self.request("POST", "/api/settings", {"key": "msaa", "value": "4x"})
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(payload)["settings"]["values"], {"msaa": "4x"})
        self.assertEqual(self.request("POST", "/api/settings", {"key": "msaa", "value": "16x"})[0], 400)
        self.assertEqual(self.request("POST", "/api/settings", ["not", "an", "object"])[0], 400)
        self.assertEqual(self.request("POST", "/api/disc", {"game": "ac3", "path": " "})[0], 400)
        self.assertEqual(self.request("POST", "/api/disc", {"game": "ac2", "path": "/x.iso"})[0], 400)
        self.assertEqual(self.request("POST", "/api/disc", {"path": "/x.iso"})[0], 400)
        status, payload = self.request("POST", "/api/disc", {"game": "ac3sl", "path": "/no/such.chd"})
        self.assertEqual((status, json.loads(payload)["disc"]["status"]), (200, "not_found"))
        self.assertNotIn("disc_ac3sl", self.launcher.settings_object()["values"])     # (only a verified one is kept)
        self.assertEqual(self.request("POST", "/api/open", {"what": "/etc"})[0], 400)
        self.assertEqual(self.request("POST", "/api/play", {"game": "ac3"})[0], 409)
        self.assertEqual(self.request("POST", "/api/play", {})[0], 400)

    @unittest.skipIf(affogato.PLATFORM == "windows", "the stub game is a POSIX script")
    def test_play_starts_the_picked_game_with_its_title_and_disc(self):
        for gid in ("ac3", "ac3sl"):
            record = os.path.join(self.root, "record-%s.json" % gid)
            stub_exe(self.launcher.exe, record=record)
            paths = fake_discs(self.launcher, self.root)
            state = json.loads(self.request("GET", "/api/state")[1])
            self.assertTrue(all(g["ready"] and g["built"] for g in state["games"]))
            status, payload = self.request("POST", "/api/play", {"game": gid})
            self.assertEqual(status, 200)
            want = [self.launcher.exe, "--title", gid, "--disc", paths[gid], "--data", self.launcher.folder]
            self.assertEqual(json.loads(payload)["command"], want)
            state = json.loads(self.request("GET", "/api/state")[1])
            self.assertTrue(state["game_running"] and state["settings"]["locked"])
            self.assertEqual(state["running_game"], gid)
            self.assertFalse(state["ready"])
            self.assertEqual(state["settings"]["values"]["last_game"], gid)
            self.assertEqual(state["settings"]["values"][affogato.game_by_id(gid)["setting"]], paths[gid])
            self.assertEqual(self.request("POST", "/api/settings", {"key": "vsync", "value": "on"})[0], 409)
            self.assertEqual(self.request("POST", "/api/play", {"game": "ac3"})[0], 409)
            self.assertEqual(self.request("POST", "/api/build", {"from": "start"})[0], 409)
            for _ in range(100):
                if os.path.exists(record) and os.path.getsize(record):
                    break
                time.sleep(0.05)
            with open(record) as handle:
                seen = json.load(handle)
            self.assertEqual(seen["argv"], want[1:])
            self.assertEqual(os.path.realpath(seen["cwd"]), os.path.realpath(os.path.dirname(self.launcher.exe)))
            self.launcher.game_proc.wait(10)
            state = json.loads(self.request("GET", "/api/state")[1])
            self.assertFalse(state["game_running"])
            self.assertEqual(state["last_exit"], {"game": gid, "code": 0, "message": None})
            with open(self.launcher.game_log) as handle:
                self.assertIn("started", handle.read())

    @unittest.skipIf(affogato.PLATFORM == "windows", "the stub game is a POSIX script")
    def test_a_game_missing_from_the_build_or_a_bad_exit_is_named(self):
        stub_exe(self.launcher.exe, games=("ac3",))
        fake_discs(self.launcher, self.root)
        state = json.loads(self.request("GET", "/api/state")[1])
        self.assertEqual([(g["id"], g["built"], g["ready"]) for g in state["games"]],
                         [("ac3", True, True), ("ac3sl", False, False)])
        status, payload = self.request("POST", "/api/play", {"game": "ac3sl"})
        self.assertEqual(status, 409)
        self.assertIn("doesn't include Silent Line", json.loads(payload)["error"])
        with mock.patch.dict(os.environ, {"STUB_EXIT": "65"}):
            self.assertEqual(self.request("POST", "/api/play", {"game": "ac3"})[0], 200)
        self.launcher.game_proc.wait(10)
        last = json.loads(self.request("GET", "/api/state")[1])["last_exit"]
        self.assertEqual((last["game"], last["code"]), ("ac3", 65))
        self.assertIn("Armored Core 3 (USA, SLUS-20435)", last["message"])
        self.assertIn("Silent Line: Armored Core (USA, SLUS-20644)", affogato.exit_message(SL, 65))
        self.assertIn("Silent Line", affogato.exit_message(SL, 66))

    def test_deep_json_is_a_400(self):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        conn.request("POST", "/api/settings", "[" * 60000, {"Host": "127.0.0.1:%d" % self.port,
                                                           "X-Affogato-Token": self.server.token})
        self.assertEqual(conn.getresponse().status, 400)
        conn.close()

    @unittest.skipIf(affogato.PLATFORM != "linux", "reads /proc")
    def test_a_game_an_earlier_launcher_started_still_locks(self):
        game = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self.addCleanup(game.wait)
        self.addCleanup(game.kill)
        affogato.write_pid(self.launcher.game_pid, game.pid)
        self.assertFalse(self.launcher.game_running)                    # (another program's pid)
        reopened = affogato.Launcher(repo=self.root, exe=sys.executable, data=self.launcher.folder)
        self.assertTrue(reopened.game_running)
        with self.assertRaises(affogato.ApiError):
            reopened.set_setting({"key": "vsync", "value": "on"})
        game.kill()
        game.wait()
        self.assertFalse(reopened.game_running)

    def test_texture_files_counted_in_the_background(self):
        folder = os.path.join(self.root, "pack")
        os.makedirs(os.path.join(folder, "sub"))
        for name in ("a.png", "sub/b.DDS", "c.txt"):
            open(os.path.join(folder, name), "w").close()
        self.launcher.texture_files(folder)
        for _ in range(100):
            if not self.launcher.textures["busy"]:
                break
            time.sleep(0.02)
        self.assertEqual(self.launcher.texture_files(folder), 2)

    def test_exit(self):
        self.assertEqual(self.request("POST", "/api/exit", {}), (200, b'{"ok": true}'))
        self.assertTrue(self.server.exit.wait(5))


class Pipeline(unittest.TestCase):
    """The runner with each tool replaced by a tiny command."""

    def setUp(self):
        patch = mock.patch.object(affogato, "check_disc", return_value=dict(VERIFIED, message="Verified."))
        patch.start()
        self.addCleanup(patch.stop)

    def run_build(self, launcher, commands, start="start"):
        launcher.commands = lambda discs: commands
        launcher.start_build({"from": start})
        for _ in range(200):
            if not launcher.building:
                break
            time.sleep(0.05)
        return launcher.build_object(launcher._discs())

    def test_done_then_resume_after_a_failure(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            fake_discs(launcher, root)
            echo = [sys.executable, "-c", "print('step ran')"]
            fail = [sys.executable, "-c", "import sys; print('broken'); sys.exit(3)"]
            commands = {s[0]: echo for s in affogato.STEPS}
            build = self.run_build(launcher, dict(commands, lift=fail))
            self.assertEqual([s["status"] for s in build["steps"]],
                             ["done"] * 3 + ["failed", "waiting", "waiting"])
            self.assertEqual(build["games"], ["ac3", "ac3sl"])
            self.assertIn("exit code 3", build["error"])
            self.assertIn("broken", build["log"])
            build = self.run_build(launcher, commands, "resume")
            self.assertEqual([s["status"] for s in build["steps"]], ["done"] * 6)
            self.assertEqual(build["percent"], 100)
            self.assertEqual(build["steps"][0]["seconds"], None)        # (resumed past it)
            with open(launcher.build_log) as handle:
                self.assertIn("broken", handle.read())

    def test_a_new_disc_starts_the_build_over(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            fake_discs(launcher, root, ("verified", "missing"))
            echo = [sys.executable, "-c", "print('step ran')"]
            self.run_build(launcher, {s[0]: echo for s in affogato.STEPS})
            launcher.steps = None
            self.assertEqual(launcher.build_object(launcher._discs())["percent"], 100)
            fake_discs(launcher, root)          # (Silent Line's disc added: both games to build)
            self.assertEqual(launcher.build_object(launcher._discs())["percent"], 0)

    def test_stop_kills_the_step(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            fake_discs(launcher, root)
            slow = [sys.executable, "-c", "import time; print('working', flush=True); time.sleep(60)"]
            launcher.commands = lambda d: {s[0]: slow for s in affogato.STEPS}
            launcher.start_build({"from": "start"})
            for _ in range(200):
                if launcher.proc is not None:
                    break
                time.sleep(0.05)
            time.sleep(0.2)
            self.assertGreater(launcher.build_object(launcher._discs())["steps"][1]["seconds"], 0)  # live timer
            started = time.time()
            launcher.stop_build()
            for _ in range(200):
                if not launcher.building:
                    break
                time.sleep(0.05)
            self.assertLess(time.time() - started, 5)
            statuses = [s["status"] for s in launcher.build_object(launcher._discs())["steps"]]
            self.assertEqual(statuses, ["done", "stopped"] + ["waiting"] * 4)

    @unittest.skipIf(affogato.PLATFORM != "linux", "process groups and /proc")
    def test_a_step_an_earlier_launcher_left_running_is_stopped(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            fake_discs(launcher, root)
            # (the killed launcher's step: a python leader in its own session, with a child)
            orphan = subprocess.Popen([sys.executable, "-c", "import subprocess, sys, time; subprocess.Popen("
                                       "[sys.executable, '-c', 'import time; time.sleep(30)']); time.sleep(30)"],
                                      start_new_session=True)
            self.addCleanup(lambda: affogato.kill_tree(orphan.pid))
            time.sleep(0.3)
            affogato.write_pid(launcher.build_pid, orphan.pid)
            echo = [sys.executable, "-c", "print('step ran')"]
            self.run_build(launcher, {s[0]: echo for s in affogato.STEPS})
            self.assertIsNotNone(orphan.wait(5))
            with self.assertRaises(ProcessLookupError):
                for _ in range(50):                 # (the child too: its whole group)
                    os.killpg(orphan.pid, 0)
                    time.sleep(0.05)


class Manifest(unittest.TestCase):
    with open(os.path.join(affogato.REPO, "recomplauncher.json")) as _handle:
        manifest = json.load(_handle)

    def test_two_disc_inputs_checked_like_the_launcher(self):
        inputs = {i["id"]: i for i in self.manifest["inputs"]}
        self.assertEqual(sorted(inputs), ["ac3", "ac3sl"])
        for game in affogato.GAMES:
            check = inputs[game["id"]]["check"]
            self.assertEqual((check["iso9660"], check["ids"]), (game["executable"], [game["serial"]]))
            self.assertEqual(check.get("sha256"), game["sha256"])
            self.assertIn("{input:%s}" % game["id"], " ".join(self.manifest["start"]["args"]))

    def test_settings_match_the_catalog(self):
        rows = affogato.catalog_rows(Validation.catalog)
        for setting in self.manifest["settings"]:
            for choice in setting.get("choices", []):
                for key, value in choice["set"].items():
                    affogato.validate({"tabs": [{"rows": list(rows.values())}], "key_names": {}}, key, value)
            if "slider" in setting:
                self.assertIn(setting["slider"]["key"], rows)
        for code in ("65", "66"):
            self.assertIn("Armored Core 3", self.manifest["exit_codes"][code])
            self.assertIn("Silent Line", self.manifest["exit_codes"][code])


if __name__ == "__main__":
    unittest.main()
