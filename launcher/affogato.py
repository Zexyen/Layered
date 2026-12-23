#!/usr/bin/env python3
"""Affogato Launcher for Layered: checks both discs, builds the port, edits its settings and starts a game.

    python launcher/affogato.py [--exe build/layered] [--data DIR] [--port 0] [--no-window]

Layered is one executable for Armored Core 3 (SLUS-20435) and Silent Line: Armored Core
(SLUS-20644). The launcher keeps one disc per game, builds whichever games have a verified
disc, and starts the one the player picks with `layered --title <game> --disc <image>`.

A small HTTP server on 127.0.0.1 serves launcher/ui/index.html and a JSON API.
Every /api/ request needs the per-run token the page is served with, and every
request a localhost Host header. Python standard library only.
"""

from __future__ import annotations

import argparse
import collections
import hashlib
import hmac
import http.server
import json
import os
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import webbrowser

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(REPO, "engine"))

from ps2decomp.chd import ChdError  # noqa: E402
from ps2decomp.discimage import open_image  # noqa: E402
from ps2decomp.iso9660 import Iso9660  # noqa: E402  (the engine's own ISO reader)

PLATFORM = "windows" if sys.platform == "win32" else "linux" if sys.platform.startswith("linux") else "other"
EXE_NAME = "layered" + (".exe" if PLATFORM == "windows" else "")
HEADER = "# The PC port's settings (PC SETTINGS in the main menu).\n"
MAX_BODY = 64 * 1024
LOG_LINES = 2000
TEXTURE_CAP = 100000        # (the pack's files counted no further)

# The games in the one executable (port/ac3/ac3_overrides.cpp, port/ac3sl/ac3sl_overrides.cpp).
GAMES = [
    {"id": "ac3", "title": "Armored Core 3", "short": "ARMORED CORE 3", "serial": "SLUS-20435",
     "executable": "SLUS_204.35", "setting": "disc_ac3", "build_flag": "--ac3-disc",
     "sha256": "4162d80ce7747b922e83d13e867295274a122b11c791684e512574e8f093914c"},
    {"id": "ac3sl", "title": "Silent Line: Armored Core", "short": "SILENT LINE", "serial": "SLUS-20644",
     "executable": "SLUS_206.44", "setting": "disc_ac3sl", "build_flag": "--sl-disc",
     "sha256": "50855902c33cf83b018f97650bd1ca5cd32f32fbc8e3f52bfd011ab892b017e4"},
]
GAME_IDS = [g["id"] for g in GAMES]

# (id, name, weight): the weights are each step's share of a full build's time (scripts/build_layered.py).
STEPS = [
    ("disc", "Check the discs", 1),
    ("extract", "Extract the PS2 executables", 1),
    ("analyze", "Analyze the executables", 10),
    ("lift", "Translate MIPS to C++", 40),
    ("generate", "Generate the game tables", 2),
    ("compile", "Compile and link Layered", 30),
]
FONTS = ["orbitron-700.woff2", "orbitron-900.woff2", "rajdhani-500.woff2", "rajdhani-600.woff2", "rajdhani-700.woff2"]
REGIONS = {"SLUS": "NTSC-U", "SCUS": "NTSC-U", "SLES": "PAL", "SCES": "PAL",
           "SLPS": "NTSC-J", "SLPM": "NTSC-J", "SCPS": "NTSC-J"}


def game_by_id(gid):
    return next((g for g in GAMES if g["id"] == gid), None)


def exit_message(game: dict, code: int):
    """What a game's exit code means for the player (port/layered_main.cpp, engine cpu_check), or None."""
    if code == 65:
        return ("The disc image isn't a valid %s (USA, %s) disc. Pick your copy again in ASSEMBLY."
                % (game["title"], game["serial"]))
    if code == 66:
        return "The %s disc image could not be found. Pick your copy again in ASSEMBLY." % game["title"]
    if code == 70:
        return "Your processor doesn't support AVX2 or SSE4.1, which Layered requires."
    return None


class ApiError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status
        self.message = message


# ------------------------------------------------------------------ the settings file (engine/host/src/settings.cpp)

def _trim(text: str) -> str:
    return text.strip(" \t\r\n")


# On Windows the engine opens a disc path with narrow ANSI calls (disc.cpp fopen), so those values
# are stored in the ANSI code page; everything else (texture_pack_dir: fs::u8path) is UTF-8.
DISC_CODEC = "mbcs" if PLATFORM == "windows" else "utf-8"
DISC_KEYS = {g["setting"] for g in GAMES}


def parse_ini(data: bytes) -> dict:
    """The file's keys and values, read exactly as the engine's LoadSettings does."""
    values = {}
    for n, line in enumerate(data.decode("utf-8", "surrogateescape").split("\n")):
        if n == 0 and line.startswith("\ufeff"):
            line = line[1:]
        if not line or line[0] == "#" or "=" not in line:
            continue
        key, _, value = line.partition("=")
        if _trim(key):
            values[_trim(key)] = _trim(value)
    if DISC_CODEC != "utf-8":
        for key in DISC_KEYS & values.keys():
            values[key] = values[key].encode("utf-8", "surrogateescape").decode(DISC_CODEC, "replace")
    return values


def format_ini(values: dict, platform: str = PLATFORM) -> bytes:
    """As the engine writes it: its header, then every key in byte order (a text-mode ofstream: CRLF on Windows)."""
    newline = b"\r\n" if platform == "windows" else b"\n"
    lines = [HEADER.rstrip("\n").encode()]
    for key in sorted(values, key=lambda k: k.encode("utf-8", "surrogateescape")):
        value = values[key].encode(DISC_CODEC, "replace") if key in DISC_KEYS and DISC_CODEC != "utf-8" \
            else values[key].encode("utf-8", "surrogateescape")
        lines.append(key.encode("utf-8", "surrogateescape") + b"=" + value)
    return newline.join(lines) + newline


def read_settings(path: str) -> dict:
    try:
        with open(path, "rb") as handle:
            return parse_ini(handle.read())
    except FileNotFoundError:
        return {}


def write_settings(path: str, values: dict) -> None:
    folder = os.path.dirname(path)
    os.makedirs(folder, exist_ok=True)
    fd, temp = tempfile.mkstemp(prefix=".pc_settings.", dir=folder)
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(format_ini(values))
        os.replace(temp, path)
    except BaseException:
        try:
            os.unlink(temp)
        except OSError:
            pass
        raise


def catalog_rows(catalog: dict, platform: str = PLATFORM) -> dict:
    """Each key's row for this platform."""
    return {row["key"]: row for tab in catalog["tabs"] for row in tab["rows"]
            if platform in row.get("platforms", [platform])}


def validate(catalog: dict, key, value) -> None:
    """Raises ApiError(400) unless `value` (a string, or None to remove the key) suits `key`'s row."""
    row = catalog_rows(catalog).get(key) if isinstance(key, str) else None
    if row is None:
        raise ApiError(400, "There's no setting called %r." % (key,))
    if value is None:
        return
    if not isinstance(value, str) or any(c in value for c in "\r\n\0"):
        raise ApiError(400, "A setting's value must be one line of text.")
    kind = row["kind"]
    if kind == "choice" and value not in row["values"]:
        raise ApiError(400, "%s can't be %r." % (row["label"], value))
    if kind == "slider":
        if not re.fullmatch(r"-?[0-9]+", value) or not row["min"] <= int(value) <= row["max"] \
                or (int(value) - row["min"]) % row["step"]:
            raise ApiError(400, "%s must be a whole number from %d to %d in steps of %d."
                           % (row["label"], row["min"], row["max"], row["step"]))
    if kind == "key" and value != "NONE" and value not in catalog["key_names"].values():
        raise ApiError(400, "%r isn't a key the game can use." % value)


# ------------------------------------------------------------------ the disc

def check_disc(path, game: dict) -> dict:
    """The disc object for `path` (uncached): its boot executable and its SHA-256 compared with `game`'s."""
    executable, title = game["executable"], game["title"]
    info = {"path": path, "status": "missing", "size": None, "boot": None, "region": None, "sha256": None,
            "message": "Choose your %s disc image (.iso, .chd, or a .cue with its .bin)." % title}
    if not path:
        info["path"] = None
        return info
    try:
        info["size"] = os.stat(path).st_size
    except OSError:
        return dict(info, status="not_found", message="There's no file at that path.")
    try:
        # (Iso9660.open leaks its file when the image isn't ISO 9660: the stream is closed here instead)
        with open_image(path) as stream, Iso9660(stream) as iso:
            try:
                cnf = iso.read_file(iso.find("SYSTEM.CNF")).decode("ascii", "replace")
            except FileNotFoundError:
                return dict(info, status="wrong_disc", message="This isn't a PlayStation 2 disc: it has no SYSTEM.CNF.")
            found = re.search(r"^\s*BOOT2\s*=\s*cdrom0:[\\/]*([^;\s]+)", cnf, re.IGNORECASE | re.MULTILINE)
            if not found:
                return dict(info, status="wrong_disc", message="This isn't a PlayStation 2 game disc (no BOOT2 line).")
            boot = found.group(1)
            info.update(boot=boot, region=REGIONS.get(boot[:4].upper()))
            if boot.lower() != executable.lower():
                other = next((g for g in GAMES if g["executable"].lower() == boot.lower()), None)
                what = "the %s disc" % other["title"] if other else "another game's disc"
                return dict(info, status="wrong_disc",
                            message="This is %s (%s). %s needs %s." % (what, boot, title, executable))
            try:
                elf_data = iso.read_file(iso.find(boot))
            except FileNotFoundError:
                return dict(info, status="wrong_disc",
                            message="This disc names %s in SYSTEM.CNF, but the file is missing." % boot)
            digest = hashlib.sha256(elf_data).hexdigest()
            info["sha256"] = digest
            if digest.lower() != game["sha256"].lower():
                return dict(info, status="bad_hash",
                            message="This %s image's checksum doesn't match (bad dump or unsupported revision; "
                                    "got %s...)." % (boot, digest[:12]))
    except ChdError as e:   # (libchdr missing and not buildable, or a CHD of a form not read)
        return dict(info, status="unreadable", message="This CHD can't be read: %s" % e)
    except Exception:  # anything the reader raises on a file that isn't a disc image
        return dict(info, status="unreadable", message="This file isn't a disc image the launcher can read.")
    return dict(info, status="verified",
                message="Verified: %s, %s%s." % (title, boot, " (%s)" % info["region"] if info["region"] else ""))


# ------------------------------------------------------------------ processes

def kill_tree(pid: int) -> None:
    if PLATFORM == "windows":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(pid)], capture_output=True)
    else:
        try:
            os.killpg(pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass


def process_exe(pid: int):
    """The executable of the running process `pid`, or None (gone, or a platform the launcher can't ask)."""
    if PLATFORM == "linux":
        try:
            return os.readlink("/proc/%d/exe" % pid).removesuffix(" (deleted)")
        except OSError:
            return None
    if PLATFORM != "windows":
        return None
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.OpenProcess(0x1000, False, pid)        # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return None
    try:
        code, size = wintypes.DWORD(), wintypes.DWORD(32768)
        name = ctypes.create_unicode_buffer(size.value)
        if not kernel.GetExitCodeProcess(handle, ctypes.byref(code)) or code.value != 259:    # STILL_ACTIVE
            return None
        return name.value if kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size)) else None
    finally:
        kernel.CloseHandle(handle)


def same_file(a, b) -> bool:
    return bool(a and b) and os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def read_pid(path: str):
    try:
        with open(path, encoding="ascii") as handle:
            return int(handle.read())
    except (OSError, ValueError):
        return None


def write_pid(path: str, pid) -> None:
    """Records a process another launcher run (this one killed or closed) must know about; None forgets it."""
    try:
        if pid is None:
            os.unlink(path)
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="ascii") as handle:
                handle.write(str(pid))
    except OSError:
        pass


def group_flags() -> dict:
    """A child in a process group of its own, so its whole tree can be stopped."""
    if PLATFORM == "windows":
        return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True}


def open_with_os(path: str) -> None:
    if PLATFORM == "windows":
        os.startfile(path)  # noqa: S606 (a folder or log the launcher named)
    else:
        subprocess.Popen(["open" if sys.platform == "darwin" else "xdg-open", path], stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)


def pick_file(title: str):
    """A native file picker's choice of disc image, or None (cancelled, or no picker)."""
    if PLATFORM == "windows":
        script = ("Add-Type -AssemblyName System.Windows.Forms;"
                  "$o = New-Object System.Windows.Forms.Form -Property @{TopMost=$true};"
                  "$d = New-Object System.Windows.Forms.OpenFileDialog;"
                  "$d.Title = '%s';"
                  "$d.Filter = 'Disc images (*.iso;*.chd;*.bin;*.cue)|*.iso;*.chd;*.bin;*.cue|All files (*.*)|*.*';"
                  "if ($d.ShowDialog($o) -eq 'OK') { [Console]::OutputEncoding = [Text.Encoding]::UTF8;"
                  " [Console]::Out.Write($d.FileName) }" % title.replace("'", "''"))
        commands = [["powershell", "-NoProfile", "-STA", "-Command", script]]
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW}
    else:
        commands = [["zenity", "--file-selection", "--title=" + title,
                     "--file-filter=Disc images | *.iso *.ISO *.chd *.CHD *.bin *.BIN *.cue *.CUE"],
                    ["kdialog", "--getopenfilename", os.path.expanduser("~"), "*.iso *.chd *.bin *.cue|Disc images",
                     "--title", title]]
        extra = {}
    for command in commands:
        if not shutil.which(command[0]):
            continue
        result = subprocess.run(command, capture_output=True, stdin=subprocess.DEVNULL, **extra)
        path = result.stdout.decode("utf-8", "surrogateescape").strip("\r\n")
        return path if result.returncode == 0 and path else None
    return None


def default_data_dir(exe: str) -> str:
    """Where Layered keeps pc_settings.ini and the shared memcard: port/layered_main.cpp's ResolvePaths."""
    env = os.environ.get("RECOMPLAUNCHER_DATA")
    if env:
        return env
    if PLATFORM == "windows":
        return os.path.dirname(exe)
    if os.environ.get("XDG_DATA_HOME"):
        return os.path.join(os.environ["XDG_DATA_HOME"], "layered")
    if os.environ.get("HOME"):
        return os.path.join(os.environ["HOME"], ".local", "share", "layered")
    return os.path.dirname(exe)


# ------------------------------------------------------------------ the launcher

class Launcher:
    def __init__(self, repo: str = REPO, exe: str = None, data: str = None,
                 release: bool = None, verify_lift: bool = False):
        self.repo = os.path.abspath(repo)
        self.build_script = os.path.join(self.repo, "scripts", "build_layered.py")
        self.release = not os.path.isfile(self.build_script) if release is None else bool(release)
        self.verify_lift = bool(verify_lift)
        self.exe = os.path.abspath(exe or os.path.join(self.repo, EXE_NAME if self.release else
                                                       os.path.join("build", EXE_NAME)))
        self.folder = os.path.abspath(data or default_data_dir(self.exe))
        self.ui = os.path.join(HERE, "ui")
        self.work = os.path.join(self.repo, "build", "launcher")
        self.build_log = os.path.join(self.work, "build.log")
        self.state_file = os.path.join(self.work, "state.json")
        self.build_pid = os.path.join(self.work, "build.pid")      # the running step's (its process group's)
        self.game_pid = os.path.join(self.work, "game.pid")
        self.game_log = os.path.join(self.folder, "layered.log")
        self.meta = {}                  # games/<id>/game.json, a source checkout's (the default disc, the version)
        for g in GAMES:
            try:
                with open(os.path.join(self.repo, "games", g["id"], "game.json"), encoding="utf-8") as handle:
                    self.meta[g["id"]] = json.load(handle)
            except (OSError, ValueError):
                self.meta[g["id"]] = {}
        self.version = next((m["version"] for m in self.meta.values() if m.get("version")), "")
        with open(os.path.join(HERE, "settings.json"), encoding="utf-8") as handle:
            self.catalog = json.load(handle)
        self.lock = threading.RLock()
        self.chosen = {}                # gid: the disc path last given this run (POST /api/disc)
        self.disc_cache = {}
        self.list_cache = (None, set())  # ((mtime, size), the games `layered --list-games` names)
        self.game_proc = None
        self.game_running_id = None
        self.last_exit = None
        self.textures = {"dir": None, "files": 0, "at": 0.0, "busy": False}
        # the build
        self.steps = None               # [status] of this run's build; None: from state.json
        self.seconds = [None] * len(STEPS)
        self.current = None
        self.log = collections.deque(maxlen=LOG_LINES)
        self.error = None
        self.started = self.finished = self.began = None
        self.building = False
        self.stopping = False
        self.proc = None

    # -- paths

    @property
    def settings_path(self) -> str:
        return os.path.join(self.folder, "pc_settings.ini")

    def texture_dir(self, values: dict) -> str:
        # A relative texture_pack_dir is the game's: relative to its working directory, the exe's folder.
        if values.get("texture_pack_dir"):
            return os.path.join(os.path.dirname(self.exe), values["texture_pack_dir"])
        return os.path.join(self.folder, "texture pack")

    # -- state

    def disc(self, gid: str) -> dict:
        game = game_by_id(gid)
        path = self.chosen.get(gid)
        if path is None:
            path = read_settings(self.settings_path).get(game["setting"])
            # (the game resolves a relative one from its own folder, its working directory)
            path = os.path.join(os.path.dirname(self.exe), path) if path else None
        if not path and self.meta[gid].get("iso"):
            default = os.path.normpath(os.path.join(self.repo, "games", gid, self.meta[gid]["iso"]))
            path = default if os.path.exists(default) else None
        path = os.path.abspath(path) if path else None
        try:
            stat = os.stat(path) if path else None
            key = (gid, path, stat.st_size, stat.st_mtime_ns) if stat else None
        except OSError:
            key = None
        if key and key in self.disc_cache:
            return dict(self.disc_cache[key])
        info = check_disc(path, game)
        if key:
            self.disc_cache[key] = info
        return dict(info)

    def built_games(self) -> set:
        """The games compiled into the executable (its --list-games), asked again only when it changes."""
        try:
            stat = os.stat(self.exe)
        except OSError:
            return set()
        stamp = (stat.st_mtime_ns, stat.st_size)
        if self.list_cache[0] != stamp:
            try:
                out = subprocess.run([self.exe, "--list-games"], capture_output=True, timeout=20,
                                     stdin=subprocess.DEVNULL).stdout.decode("utf-8", "replace")
                found = {line.split("\t", 1)[0] for line in out.splitlines() if "\t" in line} & set(GAME_IDS)
            except (OSError, subprocess.SubprocessError):
                found = set()
            self.list_cache = (stamp, found)
        return set(self.list_cache[1])

    @property
    def game_running(self) -> bool:
        if self.game_proc is not None and self.game_proc.poll() is None:
            return True
        # (one an earlier launcher run started: it outlives the launcher's window)
        pid = read_pid(self.game_pid)
        return pid is not None and same_file(process_exe(pid), self.exe)

    def texture_files(self, folder: str) -> int:
        """The pack's image count, counted in a worker (a big folder takes seconds) at most every 5 s."""
        with self.lock:
            known = self.textures
            if not known["busy"] and (known["dir"] != folder or time.time() - known["at"] > 5):
                known["busy"] = True
                threading.Thread(target=self._count_textures, args=(folder,), daemon=True).start()
            return known["files"] if known["dir"] == folder else 0

    def _count_textures(self, folder: str) -> None:
        files = 0
        try:
            for _, _, names in os.walk(folder):
                files += sum(1 for n in names if n.lower().endswith((".png", ".dds")))
                if files >= TEXTURE_CAP:
                    break
        finally:
            with self.lock:
                self.textures = {"dir": folder, "files": min(files, TEXTURE_CAP), "at": time.time(), "busy": False}

    def settings_object(self) -> dict:
        return {"path": self.settings_path, "values": read_settings(self.settings_path), "locked": self.game_running}

    def command(self, gid: str, disc_path: str) -> list:
        """The game's start: its --title and disc, and this launcher's data folder (the shared memcard)."""
        return [self.exe, "--title", gid, "--disc", disc_path or "", "--data", self.folder]

    def _discs(self) -> dict:
        return {g["id"]: self.disc(g["id"]) for g in GAMES}

    def _build_games(self, discs: dict) -> list:
        """The games a build covers: those with a verified disc."""
        return [gid for gid in GAME_IDS if discs[gid]["status"] == "verified"]

    def _done(self, discs: dict) -> list:
        """The steps state.json records done for these discs."""
        try:
            with open(self.state_file, encoding="utf-8") as handle:
                saved = json.load(handle)
            return saved["done"] if saved.get("discs") == self._stamp(discs) else []
        except (OSError, ValueError, KeyError, TypeError):
            return []

    def _stamp(self, discs: dict):
        stamp = {}
        for gid in self._build_games(discs):
            try:
                stat = os.stat(discs[gid]["path"])
                stamp[gid] = {"path": discs[gid]["path"], "size": stat.st_size, "mtime": stat.st_mtime}
            except (OSError, TypeError):
                return None
        return stamp or None

    def _save_done(self, discs: dict, done: list) -> None:
        os.makedirs(self.work, exist_ok=True)
        with open(self.state_file, "w", encoding="utf-8") as handle:
            json.dump({"discs": self._stamp(discs), "done": done}, handle, indent=1)

    def build_object(self, discs: dict) -> dict:
        with self.lock:
            if self.steps is None:
                done = self._done(discs)
                statuses = ["done" if s[0] in done else "waiting" for s in STEPS]
            else:
                statuses = list(self.steps)
            total = sum(s[2] for s in STEPS)
            percent = int(100 * sum(s[2] for s, st in zip(STEPS, statuses) if st == "done") / total)
            try:
                built_at = os.stat(self.exe).st_mtime
            except OSError:
                built_at = None
            end = time.time() if self.building else self.finished
            seconds = list(self.seconds)
            if self.building and self.current is not None:      # the running step's time so far
                seconds[self.current] = round(time.time() - self.began, 1)
            return {
                "exe": self.exe, "exists": built_at is not None, "built_at": built_at, "running": self.building,
                "games": self._build_games(discs),
                "steps": [{"id": s[0], "name": s[1], "status": st, "seconds": sec}
                          for s, st, sec in zip(STEPS, statuses, seconds)],
                "current": self.current, "percent": percent, "log": list(self.log)[-60:], "error": self.error,
                "elapsed": end - self.started if self.started and end else None, "log_path": self.build_log,
            }

    def _poll_game(self) -> None:
        """Notes how the game this run started ended, once."""
        proc = self.game_proc
        if proc is not None and proc.poll() is not None and self.game_running_id:
            game = game_by_id(self.game_running_id)
            code = proc.returncode
            self.last_exit = {"game": game["id"], "code": code,
                              "message": exit_message(game, code) or (
                                  None if code == 0 else
                                  "%s stopped with exit code %s. Its log says why." % (game["title"], code))}
            self.game_running_id = None
            write_pid(self.game_pid, None)

    def state(self) -> dict:
        with self.lock:
            self._poll_game()
        discs = self._discs()
        settings = self.settings_object()
        texture_dir = self.texture_dir(settings["values"])
        files = self.texture_files(texture_dir)
        build = self.build_object(discs)
        built = self.built_games() if build["exists"] else set()
        running = self.game_running
        idle = not build["running"] and not running
        games = []
        for g in GAMES:
            disc = discs[g["id"]]
            games.append({
                "id": g["id"], "title": g["title"], "short": g["short"], "serial": g["serial"],
                "executable": g["executable"], "disc": disc, "built": g["id"] in built,
                "ready": idle and g["id"] in built and disc["status"] == "verified",
                "command": self.command(g["id"], disc["path"]),
            })
        last = settings["values"].get("last_game")
        return {
            "mode": "release" if self.release else "dev",
            "app": {"title": "Layered", "codename": "LAYERED", "version": self.version},
            "platform": PLATFORM,
            "games": games,
            "last_game": last if last in GAME_IDS else None,
            "build": build,
            "settings": settings,
            "catalog": self.catalog,
            "data_dir": self.folder,
            "texture_pack": {"dir": texture_dir, "exists": os.path.isdir(texture_dir), "files": files},
            "game_running": running,
            "running_game": self.game_running_id if running else None,
            "last_exit": self.last_exit,
            "ready": any(g["ready"] for g in games),
        }

    # -- the API's actions

    @staticmethod
    def _game(body: dict) -> dict:
        game = game_by_id(body.get("game"))
        if game is None:
            raise ApiError(400, "Pick a game: %s." % " or ".join(repr(g) for g in GAME_IDS))
        return game

    def set_disc(self, body: dict) -> dict:
        game = self._game(body)
        path = body.get("path")
        if not isinstance(path, str) or not path.strip():
            raise ApiError(400, "Give the path of the %s disc image." % game["title"])
        path = os.path.abspath(os.path.expanduser(path.strip()))
        if any(c in path for c in "\r\n\0"):
            raise ApiError(400, "A path must be one line of text.")
        with self.lock:
            if self.game_running:
                raise ApiError(409, "Close the game before changing a disc.")
            self.chosen[game["id"]] = path
            self.disc_cache.clear()     # (a pick checks again: a CHD's libchdr may be buildable now)
        disc = self.disc(game["id"])    # (not under the lock: a first CHD builds libchdr, which takes a while)
        if disc["status"] == "verified":
            self._store({game["setting"]: path})
        return {"game": game["id"], "disc": disc}

    def _store(self, changes: dict) -> dict:
        """Read-modify-write of the settings file; a None value removes its key."""
        with self.lock:
            if self.game_running:
                raise ApiError(409, "The game is running and keeps its own copy of the settings. Close it first.")
            for key in DISC_KEYS & changes.keys():
                disc = changes[key]
                if disc and DISC_CODEC != "utf-8" and disc.encode(DISC_CODEC, "replace").decode(DISC_CODEC) != disc:
                    raise ApiError(400, "The game can't open a disc image whose path has characters outside this "
                                        "PC's language setting. Move it to a folder with a plain name, like C:\\Games.")
            values = read_settings(self.settings_path)
            for key, value in changes.items():
                if value is None:
                    values.pop(key, None)
                else:
                    values[key] = value
            write_settings(self.settings_path, values)
            return self.settings_object()

    def set_setting(self, body: dict) -> dict:
        key, value = body.get("key"), body.get("value")
        validate(self.catalog, key, value)
        return {"settings": self._store({key: _trim(value) if value is not None else None})}

    def defaults(self, body: dict) -> dict:
        tab = next((t for t in self.catalog["tabs"] if t["id"] == body.get("tab")), None)
        if tab is None:
            raise ApiError(400, "There's no settings tab called %r." % (body.get("tab"),))
        # (rows shown on another screen - the texture pack's on MODS - keep their values)
        return {"settings": self._store({row["key"]: None for row in tab["rows"] if "screen" not in row})}

    def commands(self, discs: dict) -> dict:
        """scripts/build_layered.py's steps for the games with a verified disc."""
        games = self._build_games(discs)
        common = ["--games", "both" if len(games) == len(GAME_IDS) else games[0]]
        for gid in games:
            common += [game_by_id(gid)["build_flag"], discs[gid]["path"]]
        base = [sys.executable, self.build_script]
        return {
            "extract": base + ["extract"] + common,
            "analyze": base + ["analyze"] + common,
            "lift": base + ["lift"] + common + (["--verify"] if self.verify_lift else []),
            "generate": base + ["generate"] + common,
            "compile": base + ["build"] + common,
        }

    def start_build(self, body: dict) -> dict:
        if self.release:
            raise ApiError(409, "This is a prebuilt release; building is not needed.")
        start = body.get("from", "start")
        if start not in ("start", "resume"):
            raise ApiError(400, "Start the build from \"start\" or \"resume\".")
        with self.lock:
            if self.building:
                raise ApiError(409, "A build is already running.")
            if self.game_running:
                raise ApiError(409, "Close the game before building.")
            discs = self._discs()
            if not self._build_games(discs):
                raise ApiError(400, "Choose a verified disc image for Armored Core 3 or Silent Line first.")
            self._stop_orphan()
            done = self._done(discs) if start == "resume" else []
            first = next((i for i, s in enumerate(STEPS) if s[0] not in done), 0)
            if first == 0:
                done = []
            self._save_done(discs, done)
            self.steps = ["done" if i < first else "waiting" for i in range(len(STEPS))]
            self.seconds = [None] * len(STEPS)
            self.log.clear()
            self.error = self.finished = None
            self.started = time.time()
            self.building, self.stopping = True, False
        threading.Thread(target=self._build, args=(first, discs, done), daemon=True).start()
        return {"ok": True}

    def _stop_orphan(self) -> None:
        """Stops a step an earlier launcher run left running (it was killed outright), before it races this build."""
        pid = read_pid(self.build_pid)
        if pid is None:
            return
        leader = process_exe(pid)
        if leader is not None:
            ours = same_file(leader, sys.executable)
        else:       # (its leader gone: a group still using its id can only be the leader's children)
            try:
                os.killpg(pid, 0)
                ours = PLATFORM == "linux"
            except (OSError, AttributeError):
                ours = False
        if ours:
            kill_tree(pid)
        write_pid(self.build_pid, None)

    def _line(self, text: str, log) -> None:
        self.log.append(text)
        log.write(text + "\n")
        log.flush()

    def _build(self, first: int, discs: dict, done: list) -> None:
        try:
            self._run_steps(first, discs, done)
        except Exception as exc:  # (never leave the launcher stuck "building")
            traceback.print_exc()
            with self.lock:
                self.error = "The build stopped on an error in the launcher: %s" % exc
                if self.current is not None:
                    self.steps[self.current] = "failed"
                self.building, self.current, self.finished = False, None, time.time()

    def _run_steps(self, first: int, discs: dict, done: list) -> None:
        os.makedirs(self.work, exist_ok=True)
        env = dict(os.environ, PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8")
        commands = self.commands(discs)
        with open(self.build_log, "a", encoding="utf-8", errors="backslashreplace") as log:
            self._line("=== %s: build %s from %s ===" % (time.strftime("%Y-%m-%d %H:%M:%S"),
                                                         " + ".join(self._build_games(discs)), STEPS[first][1]), log)
            for i in range(first, len(STEPS)):
                step_id, name, _ = STEPS[i]
                with self.lock:
                    if self.stopping:      # (stopped between two steps)
                        self.steps[i] = "stopped"
                        break
                    self.current, self.steps[i] = i, "running"
                    began = self.began = time.time()
                why = None
                self._line("--- %s" % name, log)
                try:
                    if step_id == "disc":
                        code = 0
                        for gid in self._build_games(discs):
                            checked = check_disc(discs[gid]["path"], game_by_id(gid))
                            self._line(checked["message"], log)
                            if checked["status"] != "verified":
                                code, why = 1, checked["message"]
                    else:
                        self._line("$ " + subprocess.list2cmdline(commands[step_id]), log)
                        proc = subprocess.Popen(commands[step_id], cwd=self.repo, env=env, stdin=subprocess.DEVNULL,
                                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                                encoding="utf-8", errors="replace", **group_flags())
                        with self.lock:
                            self.proc = proc
                            write_pid(self.build_pid, proc.pid)
                            if self.stopping:
                                kill_tree(proc.pid)
                        with proc.stdout:
                            for line in proc.stdout:
                                self._line(line.rstrip("\n"), log)
                        code = proc.wait()
                        write_pid(self.build_pid, None)
                except OSError as exc:
                    self._line(str(exc), log)
                    code = -1
                with self.lock:
                    self.proc = None
                    self.seconds[i] = round(time.time() - began, 1)
                    if self.stopping:
                        self.steps[i] = "stopped"
                        self._line("--- stopped", log)
                        break
                    if code != 0:
                        self.steps[i] = "failed"
                        self.error = why or "%s failed (exit code %s). The log's last lines say why." % (name, code)
                        self._line("--- " + self.error, log)
                        break
                    self.steps[i] = "done"
                    done.append(step_id)
                    self._save_done(discs, done)
            with self.lock:
                if self.steps[-1] == "done":
                    self._line("=== built %s ===" % self.exe, log)
                self.building = False
                self.current = None
                self.finished = time.time()

    def stop_build(self, body: dict = None) -> dict:
        with self.lock:
            if not self.building:
                raise ApiError(409, "No build is running.")
            self.stopping = True
            if self.proc is not None:
                kill_tree(self.proc.pid)
        return {"ok": True}

    def play(self, body: dict) -> dict:
        game = self._game(body)
        with self.lock:
            state = self.state()
            entry = next(g for g in state["games"] if g["id"] == game["id"])
            if not entry["ready"]:
                why = ("The game is already running." if state["game_running"] else
                       "A build is running." if state["build"]["running"] else
                       "Build the port first." if not state["build"]["exists"] else
                       "Choose a verified %s disc image first." % game["title"]
                       if entry["disc"]["status"] != "verified" else
                       "This build doesn't include %s. Build it again with its disc." % game["title"])
                raise ApiError(409, why)
            changes = {"last_game": game["id"]}
            if state["settings"]["values"].get(game["setting"]) != entry["disc"]["path"]:
                changes[game["setting"]] = entry["disc"]["path"]
            self._store(changes)
            if PLATFORM == "windows":
                flags = {"creationflags": subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP}
            else:
                flags = {"start_new_session": True}
            os.makedirs(self.folder, exist_ok=True)
            with open(self.game_log, "wb") as log:     # (the child keeps its own handle)
                self.game_proc = subprocess.Popen(entry["command"], cwd=os.path.dirname(self.exe),
                                                  stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                                                  **flags)
            self.game_running_id = game["id"]
            self.last_exit = None
            write_pid(self.game_pid, self.game_proc.pid)
        return {"ok": True, "command": entry["command"]}

    def open(self, body: dict) -> dict:
        what = body.get("what")
        if what in ("settings_folder", "saves", "texture_pack"):
            path = {"settings_folder": self.folder, "saves": os.path.join(self.folder, "memcard"),
                    "texture_pack": self.texture_dir(read_settings(self.settings_path))}[what]
            os.makedirs(path, exist_ok=True)
        elif what == "log" or what == "build_log":
            path = self.game_log if what == "log" else self.build_log
            if not os.path.exists(path):
                raise ApiError(404, "There's no log there yet.")
        else:
            raise ApiError(400, "The launcher can open the data folder, the saves, the texture pack folder or a log.")
        open_with_os(path)
        return {"ok": True}

    def browse(self, body: dict) -> dict:
        return {"game": self._game(body)["id"],
                "path": pick_file("Choose your %s disc image" % self._game(body)["title"])}


# ------------------------------------------------------------------ HTTP

ROUTES = {
    ("GET", "/api/state"): lambda launcher, body: launcher.state(),
    ("POST", "/api/disc"): Launcher.set_disc,
    ("POST", "/api/disc/browse"): Launcher.browse,
    ("POST", "/api/build"): Launcher.start_build,
    ("POST", "/api/build/stop"): Launcher.stop_build,
    ("POST", "/api/settings"): Launcher.set_setting,
    ("POST", "/api/settings/defaults"): Launcher.defaults,
    ("POST", "/api/play"): Launcher.play,
    ("POST", "/api/open"): Launcher.open,
    ("POST", "/api/exit"): lambda launcher, body: {"ok": True},
}


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "Affogato"
    timeout = 30            # (a request that never finishes sending its body)

    def log_message(self, format, *args):  # noqa: A002 (quiet: the console is the player's)
        pass

    def do_GET(self):
        self.handle_request("GET")

    def do_POST(self):
        self.handle_request("POST")

    def send(self, status: int, data: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def send_json(self, status: int, payload: dict) -> None:
        self.send(status, json.dumps(payload).encode("utf-8"), "application/json")

    def handle_request(self, method: str) -> None:
        server = self.server
        port = server.server_address[1]
        # (DNS rebinding: another site's name pointed at 127.0.0.1 sends its own Host)
        if self.headers.get("Host", "") not in ("127.0.0.1:%d" % port, "localhost:%d" % port):
            return self.send_json(403, {"error": "This launcher only answers on localhost."})
        path = self.path.split("?", 1)[0]
        if path.startswith("/api/"):
            token = self.headers.get("X-Affogato-Token", "").encode("utf-8", "surrogateescape")
            if not hmac.compare_digest(token, server.token.encode()):
                return self.send_json(403, {"error": "Missing or wrong launcher token."})
            route = ROUTES.get((method, path))
            if route is None:
                return self.send_json(404, {"error": "There's no such API call."})
            try:
                body = self.read_body() if method == "POST" else {}
                payload = route(server.launcher, body)
                self.send_json(200, payload)
            except ApiError as exc:
                return self.send_json(exc.status, {"error": exc.message})
            except Exception:
                traceback.print_exc()
                return self.send_json(500, {"error": "The launcher hit an error. Its console says more."})
            if path == "/api/exit":
                server.exit.set()
                threading.Thread(target=server.shutdown, daemon=True).start()
            return None
        static = server.static.get(path) if method == "GET" else None
        if static is None:
            return self.send_json(404, {"error": "Not found."})
        file, content_type = static
        try:
            with open(file, "rb") as handle:
                data = handle.read()
        except OSError:
            return self.send_json(404, {"error": "Not found."})
        if content_type.startswith("text/html"):
            data = data.replace(b"{{TOKEN}}", server.token.encode())
        return self.send(200, data, content_type)

    def read_body(self) -> dict:
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            raise ApiError(400, "Bad Content-Length.")
        if length < 0 or length > MAX_BODY:
            raise ApiError(413, "The request is too large.")
        try:
            body = json.loads(self.rfile.read(length) or b"{}")
        except (ValueError, RecursionError):
            raise ApiError(400, "The request isn't valid JSON.")
        if not isinstance(body, dict):
            raise ApiError(400, "The request must be a JSON object.")
        return body


def make_server(launcher: Launcher, port: int = 0) -> http.server.ThreadingHTTPServer:
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    server.daemon_threads = True
    server.launcher = launcher
    server.token = secrets.token_urlsafe(24)
    server.exit = threading.Event()
    index = (os.path.join(launcher.ui, "index.html"), "text/html; charset=utf-8")
    server.static = {"/": index, "/index.html": index,
                     "/logo.svg": (os.path.join(launcher.repo, "docs", "brand", "logo",
                                                "layered-logo-dark.svg"), "image/svg+xml"),
                     "/icon.png": (os.path.join(launcher.repo, "assets", "icon.png"), "image/png")}
    server.static.update({"/fonts/" + f: (os.path.join(launcher.ui, "fonts", f), "font/woff2") for f in FONTS})
    return server


def find_browser():
    """A Chromium-family browser (for its --app window), or None."""
    for name in ("chromium", "chromium-browser", "google-chrome", "google-chrome-stable", "brave", "brave-browser",
                 "microsoft-edge", "microsoft-edge-stable", "msedge"):
        found = shutil.which(name)
        if found:
            return found
    if PLATFORM == "windows":
        for root in filter(None, (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles"),
                                  os.environ.get("LOCALAPPDATA"))):
            for relative in (r"Microsoft\Edge\Application\msedge.exe", r"Google\Chrome\Application\chrome.exe",
                             r"BraveSoftware\Brave-Browser\Application\brave.exe"):
                if os.path.exists(os.path.join(root, relative)):
                    return os.path.join(root, relative)
    return None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--exe", default=None, help="path to the prebuilt or built layered executable")
    parser.add_argument("--data", default=None,
                        help="the data folder (pc_settings.ini, the shared memcard); default: Layered's own")
    parser.add_argument("--release", action="store_true",
                        help="run in release mode (prebuilt binary: disc setup, settings and launch only)")
    parser.add_argument("--verify", action="store_true",
                        help="run full differential verification and structuring during the lift")
    parser.add_argument("--port", type=int, default=0, help="the port to listen on (0: any free one)")
    parser.add_argument("--no-window", action="store_true", help="don't open a browser window")
    args = parser.parse_args(argv)
    launcher = Launcher(exe=args.exe, data=args.data, release=True if args.release else None,
                        verify_lift=args.verify)
    server = make_server(launcher, args.port)
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    print("Affogato Launcher: %s" % url, flush=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    browser = None if args.no_window else find_browser()

    def leave(signum, frame):       # (a closed terminal or a kill: the finally below still stops the build)
        raise SystemExit(128 + signum)

    for name in ("SIGTERM", "SIGHUP", "SIGBREAK"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), leave)
    try:
        if browser:
            subprocess.run([browser, "--app=" + url, "--window-size=1280,720", "--no-first-run",
                            "--no-default-browser-check",
                            "--user-data-dir=" + os.path.join(launcher.work, "profile")])
        else:
            if not args.no_window:
                webbrowser.open(url)
            while not server.exit.wait(0.5):
                pass
    except KeyboardInterrupt:
        pass
    finally:
        with launcher.lock:
            if launcher.building:
                launcher.stop_build()
        server.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
