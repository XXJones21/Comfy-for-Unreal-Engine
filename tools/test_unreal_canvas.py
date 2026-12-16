# Copyright Comfy Org. All Rights Reserved.
"""Run in the Unreal Python commandlet. Does not submit a job to a backend."""

import json
from types import SimpleNamespace
from unittest.mock import Mock, patch


def main():
    import unreal
    import comfy_unreal_canvas as canvas

    catalog = canvas.catalog()
    assert catalog["profiles"], catalog
    assert catalog["workflows"], "No workflows in the Comfy catalog"
    schemas = [canvas.describe(entry["id"]) for entry in catalog["workflows"]]
    texture = next(schema for schema in schemas if schema["label"] == "Seamless Texture")
    types = {entry["name"]: entry["type"] for entry in texture["inputs"]}
    assert types["prompt"] == "text" and types["seed"] == "int", types
    assert any(field["type"] == "image" for field in texture["outputs"])
    assert any(field["type"] == "image" for s in schemas for field in s["inputs"] if field["file"])
    assert json.loads(json.dumps(schemas)) == schemas
    assert hasattr(unreal.ComfySubsystem, "run_workflow_checked")

    # A mismatched revision is rejected before the backend can be contacted.
    request = {"workflow": texture["id"], "revision": "old"}
    try:
        next(canvas.run(request, None))
    except ValueError as error:
        assert "changed" in str(error)
    else:
        raise AssertionError("The stale workflow was accepted")

    # Exercise the real reflected call. A Cloud request without permission must
    # fail synchronously, before accessing credentials, uploads or the network.
    cloud = next((name for name in catalog["profiles"]
                  if canvas._subsystem().get_backend_profile(name).kind == unreal.ComfyBackendKind.CLOUD), None)
    if cloud:
        blocked = {"workflow": texture["id"], "revision": texture["revision"],
                   "backend": cloud, "allowCredits": False, "wired": [], "values": {"prompt": "probe"}}
        try:
            next(canvas.run(blocked, None))
        except RuntimeError as error:
            assert "Spending was not allowed" in str(error), str(error)
        else:
            raise AssertionError("A paid run was accepted without permission")

    # Exercise the same generator that Canvas advances, replacing only the submission.
    request = {"workflow": texture["id"], "revision": texture["revision"],
               "backend": "", "allowCredits": False, "wired": [], "values": {"prompt": "test"}}
    job = Mock()
    job.progress = SimpleNamespace(fraction=0.5, message="Sampling")
    job.is_finished.return_value = False
    runner = SimpleNamespace(progress=lambda fraction, text: (fraction, text))
    with patch.object(canvas, "_subsystem") as subsystem:
        submit = subsystem.return_value.run_workflow_checked
        submit.return_value = job
        steps = canvas.run(request, runner)
        assert next(steps) == (0.5, "Sampling")
        assert submit.call_args.args[1:] == ({"prompt": "test"}, "None", False)
        steps.close()
        job.cancel.assert_called_once()

        job.is_finished.return_value = True
        job.succeeded.return_value = False
        job.error_message = "test failure"
        try:
            next(canvas.run(request, runner))
        except RuntimeError as error:
            assert str(error) == "test failure"
        else:
            raise AssertionError("A failed job was reported as a success")
        job.cancel.assert_called_once()

    unreal.log(f"Comfy Canvas smoke test passed with {len(schemas)} workflows.")


if __name__ == "__main__":
    main()
