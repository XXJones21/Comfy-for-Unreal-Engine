# Copyright Comfy Org. All Rights Reserved.
"""Unreal Canvas adapter. All backend I/O belongs to the Comfy subsystem."""

import hashlib
import json
from pathlib import Path

import unreal


def _subsystem():
    return unreal.get_engine_subsystem(unreal.ComfySubsystem)


def catalog():
    """Return only available names and IDs. Leave endpoint URLs and keys in Unreal."""
    comfy = _subsystem()
    profiles = []
    for name in comfy.get_backend_names():
        profile = comfy.get_backend_profile(name)
        if profile and profile.kind != unreal.ComfyBackendKind.ROUTER:
            profiles.append(str(name))
    return {
        "active": str(comfy.get_active_backend()),
        "profiles": profiles,
        "workflows": [
            {"id": w.get_path_name(), "label": str(w.display_name) or w.get_name()}
            for w in unreal.ComfyEditorLibrary.get_all_workflows()
        ],
    }


def _workflow(path):
    workflow = unreal.ComfyEditorLibrary.find_workflow(path)
    if not workflow or workflow.get_path_name() != path:
        raise ValueError("This Comfy workflow is unavailable. Refresh and select a workflow.")
    return workflow


def _input_type(field):
    if field["type"] == "File":
        source = field.get("hints", {}).get("unreal", {}).get("source", field.get("source", "")).lower()
        if source in ("selectedtextures", "viewportcapture"):
            return "image"
        if source == "selectedmeshes":
            return "mesh"
        return {"image": "image", "audio": "audio", "file": "video",
                "video": "video", "model_file": "mesh"}.get(field["input"], "file")
    return {"Int": "int", "Seed": "int", "Float": "float", "Bool": "boolean",
            "Enum": "choice", "Model": "choice"}.get(field["type"], "text")


def _hint(field):
    if field["type"] == "Seed":
        return "Random"
    if field["type"] == "File":
        return ""
    value = field.get("default", "")
    return value[:128] if isinstance(value, str) else json.dumps(value)


def describe(path):
    return _describe(_workflow(path))


def _describe(workflow):
    # Use the portable interface. Unreal owns detection and migration of legacy manifests.
    manifest = json.loads(workflow.get_interface_manifest_json())
    # A linked widget is already wired inside Comfy. The backend refuses an override.
    linked = {i.name for i in workflow.inputs if i.linked}
    inputs = [
        {"name": field["name"], "label": field.get("label") or field["name"],
         "type": _input_type(field), "file": field["type"] == "File",
         "options": field.get("options", []), "tip": field.get("tooltip", ""),
         "hint": _hint(field)}
        for field in manifest["inputs"] if field["name"] not in linked
    ]
    outputs = [
        {"name": field["name"], "node": field["node_id"],
         "type": "file" if field["kind"] == "Latent" else field["kind"].lower()}
        for field in manifest["outputs"]
    ]
    # Asset authors can edit the manifest independently of the workflow graph.
    signature = json.dumps([workflow.graph_hash, manifest], sort_keys=True, ensure_ascii=False)
    return {"id": workflow.get_path_name(), "label": str(workflow.display_name), "inputs": inputs,
            "outputs": outputs, "revision": hashlib.sha256(signature.encode()).hexdigest()}


def _result(job):
    root = Path(job.get_output_directory()).resolve()
    outputs = []
    for item in job.outputs:
        path = Path(item.local_path).resolve()
        if not path.is_relative_to(root) or not path.is_file():
            raise ValueError(f"Comfy output {item.name} is missing from the job folder.")
        output = {"name": item.name, "node": item.node_id, "path": str(path)}
        if item.kind == unreal.ComfyOutputKind.TEXT:
            output["text"] = path.read_text(encoding="utf-8-sig")
        outputs.append(output)
    return {"job": job.job_id, "backend": str(job.backend), "outputs": outputs}


def run(args, job):
    """Canvas resumes this generator on editor ticks and closes it on cancellation."""
    workflow = _workflow(args["workflow"])
    schema = _describe(workflow)
    if args["revision"] != schema["revision"]:
        raise ValueError("The Comfy workflow changed. Refresh its pins before running it.")
    values = args["values"]
    if values.keys() - {field["name"] for field in schema["inputs"]}:
        raise ValueError("One or more inputs are unavailable. Refresh the workflow pins.")
    for field in schema["inputs"]:
        key = field["name"]
        if field["file"] and key in values:
            if key not in args["wired"] or not Path(values[key]).is_absolute():
                raise ValueError(f"Connect a Canvas file to {field['label']}.")
    task = _subsystem().run_workflow_checked(
        workflow, values, args["backend"] or "None", args["allowCredits"] is True)
    try:
        previous = None
        while not task.is_finished():
            status = task.progress
            current = (max(0.0, status.fraction), status.message or task.get_state_text())
            if current != previous:
                previous = current
                yield job.progress(*current)
            else:
                yield
        if not task.succeeded():
            raise RuntimeError(task.error_message or task.get_state_text())
        return _result(task)
    finally:
        if not task.is_finished():
            task.cancel()
