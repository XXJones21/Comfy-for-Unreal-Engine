"""Run the editor's Comfy.Backend.Loopback test against two ephemeral loopback ports.

Pass the Unreal editor executable and a built, disposable .uproject. The test
creates job history there. No real Comfy services or API keys are needed.
"""

import argparse
import hashlib
import json
import os
import struct
import subprocess
import threading
import zlib
from collections import Counter
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit


def png(height_map=False):
    """A 64x64 RGB PNG for the upload and a grayscale 16-bit variant for height."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    depth, color, pixel = (16, 0, b"\x80\x00") if height_map else (8, 2, b"\x80\x80\xff")
    header = struct.pack(">IIBBBBB", 64, 64, depth, color, 0, 0, 0)
    rows = (b"\x00" + pixel * 64) * 64
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


SAMPLE = png()
TATAMI_ASSETS = "/router/api/v2/assets"
TATAMI_MODELS = "/router/v2/models/comfy-cloud/comfy-tatami-"
MAPS = ("ao", "height", "roughness", "basecolor", "normal")
CHARGE = {"X-Comfy-Credits-Used": "19.22"}
QUOTE = {"source": "exact", "credits": 19.22}


def digest(graph):
    return hashlib.sha256(json.dumps(graph, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()).hexdigest()


class Handler(BaseHTTPRequestHandler):
    def send(self, body, status=200, content_type=None, **headers):
        raw = isinstance(body, bytes)
        data = body if raw else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", content_type or ("text/plain" if raw else "application/json"))
        self.send_header("Content-Length", str(len(data)))
        for key, value in headers.items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(data)

    def tatami(self, path, data):
        state = self.server.state
        storage = "http://127.0.0.1:%d" % state["storage"]
        source = storage + "/fixture/input.png?sig=tatami-input"
        if path == TATAMI_ASSETS:
            assert self.command == "POST" and self.headers.get("Idempotency-Key")
            assert b'name="file"; filename="' in data and SAMPLE in data
            assert state["source_name"] not in data, "source filename in Cloud upload"
            assert b'name="content_type"\r\n\r\nimage/png\r\n' in data
            assert b'name="tags"\r\n\r\ninput\r\n' in data and b'name="file_path"' in data
            state["tatami_upload_key"] = self.headers["Idempotency-Key"]
            return self.send({"id": "tile-input"}, 201)
        if path == TATAMI_ASSETS + "/tile-input":
            assert self.command == "GET"
            return self.send({"url": source})

        for mode in ("image", "text"):
            submit = TATAMI_MODELS + mode + "-to-material/requests"
            result = submit + "/queue-" + mode
            if path == TATAMI_MODELS + mode + "-to-material/estimate":
                assert self.command == "POST" and mode == "text"
                assert json.loads(data) == {"prompt": "Weathered red brick", "seed": 9007199254740991}
                return self.send(QUOTE)
            if path == submit:
                key = self.headers.get("Idempotency-Key")
                assert self.command == "POST" and key and key != state.get("tatami_upload_key")
                body = json.loads(data)
                if mode == "text":
                    assert body == {"prompt": "Weathered red brick", "seed": 9007199254740991}
                    assert isinstance(body["seed"], int)
                else:
                    assert body == {"image_url": source}
                return self.send({"request_id": "queue-" + mode}, 201)
            if path == result + "/status":
                assert self.command == "GET"
                return self.send({"status": "COMPLETED"}, **CHARGE)
            if path == result:
                assert self.command == "GET"
                # Router can still be preparing the response after status reports COMPLETED.
                if mode == "text" and state["calls"][path] == 1:
                    return self.send({"status": "IN_PROGRESS"}, 202, **{"Retry-After": "1"})
                outputs = MAPS + ("texture",) if mode == "text" else MAPS
                urls = {key: f"{storage}/fixture/{mode}/{key}.png?sig=tatami-output" for key in outputs}
                return self.send({"status": "completed", "task_id": "task-" + mode, "output_urls": urls}, **CHARGE)
        raise AssertionError("unexpected Tatami request")

    def dispatch(self):
        path = urlsplit(self.path).path
        state = self.server.state
        state["calls"][path] += 1
        data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        is_v2 = path.startswith("/mounted/")
        try:
            assert self.headers.get("Authorization") == ("Bearer fixture-only" if is_v2 or path.startswith("/router/") else None), "unexpected credential"
            assert self.headers.get("X-API-Key") is None, "unexpected API key"
            scoped = path in ("/mounted/api/v2/assets", "/mounted/api/v2/jobs")
            assert self.headers.get("X-Comfy-Project-ID") == ("p-fixture" if scoped else None), "incorrect project routing"
            if path.startswith((TATAMI_ASSETS, TATAMI_MODELS)):
                return self.tatami(path, data)
            if path.startswith("/fixture/"):
                assert self.server.server_port == state["storage"] and self.command == "GET"
                assert urlsplit(self.path).query == "sig=tatami-output"
                if path == "/fixture/text/height.png" and state["calls"][path] == 1:
                    return self.send(b"failed", 503)
                return self.send(png(path.endswith("/height.png")), content_type="image/png")
            router = "/router/v2/models/provider/"
            if path == router + "capped/estimate":
                assert self.command == "POST" and json.loads(data)["seed"] == 9007199254740993
                return self.send(QUOTE)
            mixed = router + "mixed/requests"
            if path == mixed:
                assert self.command == "POST" and self.headers["Idempotency-Key"]
                return self.send({"request_id": "mixed-id"}, 201)
            if path == mixed + "/mixed-id/status":
                assert self.command == "GET"
                return self.send({"status": "COMPLETED"})
            if path == mixed + "/mixed-id":
                assert self.command == "GET"
                base = "http://127.0.0.1:%d/mixed/" % state["storage"]
                # Reordering and refreshing signatures must not invalidate completed files.
                formats = ("fbx", "glb", "stl") if state["calls"][path] == 1 else ("stl", "fbx", "glb")
                suffix = "?sig=hidden-" + str(state["calls"][path])
                return self.send({"thumbnail_url": base + "preview.png" + suffix,
                                  "model_urls": {ext: base + "asset." + ext + suffix for ext in formats}})
            if path.startswith("/mixed/"):
                assert self.server.server_port == state["storage"] and self.command == "GET"
                assert urlsplit(self.path).query.startswith("sig=hidden-")
                if path.endswith(".fbx"):
                    return self.send(b"unavailable", 503)
                return self.send(SAMPLE if path.endswith(".png") else b"mesh bytes", content_type="application/octet-stream")
            if path in (router + "model/requests", router + "failed/requests"):
                assert self.headers["Idempotency-Key"], "missing Router replay key"
                assert json.loads(data)["seed"] == 9007199254740993
                if "failed" in path:
                    return self.send({"error": "ambiguous"}, 503)
                # A returned control URL points to a different origin. Never send it the bearer token.
                unsafe = "http://127.0.0.1:%d/untrusted" % state["storage"]
                return self.send({"request_id": "fixture-id", "status_url": unsafe, "response_url": unsafe})
            if path == router + "model/requests/fixture-id/status":
                return self.send({"status": "COMPLETED"})
            if path == router + "model/requests/fixture-id":
                return self.send({"sample": "http://127.0.0.1:%d/output.png" % state["storage"]})
            if path == "/output.png":
                return self.send(b"image bytes")
            if path == "/native/ws":
                return self.send({}, 404)  # test history polling without a socket
            if path in ("/native/system_stats", "/denied/system_stats"):
                return self.send({"system": {"comfyui_version": "fixture"}, "devices": []})
            if path in ("/native/object_info", "/mounted/api/object_info"):
                return self.send({"LoadImage": {}, "Caption": {"api_node": False}})
            if path == "/denied/object_info":
                return self.send({}, 503)
            if path == "/mounted/api/v2/assets/00000000-0000-0000-0000-000000000000":
                return self.send({}, 404)
            if path in ("/native/upload/image", "/mounted/api/v2/assets"):
                assert SAMPLE in data, "missing input bytes"
                if is_v2:
                    state["upload_key"] = self.headers["Idempotency-Key"]
                    assert state["upload_key"], "missing asset key"
                    return self.send({"id": "a-input"}, 201)
                assert b'name="overwrite"\r\n\r\nfalse' in data, "upload can overwrite"
                return self.send({"subfolder": "unreal", "name": "renamed.png"})
            if path in ("/native/prompt", "/mounted/api/v2/jobs"):
                request = json.loads(data)
                assert "extra_data" not in request, "credentials in graph request"
                graph = request["workflow" if is_v2 else "prompt"]
                assert graph["9"]["inputs"]["seed"] == 9007199254740993, "seed lost precision"
                assert graph["9"]["inputs"]["B"] == 3 and graph["9"]["inputs"]["b"] == 1
                assert isinstance(graph["9"]["inputs"]["gain"], float)
                image = graph["1"]["inputs"]["image"]
                job_id = digest(graph)
                if is_v2:
                    assert image["__type"] == "core/ASSET" and image["info"]["id"] == "a-input", "missing typed asset"
                    key = self.headers["Idempotency-Key"]
                    assert key and key != state["upload_key"], "missing or reused asset key"
                    if "first" not in state:
                        state["first"] = key, data
                        return self.send({"error": {"code": "queue_full"}}, 429, **{"Retry-After": "1"})
                    assert state["first"] == (key, data), "retry changed the key or body"
                    state["cloud"] = job_id
                    return self.send({"id": job_id, "urls": {"self": "/mounted/job", "cancel": "/mounted/cancel"}}, 201)
                assert image == "unreal/renamed.png", "upload name ignored"
                state["native"] = job_id
                return self.send({"prompt_id": job_id})
            if path == "/native/history/" + state.get("native", ""):
                if state["calls"][path] == 1:
                    return self.send({})  # accepted but not yet in history
                return self.send({state["native"]: {"status": {"status_str": "success"}, "outputs": {
                    "9": {"files": [{"filename": "caption.txt", "type": "output"}]}}}})
            if path in ("/mounted/job", "/mounted/api/v2/jobs/" + state.get("cloud", "")):
                assert self.command == "GET"
                if path == "/mounted/job" and state["calls"][path] == 1:
                    return self.send({"status": "queued", "queue_position": 2})
                if path == "/mounted/job" and state["calls"][path] == 2:
                    return self.send({"status": "running", "progress": {"value": 0.5}})
                return self.send({"status": "succeeded", "outputs": [
                    {"node_id": "9", "id": "a-result", "type": "text", "name": "caption.txt"},
                    {"node_id": "9", "id": "a-retry", "type": "text", "name": "second.txt"}]})
            if path == "/mounted/api/v2/assets/a-result":
                return self.send({"url": "http://127.0.0.1:%d/storage?sig=test" % state["storage"]})
            if path == "/mounted/api/v2/assets/a-retry":
                return self.send({"url": "http://127.0.0.1:%d/second?sig=%d" % (state["storage"], state["calls"][path])})
            if path == "/second":
                assert urlsplit(self.path).query == "sig=%d" % state["calls"][path]
                if state["calls"][path] == 1:
                    return self.send(b"failed", 503)
                return self.send(b"restored")
            if path in ("/native/view", "/storage"):
                return self.send(b"caption bytes")
            raise AssertionError("unexpected request")
        except (AssertionError, KeyError, ValueError, TypeError) as error:
            state["errors"].append((path, str(error)))
            return self.send({"error": "fixture assertion failed"}, 400)

    do_GET = do_POST = dispatch


@contextmanager
def fixture(state):
    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.state = state
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_port
        finally:
            server.shutdown()
            thread.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor", type=Path)
    parser.add_argument("project", type=Path)
    args = parser.parse_args()
    project = args.project.resolve(strict=True)
    if project.suffix != ".uproject" or not __debug__:
        parser.error("Pass a .uproject and run Python without -O.")
    state = {"calls": Counter(), "errors": []}
    with fixture(state) as port, fixture(state) as storage:
        state["storage"] = storage
        sample = project.parent / "Saved" / "Automation" / f"comfy-{port}.png"
        state["source_name"] = sample.name.encode()
        log = project.parent / "Saved" / "Logs" / f"ComfyLoopback-{port}.log"
        print(f"Unreal automation log: {log}", flush=True)
        sample.parent.mkdir(parents=True, exist_ok=True)
        with sample.open("xb") as out:
            out.write(SAMPLE)
        try:
            result = subprocess.run([
                str(args.editor.resolve(strict=True)), str(project), f"-ComfyLoopbackTestPort={port}",
                "-ExecCmds=Automation RunTests Comfy.Backend.Loopback", "-TestExit=Automation Test Queue Empty",
                f"-abslog={log}", "-ini:EditorPerProjectUserSettings:[/Script/ModelContextProtocol.ModelContextProtocolSettings]:bAutoStartServer=False",
                "-unattended", "-NullRHI", "-NoSound", "-NoSplash", "-nop4", "-stdout", "-FullStdOutLogOutput",
            ], env={**os.environ, "COMFY_API_KEY": "never-forward", "COMFY_CLOUD_API_KEY": "never-forward",
                    "COMFY_UNREAL_MOCK_KEY": "fixture-only"}, timeout=240)
        finally:
            sample.unlink()
            print("Loopback calls:", state["calls"], flush=True)
    assert not state["errors"], state["errors"]
    lines = log.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    completed = [line for line in lines if "Test Completed." in line and "Comfy.Backend.Loopback" in line]
    if result.returncode or len(completed) != 1 or "Result={Success}" not in completed[0]:
        for line in lines:
            if "LogComfy:" in line or "LogAutomation" in line or "Error:" in line:
                print(line)
        raise AssertionError(f"Loopback automation did not succeed (exit {result.returncode}); inspect {log}")
    for path in ("/denied/object_info", "/native/upload/image", "/native/prompt", "/native/view", "/mounted/api/v2/assets", "/storage"):
        assert state["calls"][path] == 1, (path, state["calls"])
    assert state["calls"]["/mounted/api/v2/jobs"] == 2, state["calls"]
    assert state["calls"]["/native/history/" + state["native"]] == 2, state["calls"]
    assert state["calls"]["/mounted/job"] == 3, state["calls"]
    assert state["calls"]["/mounted/api/v2/jobs/" + state["cloud"]] == 1
    assert state["calls"]["/mounted/api/v2/assets/a-result"] == 1
    assert state["calls"]["/mounted/api/v2/assets/a-retry"] == state["calls"]["/second"] == 2
    assert state["calls"]["/router/v2/models/provider/failed/requests"] == 1
    assert state["calls"]["/router/v2/models/provider/capped/estimate"] == 1
    assert not state["calls"]["/router/v2/models/provider/capped/requests"]
    mixed = "/router/v2/models/provider/mixed/requests"
    assert state["calls"][mixed] == state["calls"][mixed + "/mixed-id/status"] == 1
    assert state["calls"][mixed + "/mixed-id"] == 3
    for file in ("preview.png", "asset.glb", "asset.fbx", "asset.stl"):
        assert state["calls"]["/mixed/" + file] == 1, state["calls"]
    assert state["calls"]["/output.png"] == 1 and state["calls"]["/untrusted"] == 0
    # Only the authorized Image request may upload. A pending result must never resubmit a job.
    assert state["calls"][TATAMI_ASSETS] == state["calls"][TATAMI_ASSETS + "/tile-input"] == 1
    assert state["calls"][TATAMI_MODELS + "text-to-material/estimate"] == 1
    for mode in ("image", "text"):
        submit = TATAMI_MODELS + mode + "-to-material/requests"
        assert state["calls"][submit] == 1
        assert state["calls"][submit + "/queue-" + mode] == (3 if mode == "text" else 1)
        for key in (MAPS + ("texture",) if mode == "text" else MAPS):
            assert state["calls"][f"/fixture/{mode}/{key}.png"] == (2 if mode == "text" and key == "height" else 1)
    print("Loopback backend checks passed.")


if __name__ == "__main__":
    main()
