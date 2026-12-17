from __future__ import annotations

import os
import shlex
import signal
import subprocess
import time
from pathlib import Path
from typing import Any

from config import load_pid_state, save_pid_state
from models import GlobalSettings, MonitorAssignment
from monitors import detect_session_type, is_wayland_session


def _is_engine_pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    cmdline_path = Path(f"/proc/{pid}/cmdline")
    try:
        raw = cmdline_path.read_bytes()
        return b"linux-wallpaperengine" in raw
    except OSError:
        return False


def _terminate_pid(pid: int, timeout: float = 2.0) -> None:
    if not _is_engine_pid_alive(pid):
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
        if not _is_engine_pid_alive(pid):
            return
        time.sleep(0.08)

    try:
        os.killpg(os.getpgid(pid), signal.SIGTERM)
    except OSError:
        try:
            os.kill(pid, signal.SIGTERM)
        except OSError:
            return

    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        if not _is_engine_pid_alive(pid):
            return
        time.sleep(0.08)

    try:
        os.killpg(os.getpgid(pid), signal.SIGKILL)
    except OSError:
        pass


class EngineManager:
    """Manages linux-wallpaperengine background processes (per-monitor or root mode) and preview window."""

    def __init__(self) -> None:
        self._preview_proc: subprocess.Popen[bytes] | None = None
        self._state: dict[str, dict[str, Any]] = {}
        self.refresh_running_state()

    def refresh_running_state(self) -> dict[str, dict[str, Any]]:
        raw = load_pid_state()
        alive: dict[str, dict[str, Any]] = {}
        for key, entry in raw.items():
            if not isinstance(entry, dict):
                continue
            pid = int(entry.get("pid", 0))
            if _is_engine_pid_alive(pid):
                alive[key] = entry
        self._state = alive
        if len(alive) != len(raw):
            save_pid_state(alive)
        return alive

    def is_monitor_running(self, monitor_name: str) -> bool:
        self.refresh_running_state()
        if monitor_name in self._state:
            return True
        root_entry = self._state.get("__root__")
        if root_entry and monitor_name in root_entry.get("monitors", {}):
            return True
        return False

    def get_running_wallpaper(self, monitor_name: str) -> str:
        self.refresh_running_state()
        if monitor_name in self._state:
            return str(self._state[monitor_name].get("wallpaper_path", ""))
        root_entry = self._state.get("__root__")
        if root_entry:
            return str(root_entry.get("monitors", {}).get(monitor_name, ""))
        return ""

    def any_running(self) -> bool:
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
        if "__root__" in self._state:
            _terminate_pid(int(self._state["__root__"].get("pid", 0)))
            self._state.pop("__root__", None)

        cmd = self.build_monitor_command(monitor_name, assignment, settings)
        log_dir = Path.home() / ".config" / "linux-wallpaperengine-gui" / "logs"
        log_dir.mkdir(parents=True, exist_ok=True)
        log_file = log_dir / f"{monitor_name}.log"

        try:
            fh = open(log_file, "wb")
            proc = subprocess.Popen(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=fh,
                stderr=subprocess.STDOUT,
                env=self._build_env(),
                start_new_session=True,
                close_fds=True,
            )
            fh.close()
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

        self._state[monitor_name] = {
            "pid": proc.pid,
            "wallpaper_path": assignment.wallpaper_path,
            "log": str(log_file),
        }
        save_pid_state(self._state)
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
            log_dir = Path.home() / ".config" / "linux-wallpaperengine-gui" / "logs"
            log_dir.mkdir(parents=True, exist_ok=True)
            log_file = log_dir / "root.log"
            try:
                fh = open(log_file, "wb")
                proc = subprocess.Popen(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    stdout=fh,
                    stderr=subprocess.STDOUT,
                    env=self._build_env(),
                    start_new_session=True,
                    close_fds=True,
                )
                fh.close()
            except Exception as exc:
                return False, f"啟動失敗：{exc}"
            time.sleep(0.25)
            if proc.poll() is not None:
                return False, f"Root 模式啟動失敗 (code={proc.returncode})"
            self._state["__root__"] = {
                "pid": proc.pid,
                "monitors": {m: a.wallpaper_path for m, a in active.items()},
                "log": str(log_file),
            }
            save_pid_state(self._state)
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
        self.refresh_running_state()
        entry = self._state.pop(monitor_name, None)
        if entry:
            _terminate_pid(int(entry.get("pid", 0)))
            save_pid_state(self._state)

    def stop_all(self) -> None:
        self.refresh_running_state()
        for entry in list(self._state.values()):
            _terminate_pid(int(entry.get("pid", 0)))
        self._state.clear()
        save_pid_state(self._state)

    def is_preview_running(self) -> bool:
        return self._preview_proc is not None and self._preview_proc.poll() is None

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
        cmd += ["--window", f"120x120x{w}x{h}", "--no-fullscreen-pause"]
        if settings.hwdec and settings.hwdec != "auto":
            cmd += ["--hwdec", settings.hwdec]
        if assignment:
            cmd += ["--fps", str(assignment.fps)]
            if assignment.silent:
                cmd.append("--silent")
            else:
                cmd += ["--volume", str(assignment.volume)]
            for k, v in assignment.get_overrides_for(wallpaper_path).items():
                cmd += ["--set-property", f"{k}={v}"]
        else:
            cmd += ["--fps", "30", "--silent"]
        cmd.append(wallpaper_path)

        try:
            self._preview_proc = subprocess.Popen(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                env=self._build_env(),
                start_new_session=True,
                close_fds=True,
            )
            return True, "已開啟即時預覽視窗"
        except Exception as exc:
            self._preview_proc = None
            return False, f"無法開啟預覽視窗：{exc}"

    def stop_live_preview(self) -> None:
        if self._preview_proc is not None:
            pid = self._preview_proc.pid
            if self._preview_proc.poll() is None:
                _terminate_pid(pid, timeout=1.2)
            self._preview_proc = None
