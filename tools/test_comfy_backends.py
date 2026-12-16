"""Run the editor's Comfy.Backend.Loopback test against two ephemeral loopback ports.

Pass UnrealEditor-Cmd.exe and a built, disposable .uproject. The test creates
five history records there. No real Comfy services or API keys are needed.
"""

import argparse
import hashlib
import json
import os
import subprocess
import threading
from collections import Counter
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit


def digest(graph):
    return hashlib.sha256(json.dumps(graph, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()).hexdigest()


class Handler(BaseHTTPRequestHandler):
    def send(self, body, status=200, **headers):
        raw = isinstance(body, bytes)
        data = body if raw else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "text/plain" if raw else "application/json")
        self.send_header("Content-Length", str(len(data)))
        for key, value in headers.items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(data)

    def dispatch(self):
        path = urlsplit(self.path).path
        state = self.server.state
        state["calls"][path] += 1
        data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        is_v2 = path.startswith("/mounted/")
        try:
            assert self.headers.get("Authorization") == ("Bearer fixture-only" if is_v2 or path.startswith("/router/") else None), "unexpected credential"
            scoped = path in ("/mounted/api/v2/assets", "/mounted/api/v2/jobs")
            assert self.headers.get("X-Comfy-Project-ID") == ("p-fixture" if scoped else None), "incorrect project routing"
            router = "/router/v2/models/provider/"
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
                assert b"loopback-fixture" in data, "missing input bytes"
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
                    return self.send({"id": job_id, "urls": {"self": "/mounted/job", "cancel": "/mounted/cancel"}}, 201)
                assert image == "unreal/renamed.png", "upload name ignored"
                state["native"] = job_id
                return self.send({"prompt_id": job_id})
            if path == "/native/history/" + state.get("native", ""):
                if state["calls"][path] == 1:
                    return self.send({})  # accepted but not yet in history
                return self.send({state["native"]: {"status": {"status_str": "success"}, "outputs": {
                    "9": {"files": [{"filename": "caption.txt", "type": "output"}]}}}})
            if path == "/mounted/job":
                if state["calls"][path] == 1:
                    return self.send({"status": "queued", "queue_position": 2})
                if state["calls"][path] == 2:
                    return self.send({"status": "running", "progress": {"value": 0.5}})
                return self.send({"status": "succeeded", "outputs": [
                    {"node_id": "9", "id": "a-result", "type": "text", "name": "caption.txt"}]})
            if path == "/mounted/api/v2/assets/a-result":
                return self.send({"url": "http://127.0.0.1:%d/storage?sig=test" % state["storage"]})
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
        log = project.parent / "Saved" / "Logs" / f"ComfyLoopback-{port}.log"
        print(f"Unreal automation log: {log}", flush=True)
        sample.parent.mkdir(parents=True, exist_ok=True)
        with sample.open("xb") as out:
            out.write(b"loopback-fixture")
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
    assert state["calls"]["/router/v2/models/provider/failed/requests"] == 1
    assert state["calls"]["/output.png"] == 1 and state["calls"]["/untrusted"] == 0
    print("Loopback backend checks passed.")


if __name__ == "__main__":
    main()
