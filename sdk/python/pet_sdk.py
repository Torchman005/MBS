"""pet_sdk.py — Python C ABI binding + local HTTP AI/IPC control server for pet.dll.

Zero third-party dependencies (stdlib ctypes + http.server only).

Usage (run desktop pet with local AI HTTP control on 127.0.0.1:18765):
    python sdk/python/pet_sdk.py --pack work/jsspsi.petpack --port 18765

Control from another process / AI agent:
    curl http://127.0.0.1:18765/status
    curl -X POST http://127.0.0.1:18765/play -d '{"clip":"wave","fade":0.25,"loop":false}'
    curl -X POST http://127.0.0.1:18765/look -d '{"x":0.4,"y":0.1,"z":1.0}'
    curl -X POST http://127.0.0.1:18765/camera -d '{"yaw_deg":25,"distance":2.5}'
    curl -X POST http://127.0.0.1:18765/blink -d '{"weight":-1}'
"""

from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import queue
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

PET_ABI_VERSION = 1
PET_CLIP_NAME_MAX = 64

PET_OK = 0
PET_ERR_ARG = -1
PET_ERR_IO = -2
PET_ERR_FORMAT = -3
PET_ERR_DEVICE = -4
PET_ERR_STATE = -5
PET_ERR_UNSUPPORTED = -6

PET_HOST_TOPMOST = 1 << 0
PET_HOST_CLICK_THROUGH_DEFAULT = 1 << 1
PET_HOST_NO_TASKBAR = 1 << 2
PET_HOST_VSYNC = 1 << 3

# HTTP POST route -> action name executed on the main render thread.
_POST_ROUTES = {
    "/play": "play",
    "/speed": "speed",
    "/look": "look",
    "/position": "position",
    "/resize": "resize",
    "/click_through": "click_through",
    "/camera": "camera_set",
    "/camera/reset": "camera_reset",
    "/blink": "blink",
    "/gaze": "gaze",
    "/quit": "quit",
}


def _as_float(value: Any, name: str) -> float:
    if isinstance(value, bool):
        raise ValueError(f"{name} must be a number")
    out = float(value)
    if not math.isfinite(out):
        raise ValueError(f"{name} must be finite")
    return out


def _as_bool(value: Any, name: str) -> bool:
    if isinstance(value, bool):
        return value
    if isinstance(value, int) and value in (0, 1):
        return bool(value)
    raise ValueError(f"{name} must be a boolean")


class PetError(RuntimeError):
    def __init__(self, code: int, message: str) -> None:
        super().__init__(f"pet error {code}: {message}")
        self.code = code
        self.detail = message


class PetHostDesc(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("x", ctypes.c_int32),
        ("y", ctypes.c_int32),
        ("width", ctypes.c_int32),
        ("height", ctypes.c_int32),
        ("scale", ctypes.c_float),
        ("flags", ctypes.c_uint32),
        ("parent_hwnd", ctypes.c_void_p),
    ]


def find_pet_dll(explicit: str | os.PathLike[str] | None = None) -> Path:
    if explicit:
        p = Path(explicit).resolve()
        if p.is_file():
            return p
        raise FileNotFoundError(f"pet.dll not found at {p}")
    here = Path(__file__).resolve().parent
    candidates = [
        here / "pet.dll",
        here.parent / "bin" / "pet.dll",
        here.parent.parent / "build" / "pet.dll",
        here.parent.parent / "dist" / "sdk" / "bin" / "pet.dll",
        Path.cwd() / "build" / "pet.dll",
        Path.cwd() / "dist" / "sdk" / "bin" / "pet.dll",
    ]
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError(
        "pet.dll not found; pass dll_path or run build.bat first"
    )


class PetLibrary:
    """Thin ctypes wrapper over pet.dll C ABI v1."""

    def __init__(self, dll_path: str | os.PathLike[str] | None = None) -> None:
        self.path = find_pet_dll(dll_path)
        dll = ctypes.CDLL(str(self.path))
        self._dll = dll

        dll.pet_abi_version.argtypes = []
        dll.pet_abi_version.restype = ctypes.c_int
        dll.pet_version_str.argtypes = []
        dll.pet_version_str.restype = ctypes.c_char_p
        dll.pet_last_error.argtypes = []
        dll.pet_last_error.restype = ctypes.c_char_p

        dll.pet_create.argtypes = []
        dll.pet_create.restype = ctypes.c_void_p
        dll.pet_destroy.argtypes = [ctypes.c_void_p]
        dll.pet_destroy.restype = None

        dll.pet_load.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        dll.pet_load.restype = ctypes.c_int
        dll.pet_mesh_count.argtypes = [ctypes.c_void_p]
        dll.pet_mesh_count.restype = ctypes.c_int
        dll.pet_bone_count.argtypes = [ctypes.c_void_p]
        dll.pet_bone_count.restype = ctypes.c_int
        dll.pet_clip_count.argtypes = [ctypes.c_void_p]
        dll.pet_clip_count.restype = ctypes.c_int
        dll.pet_clip_info.argtypes = [
            ctypes.c_void_p,
            ctypes.c_int,
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_float),
        ]
        dll.pet_clip_info.restype = ctypes.c_int

        dll.pet_play.argtypes = [
            ctypes.c_void_p,
            ctypes.c_char_p,
            ctypes.c_float,
            ctypes.c_int,
        ]
        dll.pet_play.restype = ctypes.c_int
        dll.pet_set_speed.argtypes = [ctypes.c_void_p, ctypes.c_float]
        dll.pet_set_speed.restype = ctypes.c_int
        dll.pet_update.argtypes = [ctypes.c_void_p, ctypes.c_float]
        dll.pet_update.restype = ctypes.c_int
        dll.pet_bone_matrices.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_int),
        ]
        dll.pet_bone_matrices.restype = ctypes.POINTER(ctypes.c_float)
        dll.pet_set_look_target.argtypes = [
            ctypes.c_void_p,
            ctypes.c_float,
            ctypes.c_float,
            ctypes.c_float,
        ]
        dll.pet_set_look_target.restype = ctypes.c_int
        dll.pet_set_blink.argtypes = [ctypes.c_void_p, ctypes.c_float]
        dll.pet_set_blink.restype = ctypes.c_int
        dll.pet_set_gaze_enabled.argtypes = [ctypes.c_void_p, ctypes.c_int]
        dll.pet_set_gaze_enabled.restype = ctypes.c_int

        dll.pet_host_create.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(PetHostDesc),
        ]
        dll.pet_host_create.restype = ctypes.c_void_p
        dll.pet_host_destroy.argtypes = [ctypes.c_void_p]
        dll.pet_host_destroy.restype = None
        dll.pet_host_tick.argtypes = [ctypes.c_void_p]
        dll.pet_host_tick.restype = ctypes.c_int
        dll.pet_host_run.argtypes = [ctypes.c_void_p]
        dll.pet_host_run.restype = ctypes.c_int
        dll.pet_host_resize.argtypes = [
            ctypes.c_void_p,
            ctypes.c_int32,
            ctypes.c_int32,
        ]
        dll.pet_host_resize.restype = ctypes.c_int
        dll.pet_host_set_position.argtypes = [
            ctypes.c_void_p,
            ctypes.c_int32,
            ctypes.c_int32,
        ]
        dll.pet_host_set_position.restype = None
        dll.pet_host_set_click_through.argtypes = [ctypes.c_void_p, ctypes.c_int]
        dll.pet_host_set_click_through.restype = None
        dll.pet_host_native_window.argtypes = [ctypes.c_void_p]
        dll.pet_host_native_window.restype = ctypes.c_void_p
        dll.pet_host_last_frame_ms.argtypes = [ctypes.c_void_p]
        dll.pet_host_last_frame_ms.restype = ctypes.c_double
        dll.pet_host_set_camera.argtypes = [
            ctypes.c_void_p,
            ctypes.c_float,
            ctypes.c_float,
            ctypes.c_float,
            ctypes.c_float,
        ]
        dll.pet_host_set_camera.restype = ctypes.c_int
        dll.pet_host_get_camera.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_float),
            ctypes.POINTER(ctypes.c_float),
            ctypes.POINTER(ctypes.c_float),
            ctypes.POINTER(ctypes.c_float),
        ]
        dll.pet_host_get_camera.restype = ctypes.c_int
        dll.pet_host_reset_camera.argtypes = [ctypes.c_void_p]
        dll.pet_host_reset_camera.restype = ctypes.c_int

        abi = self.abi_version()
        if abi != PET_ABI_VERSION:
            raise RuntimeError(
                f"ABI mismatch: pet.dll={abi}, expected={PET_ABI_VERSION}"
            )

    def abi_version(self) -> int:
        return int(self._dll.pet_abi_version())

    def version_str(self) -> str:
        raw = self._dll.pet_version_str()
        return raw.decode("utf-8", "replace") if raw else ""

    def last_error(self) -> str:
        raw = self._dll.pet_last_error()
        return raw.decode("utf-8", "replace") if raw else ""

    def check(self, rc: int) -> None:
        if rc < 0:
            raise PetError(rc, self.last_error())


class PetContext:
    def __init__(self, lib: PetLibrary) -> None:
        self.lib = lib
        self.handle = lib._dll.pet_create()
        if not self.handle:
            raise RuntimeError("pet_create failed")
        self.pack_path: str | None = None
        self.current_clip: str | None = None
        self.speed: float = 1.0
        self.look_target: tuple[float, float, float] = (0.0, 0.0, 1.0)
        self.blink_weight: float = -1.0  # < 0: automatic natural blinking
        self.gaze_enabled: bool = True

    def close(self) -> None:
        if self.handle:
            self.lib._dll.pet_destroy(self.handle)
            self.handle = None

    def __enter__(self) -> "PetContext":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def load(self, path: str | os.PathLike[str]) -> None:
        p = str(path)
        self.lib.check(self.lib._dll.pet_load(self.handle, p.encode("utf-8")))
        self.pack_path = p

    @property
    def mesh_count(self) -> int:
        return int(self.lib._dll.pet_mesh_count(self.handle))

    @property
    def bone_count(self) -> int:
        return int(self.lib._dll.pet_bone_count(self.handle))

    @property
    def clip_count(self) -> int:
        return int(self.lib._dll.pet_clip_count(self.handle))

    def clips(self) -> list[dict[str, Any]]:
        out: list[dict[str, Any]] = []
        buf = ctypes.create_string_buffer(PET_CLIP_NAME_MAX)
        dur = ctypes.c_float(0.0)
        for idx in range(self.clip_count):
            self.lib.check(
                self.lib._dll.pet_clip_info(
                    self.handle, idx, buf, PET_CLIP_NAME_MAX, ctypes.byref(dur)
                )
            )
            out.append(
                {
                    "index": idx,
                    "name": buf.value.decode("utf-8", "replace"),
                    "duration": round(float(dur.value), 4),
                }
            )
        return out

    def play(self, clip: str, fade_sec: float = 0.2, loop: bool = True) -> None:
        self.lib.check(
            self.lib._dll.pet_play(
                self.handle,
                clip.encode("utf-8"),
                float(fade_sec),
                1 if loop else 0,
            )
        )
        self.current_clip = clip

    def set_speed(self, speed: float) -> None:
        self.lib.check(self.lib._dll.pet_set_speed(self.handle, float(speed)))
        self.speed = float(speed)

    def update(self, dt: float) -> None:
        self.lib.check(self.lib._dll.pet_update(self.handle, float(dt)))

    def set_look_target(self, x: float, y: float, z: float) -> None:
        self.lib.check(
            self.lib._dll.pet_set_look_target(
                self.handle, float(x), float(y), float(z)
            )
        )
        self.look_target = (float(x), float(y), float(z))

    def set_blink(self, weight: float) -> None:
        """weight < 0 restores automatic blinking; 0..1 is manual eyelid closure."""
        w = _as_float(weight, "weight")
        if w > 1.0:
            raise ValueError("blink weight must be < 0 (auto) or within [0, 1]")
        self.lib.check(self.lib._dll.pet_set_blink(self.handle, w))
        self.blink_weight = w

    def set_gaze_enabled(self, enabled: bool) -> None:
        self.lib.check(
            self.lib._dll.pet_set_gaze_enabled(self.handle, 1 if enabled else 0)
        )
        self.gaze_enabled = bool(enabled)


class PetHost:
    def __init__(
        self,
        ctx: PetContext,
        *,
        x: int = -1,
        y: int = -1,
        width: int = 500,
        height: int = 700,
        scale: float = 1.0,
        flags: int = (
            PET_HOST_TOPMOST
            | PET_HOST_CLICK_THROUGH_DEFAULT
            | PET_HOST_NO_TASKBAR
            | PET_HOST_VSYNC
        ),
        parent_hwnd: int | None = None,
    ) -> None:
        self.ctx = ctx
        self.lib = ctx.lib
        self.flags = flags
        desc = PetHostDesc(
            struct_size=ctypes.sizeof(PetHostDesc),
            x=int(x),
            y=int(y),
            width=int(width),
            height=int(height),
            scale=float(scale),
            flags=int(flags),
            parent_hwnd=parent_hwnd,
        )
        self.handle = self.lib._dll.pet_host_create(ctx.handle, ctypes.byref(desc))
        if not self.handle:
            raise RuntimeError("pet_host_create failed")
        self.click_through = bool(flags & PET_HOST_CLICK_THROUGH_DEFAULT)

    def close(self) -> None:
        if self.handle:
            self.lib._dll.pet_host_destroy(self.handle)
            self.handle = None

    def __enter__(self) -> "PetHost":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def tick(self) -> int:
        rc = int(self.lib._dll.pet_host_tick(self.handle))
        if rc < 0:
            raise PetError(rc, self.lib.last_error())
        return rc

    def resize(self, width: int, height: int) -> None:
        self.lib.check(
            self.lib._dll.pet_host_resize(self.handle, int(width), int(height))
        )

    def set_position(self, x: int, y: int) -> None:
        self.lib._dll.pet_host_set_position(self.handle, int(x), int(y))

    def set_click_through(self, enabled: bool) -> None:
        self.lib._dll.pet_host_set_click_through(self.handle, 1 if enabled else 0)
        self.click_through = bool(enabled)

    @property
    def native_window(self) -> int:
        return int(self.lib._dll.pet_host_native_window(self.handle) or 0)

    @property
    def last_frame_ms(self) -> float:
        return float(self.lib._dll.pet_host_last_frame_ms(self.handle))

    def set_camera(
        self,
        yaw_deg: float,
        pitch_deg: float,
        distance: float,
        target_y: float,
    ) -> None:
        self.lib.check(
            self.lib._dll.pet_host_set_camera(
                self.handle,
                float(yaw_deg),
                float(pitch_deg),
                float(distance),
                float(target_y),
            )
        )

    def get_camera(self) -> dict[str, float]:
        yaw = ctypes.c_float(0.0)
        pitch = ctypes.c_float(0.0)
        distance = ctypes.c_float(0.0)
        target_y = ctypes.c_float(0.0)
        self.lib.check(
            self.lib._dll.pet_host_get_camera(
                self.handle,
                ctypes.byref(yaw),
                ctypes.byref(pitch),
                ctypes.byref(distance),
                ctypes.byref(target_y),
            )
        )
        return {
            "yaw_deg": float(yaw.value),
            "pitch_deg": float(pitch.value),
            "distance": float(distance.value),
            "target_y": float(target_y.value),
        }

    def reset_camera(self) -> None:
        self.lib.check(self.lib._dll.pet_host_reset_camera(self.handle))


class _Command:
    def __init__(self, action: str, payload: dict[str, Any]) -> None:
        self.action = action
        self.payload = payload
        self.event = threading.Event()
        self.status = 200
        self.result: dict[str, Any] = {"ok": True}


class PetControlServer:
    """Localhost JSON HTTP control bridge for AI agents and external apps.

    HTTP handlers run on background threads and dispatch commands onto a queue
    drained on the main UI/D3D11 thread inside run_loop().
    """

    def __init__(
        self,
        ctx: PetContext,
        host: PetHost,
        bind_host: str = "127.0.0.1",
        port: int = 18765,
    ) -> None:
        self.ctx = ctx
        self.host = host
        self.cmd_queue: queue.Queue[_Command] = queue.Queue()
        self.stop_requested = False
        self._httpd = self._build_server(bind_host, port)
        self.bind_host, self.port = self._httpd.server_address[:2]
        self._thread = threading.Thread(
            target=self._httpd.serve_forever,
            kwargs={"poll_interval": 0.05},
            daemon=True,
            name="pet-http-control",
        )

    def _build_server(self, bind_host: str, port: int) -> ThreadingHTTPServer:
        bridge = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, fmt: str, *args: Any) -> None:  # noqa: D401
                return

            def _send_json(self, status: int, body: dict[str, Any]) -> None:
                raw = json.dumps(body, ensure_ascii=False).encode("utf-8")
                self.send_response(status)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def _dispatch(self, action: str, payload: dict[str, Any]) -> None:
                cmd = _Command(action, payload)
                bridge.cmd_queue.put(cmd)
                if not cmd.event.wait(timeout=5.0):
                    self._send_json(504, {"ok": False, "error": "pet main loop timeout"})
                    return
                self._send_json(cmd.status, cmd.result)

            def do_GET(self) -> None:  # noqa: N802
                path = self.path.split("?", 1)[0]
                if path == "/health":
                    self._send_json(
                        200,
                        {
                            "ok": True,
                            "abi_version": bridge.ctx.lib.abi_version(),
                            "version": bridge.ctx.lib.version_str(),
                        },
                    )
                    return
                if path in ("/status", "/clips"):
                    self._dispatch(path.lstrip("/"), {})
                    return
                if path == "/camera":
                    self._dispatch("camera_get", {})
                    return
                self._send_json(404, {"ok": False, "error": f"unknown route {path}"})

            def do_POST(self) -> None:  # noqa: N802
                path = self.path.split("?", 1)[0]
                n = int(self.headers.get("Content-Length", "0") or "0")
                raw = self.rfile.read(n) if n > 0 else b"{}"
                try:
                    payload = json.loads(raw.decode("utf-8")) if raw.strip() else {}
                    if not isinstance(payload, dict):
                        raise ValueError("JSON body must be an object")
                except Exception as exc:  # noqa: BLE001
                    self._send_json(400, {"ok": False, "error": f"invalid JSON: {exc}"})
                    return
                if path in _POST_ROUTES:
                    self._dispatch(_POST_ROUTES[path], payload)
                    return
                self._send_json(404, {"ok": False, "error": f"unknown route {path}"})

        return ThreadingHTTPServer((bind_host, int(port)), Handler)

    def start(self) -> None:
        self._thread.start()

    def shutdown(self) -> None:
        self._httpd.shutdown()
        self._httpd.server_close()
        self._thread.join(timeout=2.0)

    def process_pending(self) -> None:
        while True:
            try:
                cmd = self.cmd_queue.get_nowait()
            except queue.Empty:
                break
            try:
                cmd.result = self._exec_on_main_thread(cmd.action, cmd.payload)
                cmd.status = 200
            except PetError as exc:
                cmd.status = 400
                cmd.result = {"ok": False, "code": exc.code, "error": exc.detail}
            except (KeyError, TypeError, ValueError) as exc:
                cmd.status = 400
                cmd.result = {"ok": False, "error": str(exc)}
            except Exception as exc:  # noqa: BLE001
                cmd.status = 500
                cmd.result = {"ok": False, "error": str(exc)}
            finally:
                cmd.event.set()

    def _exec_on_main_thread(self, action: str, p: dict[str, Any]) -> dict[str, Any]:
        if action == "status":
            lfm = self.host.last_frame_ms
            return {
                "ok": True,
                "pack": self.ctx.pack_path,
                "meshes": self.ctx.mesh_count,
                "bones": self.ctx.bone_count,
                "clips": self.ctx.clips(),
                "current_clip": self.ctx.current_clip,
                "speed": self.ctx.speed,
                "look_target": list(self.ctx.look_target),
                "click_through": self.host.click_through,
                "camera": self.host.get_camera(),
                "blink": self.ctx.blink_weight,
                "gaze_enabled": self.ctx.gaze_enabled,
                "last_frame_ms": round(lfm, 3),
                "fps": round(1000.0 / lfm, 1) if lfm > 0.0 else 0.0,
            }
        if action == "clips":
            return {"ok": True, "clips": self.ctx.clips()}
        if action == "play":
            clip = str(p["clip"])
            fade = float(p.get("fade", 0.2))
            loop = bool(p.get("loop", True))
            self.ctx.play(clip, fade_sec=fade, loop=loop)
            return {"ok": True, "clip": clip, "fade": fade, "loop": loop}
        if action == "speed":
            speed = float(p["speed"])
            self.ctx.set_speed(speed)
            return {"ok": True, "speed": speed}
        if action == "look":
            x, y, z = float(p["x"]), float(p["y"]), float(p["z"])
            self.ctx.set_look_target(x, y, z)
            return {"ok": True, "look_target": [x, y, z]}
        if action == "position":
            x, y = int(p["x"]), int(p["y"])
            self.host.set_position(x, y)
            return {"ok": True, "x": x, "y": y}
        if action == "resize":
            w, h = int(p["width"]), int(p["height"])
            self.host.resize(w, h)
            return {"ok": True, "width": w, "height": h}
        if action == "click_through":
            enabled = bool(p["enabled"])
            self.host.set_click_through(enabled)
            return {"ok": True, "enabled": enabled}
        if action == "camera_get":
            return {"ok": True, **self.host.get_camera()}
        if action == "camera_set":
            cur = self.host.get_camera()
            yaw = _as_float(p.get("yaw_deg", cur["yaw_deg"]), "yaw_deg")
            pitch = _as_float(p.get("pitch_deg", cur["pitch_deg"]), "pitch_deg")
            distance = _as_float(p.get("distance", cur["distance"]), "distance")
            target_y = _as_float(p.get("target_y", cur["target_y"]), "target_y")
            self.host.set_camera(yaw, pitch, distance, target_y)
            return {"ok": True, **self.host.get_camera()}
        if action == "camera_reset":
            self.host.reset_camera()
            return {"ok": True, **self.host.get_camera()}
        if action == "blink":
            weight = _as_float(p["weight"], "weight")
            self.ctx.set_blink(weight)
            return {"ok": True, "weight": self.ctx.blink_weight}
        if action == "gaze":
            enabled = _as_bool(p["enabled"], "enabled")
            self.ctx.set_gaze_enabled(enabled)
            return {"ok": True, "enabled": enabled}
        if action == "quit":
            self.stop_requested = True
            return {"ok": True, "quitting": True}
        raise ValueError(f"unsupported action {action}")

    def run_loop(self) -> None:
        vsync = bool(self.host.flags & PET_HOST_VSYNC)
        self.start()
        try:
            while not self.stop_requested:
                self.process_pending()
                if self.stop_requested:
                    break
                rc = self.host.tick()
                if rc > 0:
                    break
                if not vsync and self.host.last_frame_ms < 15.0:
                    time.sleep(0.001)
        finally:
            self.process_pending()
            self.shutdown()


class PetClient:
    """Client helper for AI agents / scripts talking to PetControlServer."""

    def __init__(self, base_url: str = "http://127.0.0.1:18765", timeout: float = 5.0) -> None:
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def _req(self, method: str, path: str, body: dict[str, Any] | None = None) -> dict[str, Any]:
        data = json.dumps(body).encode("utf-8") if body is not None else None
        req = urllib.request.Request(
            f"{self.base_url}{path}",
            data=data,
            method=method,
            headers={"Content-Type": "application/json"} if data is not None else {},
        )
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            return json.loads(resp.read().decode("utf-8"))

    def health(self) -> dict[str, Any]:
        return self._req("GET", "/health")

    def status(self) -> dict[str, Any]:
        return self._req("GET", "/status")

    def clips(self) -> list[dict[str, Any]]:
        return list(self._req("GET", "/clips")["clips"])

    def play(self, clip: str, fade: float = 0.2, loop: bool = True) -> dict[str, Any]:
        return self._req("POST", "/play", {"clip": clip, "fade": fade, "loop": loop})

    def set_speed(self, speed: float) -> dict[str, Any]:
        return self._req("POST", "/speed", {"speed": speed})

    def look(self, x: float, y: float, z: float) -> dict[str, Any]:
        return self._req("POST", "/look", {"x": x, "y": y, "z": z})

    def set_position(self, x: int, y: int) -> dict[str, Any]:
        return self._req("POST", "/position", {"x": x, "y": y})

    def resize(self, width: int, height: int) -> dict[str, Any]:
        return self._req("POST", "/resize", {"width": width, "height": height})

    def set_click_through(self, enabled: bool) -> dict[str, Any]:
        return self._req("POST", "/click_through", {"enabled": enabled})

    def get_camera(self) -> dict[str, Any]:
        return self._req("GET", "/camera")

    def set_camera(
        self,
        yaw_deg: float | None = None,
        pitch_deg: float | None = None,
        distance: float | None = None,
        target_y: float | None = None,
    ) -> dict[str, Any]:
        body: dict[str, float] = {}
        for key, value in (
            ("yaw_deg", yaw_deg),
            ("pitch_deg", pitch_deg),
            ("distance", distance),
            ("target_y", target_y),
        ):
            if value is not None:
                body[key] = float(value)
        return self._req("POST", "/camera", body)

    def reset_camera(self) -> dict[str, Any]:
        return self._req("POST", "/camera/reset", {})

    def blink(self, weight: float) -> dict[str, Any]:
        return self._req("POST", "/blink", {"weight": float(weight)})

    def set_gaze_enabled(self, enabled: bool) -> dict[str, Any]:
        return self._req("POST", "/gaze", {"enabled": bool(enabled)})

    def quit(self) -> dict[str, Any]:
        return self._req("POST", "/quit", {})


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Run desktop pet with local HTTP AI control API")
    ap.add_argument("--pack", default="work/jsspsi.petpack", help="Path to .petpack file")
    ap.add_argument("--dll", default=None, help="Explicit path to pet.dll")
    ap.add_argument("--host", default="127.0.0.1", help="HTTP bind address")
    ap.add_argument("--port", type=int, default=18765, help="HTTP port (0 = auto)")
    ap.add_argument("--width", type=int, default=500)
    ap.add_argument("--height", type=int, default=700)
    ap.add_argument("--clip", default="idle", help="Initial clip name")
    ap.add_argument("--no-vsync", action="store_true")
    args = ap.parse_args(argv)

    lib = PetLibrary(args.dll)
    with PetContext(lib) as ctx:
        ctx.load(args.pack)
        clips = ctx.clips()
        if clips:
            names = {c["name"] for c in clips}
            init_clip = args.clip if args.clip in names else clips[0]["name"]
            ctx.play(init_clip, fade_sec=0.0, loop=True)
        flags = PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT | PET_HOST_NO_TASKBAR
        if not args.no_vsync:
            flags |= PET_HOST_VSYNC
        with PetHost(ctx, width=args.width, height=args.height, flags=flags) as host:
            srv = PetControlServer(ctx, host, bind_host=args.host, port=args.port)
            print(
                f"[pet_sdk] listening on http://{srv.bind_host}:{srv.port} "
                f"pack={args.pack} bones={ctx.bone_count} clips={[c['name'] for c in clips]}",
                flush=True,
            )
            srv.run_loop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
