from __future__ import annotations

import os
import shlex
import signal
import subprocess
import threading
import time
from pathlib import Path
from typing import Any

from config import CONFIG_DIR, load_pid_state, pid_state_lock, save_pid_state
from models import GlobalSettings, MonitorAssignment
from monitors import detect_session_type, is_wayland_session


def _read_proc_stat_info(pid: int) -> tuple[str, int] | None:
    """Return (state_char, start_time_ticks) from /proc/<pid>/stat, or None if unavailable."""
    try:
        stat_text = Path(f"/proc/{pid}/stat").read_text(encoding="ascii", errors="ignore")
    except OSError:
        return None
    rparen = stat_text.rfind(")")
    if rparen < 0:
        return None
    fields = stat_text[rparen + 2 :].split()
    # After "(comm) ": fields[0] is state (field 3), fields[19] is starttime (field 22)
    if len(fields) < 20:
        return None
    try:
        return (fields[0], int(fields[19]))
    except ValueError:
        return None


def _is_engine_pid_alive(pid: int, expected_start_time: int | None = None) -> bool:
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
    except OSError:
        return False

    stat_info = _read_proc_stat_info(pid)
    if stat_info is None:
        return False
    state_char, start_ticks = stat_info
    if state_char == "Z":
        return False
    if expected_start_time is not None and expected_start_time > 0 and start_ticks != expected_start_time:
        return False

    cmdline_path = Path(f"/proc/{pid}/cmdline")
    try:
        raw = cmdline_path.read_bytes()
    except OSError:
        return False
    if not raw:
        return False

    argv0 = raw.split(b"\x00", 1)[0]
    exe_name = os.path.basename(argv0)
    return exe_name == b"linux-wallpaperengine"


def _terminate_pid(pid: int, timeout: float = 2.0, expected_start_time: int | None = None) -> None:
    if not _is_engine_pid_alive(pid, expected_start_time):
        return
    try:
        # Kill entire process group so CEF child processes also terminate cleanly
        os.killpg(os.getpgid(pid), signal.SIGINT)
    except OSError:
        try:
            os.kill(pid, signal.SIGINT)
        except OSError:
            return

    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not _is_engine_pid_alive(pid, expected_start_time):
            return
        time.sleep(0.06)

    if not _is_engine_pid_alive(pid, expected_start_time):
        return
    try:
        os.killpg(os.getpgid(pid), signal.SIGTERM)
    except OSError:
        try:
            os.kill(pid, signal.SIGTERM)
        except OSError:
            return

    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        if not _is_engine_pid_alive(pid, expected_start_time):
            return
        time.sleep(0.06)

    if not _is_engine_pid_alive(pid, expected_start_time):
        return
    try:
        os.killpg(os.getpgid(pid), signal.SIGKILL)
    except OSError:
        pass


class EngineManager:
    """Manages linux-wallpaperengine background processes (per-monitor or root mode) and preview window."""

    def __init__(self) -> None:
        self._lock = threading.RLock()
        self._preview_proc: subprocess.Popen[bytes] | None = None
        self._preview_start_time: int | None = None
        self._managed_procs: dict[int, subprocess.Popen[bytes]] = {}
        self._state: dict[str, dict[str, Any]] = {}
        self.refresh_running_state()

    def _reap_managed_procs(self) -> None:
        """Reap any child Popen handles spawned by this GUI that have already exited (avoids zombies)."""
        for pid in list(self._managed_procs):
            proc = self._managed_procs[pid]
            if proc.poll() is not None:
                self._managed_procs.pop(pid, None)
        if self._preview_proc is not None and self._preview_proc.poll() is not None:
            self._preview_proc = None
            self._preview_start_time = None

    def _refresh_running_state_locked(self) -> dict[str, dict[str, Any]]:
        self._reap_managed_procs()
        raw = load_pid_state(locked=True)
        alive: dict[str, dict[str, Any]] = {}
        for key, entry in raw.items():
            if not isinstance(entry, dict):
                continue
            pid = int(entry.get("pid", 0))
            raw_start = entry.get("start_time")
            start_time = int(raw_start) if isinstance(raw_start, int) else None
            if _is_engine_pid_alive(pid, start_time):
                alive[key] = entry
        self._state = alive
        if len(alive) != len(raw):
            save_pid_state(alive, locked=True)
        return dict(alive)

    def refresh_running_state(self) -> dict[str, dict[str, Any]]:
        with self._lock, pid_state_lock():
            return self._refresh_running_state_locked()

    def is_monitor_running(self, monitor_name: str, *, refresh: bool = True) -> bool:
        with self._lock:
            if refresh:
                self.refresh_running_state()
            if monitor_name in self._state:
                return True
            root_entry = self._state.get("__root__")
            if root_entry and monitor_name in root_entry.get("monitors", {}):
                return True
            return False

    def get_running_wallpaper(self, monitor_name: str, *, refresh: bool = True) -> str:
        with self._lock:
            if refresh:
                self.refresh_running_state()
            if monitor_name in self._state:
                return str(self._state[monitor_name].get("wallpaper_path", ""))
            root_entry = self._state.get("__root__")
            if root_entry:
                return str(root_entry.get("monitors", {}).get(monitor_name, ""))
            return ""

    def any_running(self, *, refresh: bool = True) -> bool:
        with self._lock:
            if refresh:
                self.refresh_running_state()
            return bool(self._state)

    def _build_env(self) -> dict[str, str]:
        env = os.environ.copy()
        env.pop("GDK_DEBUG", None)
        env["XDG_SESSION_TYPE"] = detect_session_type()
        env.setdefault("__GL_THREADED_OPTIMIZATIONS", "0")
        return env

    def _common_args(self, settings: GlobalSettings) -> list[str]:
        cmd = [settings.binary_path]
        if settings.assets_dir and Path(settings.assets_dir).is_dir():
            cmd += ["--assets-dir", settings.assets_dir]
        if is_wayland_session():
            cmd += ["--layer", settings.wayland_layer]
            if not settings.no_fullscreen_pause:
                if settings.wayland_fullscreen_pause_only_active:
                    cmd.append("--fullscreen-pause-only-active")
                for app_id in settings.wayland_fullscreen_pause_ignore_appids:
                    cleaned = app_id.strip()
                    if cleaned:
                        cmd += ["--fullscreen-pause-ignore-appid", cleaned]
        else:
            cmd += ["--x11-mode", settings.x11_mode]
            if settings.mouse_passthrough:
                cmd.append("--mouse-passthrough")
        if settings.hwdec and settings.hwdec != "auto":
            cmd += ["--hwdec", settings.hwdec]
        if settings.disable_mouse:
            cmd.append("--disable-mouse")
        if settings.disable_parallax:
            cmd.append("--disable-parallax")
        if settings.no_fullscreen_pause:
            cmd.append("--no-fullscreen-pause")
        if settings.no_automute:
            cmd.append("--noautomute")
        if settings.disable_particles:
            cmd.append("--disable-particles")
        return cmd

    def build_monitor_command(
        self,
        monitor_name: str,
        assignment: MonitorAssignment,
        settings: GlobalSettings,
    ) -> list[str]:
        cmd = self._common_args(settings)
        cmd += ["--fps", str(assignment.fps)]
        if assignment.silent:
            cmd.append("--silent")
        else:
            cmd += ["--volume", str(assignment.volume)]

        for k, v in assignment.get_overrides_for(assignment.wallpaper_path).items():
            cmd += ["--set-property", f"{k}={v}"]

        cmd += [
            "--screen-root",
            monitor_name,
            "--scaling",
            assignment.scaling,
        ]
        if assignment.scaling == "fit":
            cmd += ["--clamp", "border"]
        cmd += [
            "--bg",
            assignment.wallpaper_path,
        ]
        return cmd

    def build_root_combined_command(
        self,
        assignments: dict[str, MonitorAssignment],
        settings: GlobalSettings,
    ) -> list[str]:
        active = [(m, a) for m, a in assignments.items() if a.wallpaper_path]
        if not active:
            return []
        cmd = self._common_args(settings)
        first = active[0][1]
        cmd += ["--fps", str(first.fps)]
        if all(a.silent for _, a in active):
            cmd.append("--silent")
        else:
            cmd += ["--volume", str(first.volume)]

        seen_props: set[str] = set()
        for _, a in active:
            for k, v in a.get_overrides_for(a.wallpaper_path).items():
                if k not in seen_props:
                    seen_props.add(k)
                    cmd += ["--set-property", f"{k}={v}"]

        for mname, a in active:
            cmd += ["--screen-root", mname, "--scaling", a.scaling]
            if a.scaling == "fit":
                cmd += ["--clamp", "border"]
            cmd += ["--bg", a.wallpaper_path]
        return cmd

    def build_cli_snippet(
        self,
        assignments: dict[str, MonitorAssignment],
        settings: GlobalSettings,
    ) -> str:
        active = {m: a for m, a in assignments.items() if a.wallpaper_path}
        if not active:
            return ""
        session_type = detect_session_type()
        env_prefix = f"XDG_SESSION_TYPE={session_type} __GL_THREADED_OPTIMIZATIONS=0 "
        if not is_wayland_session() and settings.x11_mode == "root":
            cmd = self.build_root_combined_command(active, settings)
            return env_prefix + shlex.join(cmd)
        lines: list[str] = []
        for mname, assign in active.items():
            cmd = self.build_monitor_command(mname, assign, settings)
            lines.append(env_prefix + shlex.join(cmd) + " &")
        return "\n".join(lines)

    def _validate_binary(self, settings: GlobalSettings) -> str | None:
        b = Path(settings.binary_path)
        if not b.is_file() or not os.access(b, os.X_OK):
            return f"找不到可執行的 linux-wallpaperengine：{settings.binary_path}"
        return None

    def apply_monitor(
        self,
        monitor_name: str,
        assignment: MonitorAssignment,
        settings: GlobalSettings,
        all_assignments: dict[str, MonitorAssignment] | None = None,
    ) -> tuple[bool, str]:
        err = self._validate_binary(settings)
        if err:
            return False, err
        if not assignment.wallpaper_path or not Path(assignment.wallpaper_path).is_dir():
            return False, "桌布路徑不存在"

        # Root pixmap mode shares one X11 root pixmap across all screens (X11 only)
        if not is_wayland_session() and settings.x11_mode == "root":
            merged = dict(all_assignments or {})
            merged[monitor_name] = assignment
            return self.apply_all(merged, settings)

        # Stop any legacy combined root process or existing process on this monitor
        self.stop_monitor(monitor_name)
        root_to_kill: tuple[int, int | None] | None = None
        with self._lock, pid_state_lock():
            self._refresh_running_state_locked()
            root_entry = self._state.pop("__root__", None)
            if root_entry:
                root_pid = int(root_entry.get("pid", 0))
                raw_st = root_entry.get("start_time")
                root_to_kill = (root_pid, int(raw_st) if isinstance(raw_st, int) else None)
                save_pid_state(self._state, locked=True)
        if root_to_kill is not None:
            _terminate_pid(root_to_kill[0], expected_start_time=root_to_kill[1])
            with self._lock:
                self._reap_managed_procs()

        cmd = self.build_monitor_command(monitor_name, assignment, settings)
        log_dir = CONFIG_DIR / "logs"
        log_dir.mkdir(parents=True, exist_ok=True)
        log_file = log_dir / f"{monitor_name}.log"

        try:
            with open(log_file, "wb") as fh:
                proc = subprocess.Popen(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    stdout=fh,
                    stderr=subprocess.STDOUT,
                    env=self._build_env(),
                    start_new_session=True,
                    close_fds=True,
                )
        except Exception as exc:
            return False, f"啟動失敗：{exc}"

        # Quick 0.25s check to catch immediate crash/bad args
        time.sleep(0.25)
        if proc.poll() is not None:
            tail = ""
            try:
                lines = log_file.read_text(encoding="utf-8", errors="replace").splitlines()
                tail = "\n".join(lines[-5:])
            except Exception:
                pass
            return False, f"桌布啟動後立即退出 (code={proc.returncode})\n{tail}"

        stat_info = _read_proc_stat_info(proc.pid)
        start_ticks = stat_info[1] if stat_info else 0

        with self._lock, pid_state_lock():
            self._managed_procs[proc.pid] = proc
            self._refresh_running_state_locked()
            self._state[monitor_name] = {
                "pid": proc.pid,
                "start_time": start_ticks,
                "wallpaper_path": assignment.wallpaper_path,
                "log": str(log_file),
            }
            save_pid_state(self._state, locked=True)
        return True, f"已套用到 {monitor_name}"

    def apply_all(
        self,
        assignments: dict[str, MonitorAssignment],
        settings: GlobalSettings,
    ) -> tuple[bool, str]:
        err = self._validate_binary(settings)
        if err:
            return False, err

        active = {m: a for m, a in assignments.items() if a.wallpaper_path and Path(a.wallpaper_path).is_dir()}
        if not active:
            return False, "尚未為任何螢幕選擇桌布"

        if not is_wayland_session() and settings.x11_mode == "root":
            self.stop_all()
            cmd = self.build_root_combined_command(active, settings)
            log_dir = CONFIG_DIR / "logs"
            log_dir.mkdir(parents=True, exist_ok=True)
            log_file = log_dir / "root.log"
            try:
                with open(log_file, "wb") as fh:
                    proc = subprocess.Popen(
                        cmd,
                        stdin=subprocess.DEVNULL,
                        stdout=fh,
                        stderr=subprocess.STDOUT,
                        env=self._build_env(),
                        start_new_session=True,
                        close_fds=True,
                    )
            except Exception as exc:
                return False, f"啟動失敗：{exc}"
            time.sleep(0.25)
            if proc.poll() is not None:
                tail = ""
                try:
                    lines = log_file.read_text(encoding="utf-8", errors="replace").splitlines()
                    tail = "\n".join(lines[-5:])
                except Exception:
                    pass
                return False, f"Root 模式啟動失敗 (code={proc.returncode})\n{tail}"

            stat_info = _read_proc_stat_info(proc.pid)
            start_ticks = stat_info[1] if stat_info else 0

            with self._lock, pid_state_lock():
                self._managed_procs[proc.pid] = proc
                self._refresh_running_state_locked()
                self._state["__root__"] = {
                    "pid": proc.pid,
                    "start_time": start_ticks,
                    "monitors": {m: a.wallpaper_path for m, a in active.items()},
                    "log": str(log_file),
                }
                save_pid_state(self._state, locked=True)
            return True, f"已套用到 {len(active)} 個螢幕 (root 模式)"

        errors: list[str] = []
        applied = 0
        for mname, assign in active.items():
            ok, msg = self.apply_monitor(mname, assign, settings)
            if ok:
                applied += 1
            else:
                errors.append(f"{mname}: {msg}")

        if errors:
            return False, "\n".join(errors)
        return True, f"已套用到 {applied} 個螢幕"

    def stop_monitor(self, monitor_name: str) -> None:
        to_kill: tuple[int, int | None] | None = None
        with self._lock, pid_state_lock():
            self._refresh_running_state_locked()
            entry = self._state.pop(monitor_name, None)
            if entry is None:
                root_entry = self._state.get("__root__")
                if root_entry and monitor_name in root_entry.get("monitors", {}):
                    entry = self._state.pop("__root__", None)
            if entry:
                pid = int(entry.get("pid", 0))
                raw_st = entry.get("start_time")
                to_kill = (pid, int(raw_st) if isinstance(raw_st, int) else None)
                save_pid_state(self._state, locked=True)
        if to_kill is not None:
            _terminate_pid(to_kill[0], expected_start_time=to_kill[1])
            with self._lock:
                self._reap_managed_procs()

    def stop_all(self) -> None:
        to_kill: list[tuple[int, int | None]] = []
        with self._lock, pid_state_lock():
            self._refresh_running_state_locked()
            for entry in list(self._state.values()):
                pid = int(entry.get("pid", 0))
                raw_st = entry.get("start_time")
                to_kill.append((pid, int(raw_st) if isinstance(raw_st, int) else None))
            self._state.clear()
            save_pid_state(self._state, locked=True)
        for pid, start_time in to_kill:
            _terminate_pid(pid, expected_start_time=start_time)
        with self._lock:
            self._reap_managed_procs()

    def is_preview_running(self) -> bool:
        with self._lock:
            if self._preview_proc is None:
                return False
            if self._preview_proc.poll() is not None:
                self._preview_proc = None
                self._preview_start_time = None
                return False
            return True

    def start_live_preview(
        self,
        wallpaper_path: str,
        settings: GlobalSettings,
        assignment: MonitorAssignment | None = None,
        portrait: bool = False,
    ) -> tuple[bool, str]:
        self.stop_live_preview()
        err = self._validate_binary(settings)
        if err:
            return False, err
        if not wallpaper_path or not Path(wallpaper_path).is_dir():
            return False, "桌布路徑不存在"

        w, h = (540, 900) if portrait else (960, 540)
        cmd = [settings.binary_path]
        if settings.assets_dir and Path(settings.assets_dir).is_dir():
            cmd += ["--assets-dir", settings.assets_dir]
        # On Wayland, omit --window so GLFW opens a standard decorated, resizable window
        # with a close button instead of calling unsupported glfwSetWindowPos().
        if not is_wayland_session():
            cmd += ["--window", f"120x120x{w}x{h}"]
        cmd.append("--no-fullscreen-pause")
        if settings.hwdec and settings.hwdec != "auto":
            cmd += ["--hwdec", settings.hwdec]
        if settings.disable_mouse:
            cmd.append("--disable-mouse")
        if settings.disable_parallax:
            cmd.append("--disable-parallax")
        if settings.no_automute:
            cmd.append("--noautomute")
        if settings.disable_particles:
            cmd.append("--disable-particles")
        if assignment:
            cmd += ["--fps", str(assignment.fps), "--scaling", assignment.scaling]
            if assignment.scaling == "fit":
                cmd += ["--clamp", "border"]
            if assignment.silent:
                cmd.append("--silent")
            else:
                cmd += ["--volume", str(assignment.volume)]
            for k, v in assignment.get_overrides_for(wallpaper_path).items():
                cmd += ["--set-property", f"{k}={v}"]
        else:
            cmd += ["--fps", "30", "--silent"]
        cmd.append(wallpaper_path)

        log_dir = CONFIG_DIR / "logs"
        log_dir.mkdir(parents=True, exist_ok=True)
        log_file = log_dir / "preview.log"

        try:
            with open(log_file, "wb") as fh:
                proc = subprocess.Popen(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    stdout=fh,
                    stderr=subprocess.STDOUT,
                    env=self._build_env(),
                    start_new_session=True,
                    close_fds=True,
                )
        except Exception as exc:
            return False, f"無法開啟預覽視窗：{exc}"

        time.sleep(0.25)
        if proc.poll() is not None:
            tail = ""
            try:
                lines = log_file.read_text(encoding="utf-8", errors="replace").splitlines()
                tail = "\n".join(lines[-5:])
            except Exception:
                pass
            return False, f"預覽視窗啟動後立即退出 (code={proc.returncode})\n{tail}"

        stat_info = _read_proc_stat_info(proc.pid)
        with self._lock:
            self._preview_proc = proc
            self._preview_start_time = stat_info[1] if stat_info else None
        return True, "已開啟即時預覽視窗"

    def stop_live_preview(self) -> None:
        with self._lock:
            proc = self._preview_proc
            start_time = self._preview_start_time
            self._preview_proc = None
            self._preview_start_time = None
        if proc is not None and proc.poll() is None:
            _terminate_pid(proc.pid, timeout=1.2, expected_start_time=start_time)
            try:
                proc.wait(timeout=0.3)
            except subprocess.TimeoutExpired:
                pass
