"""End-to-end test for sdk/python/pet_sdk.py (C ABI + local HTTP AI/IPC bridge)."""

from __future__ import annotations

import os
import sys
import threading
import time
import urllib.error
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "sdk" / "python"))

import pet_sdk  # noqa: E402


def main() -> int:
    os.environ["PET_AUTOCLOSE_MS"] = "0"
    pack = REPO / "work" / "jsspsi.petpack"
    if not pack.is_file():
        pack = REPO / "work" / "fixture.petpack"

    lib = pet_sdk.PetLibrary(REPO / "build" / "pet.dll")
    assert lib.abi_version() == pet_sdk.PET_ABI_VERSION
    assert lib.version_str() == "0.1.0"

    errors: list[BaseException] = []

    with pet_sdk.PetContext(lib) as ctx:
        ctx.load(pack)
        clips = ctx.clips()
        assert len(clips) >= 1
        ctx.play(clips[0]["name"], fade_sec=0.0, loop=True)

        with pet_sdk.PetHost(ctx, width=500, height=700) as host:
            srv = pet_sdk.PetControlServer(ctx, host, bind_host="127.0.0.1", port=0)
            client = pet_sdk.PetClient(f"http://127.0.0.1:{srv.port}")

            def drive_client() -> None:
                try:
                    h = client.health()
                    assert h["ok"] is True and h["abi_version"] == 1

                    # Wait a few frames so last_frame_ms is populated
                    time.sleep(0.15)
                    st = client.status()
                    assert st["ok"] is True
                    assert st["bones"] == ctx.bone_count
                    assert st["meshes"] == ctx.mesh_count
                    assert len(st["clips"]) == len(clips)

                    clip_names = [c["name"] for c in client.clips()]
                    for target in ("nod", "wave", "happy", "idle"):
                        if target in clip_names:
                            r = client.play(target, fade=0.15, loop=True)
                            assert r["ok"] is True and r["clip"] == target

                    assert client.set_speed(1.25)["speed"] == 1.25
                    assert client.look(0.35, 0.1, 1.0)["ok"] is True
                    assert client.set_position(120, 120)["ok"] is True
                    assert client.set_click_through(False)["enabled"] is False
                    assert client.set_click_through(True)["enabled"] is True

                    # Error path: invalid clip should return HTTP 400
                    try:
                        client.play("nonexistent_clip_xyz")
                        raise AssertionError("expected HTTP 400 for missing clip")
                    except urllib.error.HTTPError as exc:
                        assert exc.code == 400

                    # Error path: zero look vector should return HTTP 400
                    try:
                        client.look(0.0, 0.0, 0.0)
                        raise AssertionError("expected HTTP 400 for zero look target")
                    except urllib.error.HTTPError as exc:
                        assert exc.code == 400

                    assert client.quit()["quitting"] is True
                except BaseException as exc:  # noqa: BLE001
                    errors.append(exc)
                    srv.stop_requested = True

            t = threading.Thread(target=drive_client, daemon=True)
            t.start()
            srv.run_loop()
            t.join(timeout=5.0)

    if errors:
        raise errors[0]
    print(f"python_sdk_test passed (pack={pack.name}, clips={len(clips)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
