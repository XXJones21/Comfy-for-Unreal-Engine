"""Regenerate just the Tatami Run forms from the bundled ComfyUI 0.49.2 editor graphs.

    python tools/build_tatami_workflows.py
    python tools/build_tatami_workflows.py --check
    python tools/build_tatami_workflows.py --check --reference-dir PATH

The optional directory contains image_tatami_{i2mat,t2mat}.api.json, each the
output property of await app.graphToPrompt() in ComfyUI. All operations are offline.
"""

import argparse
import json
import re
from pathlib import Path

RESOURCES = Path(__file__).resolve().parents[1] / "Resources"

# Frontend display titles are not serialized in the editor graph for core nodes.
TITLES = {
    "BasicGuider": "Basic Guider",
    "CLIPLoader": "Load CLIP",
    "ConditioningLoader": "Load Conditioning",
    "ConditioningZeroOut": "Conditioning Zero Out",
    "DisableNoise": "DisableNoise",
    "KSampler": "KSampler",
    "KSamplerSelect": "KSamplerSelect",
    "LoadImage": "Load Image",
    "LoraLoaderModelOnly": "Load LoRA",
    "ManualSigmas": "ManualSigmas",
    "MarigoldV2PostProcess": "Marigold V2 Post-Process",
    "MiniMaxH3ImageConditioning": "MiniMax H3 Image Conditioning",
    "ModelSamplingAuraFlow": "ModelSamplingAuraFlow",
    "SamplerCustomAdvanced": "SamplerCustomAdvanced",
    "SaveImage": "Save Image",
    "SaveImageAdvanced": "Save Image (Advanced)",
    "SeamlessTiling": "Seamless Tiling",
    "SeamlessTilingVAE": "Seamless Tiling (VAE)",
    "UNETLoader": "Load Diffusion Model",
    "VAEDecode": "VAE Decode",
    "VAEEncode": "VAE Encode",
    "VAELoader": "Load VAE",
}

# Stable names identify the model's purpose even when several nodes use the same loader.
MODELS = {
    52: ("tatami_model", "Qwen Image Edit 2509", "unet_name"),
    49: ("basecolor_lora", "Base color LoRA", "lora_name"),
    83: ("normal_lora", "Normal LoRA", "lora_name"),
    55: ("roughness_lora", "Roughness LoRA", "lora_name"),
    68: ("ao_lora", "Ambient occlusion LoRA", "lora_name"),
    70: ("height_lora", "Height LoRA", "lora_name"),
    50: ("albedo_conditioning", "Albedo conditioning", "conditioning_name"),
    51: ("albedo_vae", "Albedo VAE", "vae_name"),
    84: ("normals_conditioning", "Normal conditioning", "conditioning_name"),
    85: ("normals_vae", "Normal VAE", "vae_name"),
    71: ("depth_conditioning", "Depth conditioning", "conditioning_name"),
    72: ("depth_vae", "Depth VAE", "vae_name"),
    113: ("minimax_model", "MiniMax H3 Image", "unet_name"),
    114: ("minimax_clip", "MiniMax text encoder", "clip_name"),
    118: ("minimax_vae", "MiniMax VAE", "vae_name"),
}

MAPS = {
    69: ("basecolor", "base_color", "BaseColor", "Texture"),
    91: ("normal", "normal", "Normal", "NormalMap"),
    66: ("roughness", "roughness", "Roughness", "Masks"),
    79: ("ao", "ambient_occlusion", "AO", "Masks"),
    82: ("height", "height", "Height", "Masks"),
}


def api_prompt(nodes, links):
    """Reproduce graphToPrompt for these flat templates using their named widgets."""
    wires = {}
    for link, src, slot, dest, index, kind in links:
        pin = nodes[dest]["inputs"][index]
        if pin["link"] != link or pin["type"] != kind or nodes[src]["outputs"][slot]["type"] != kind:
            raise ValueError(f"Invalid {kind} link {link}")
        wires[link] = [str(src), slot]

    # The optional half-tile inspection offset is bypassed. Its downstream SaveImage still
    # supplies the three VAE encoders, so keep that node and redirect just its image input.
    if 120 in nodes:
        offset = nodes[120]
        if offset["type"] != "ImageOffset" or offset["mode"] != 4:
            raise ValueError("Expected the bypassed ImageOffset at #120")
        for link in offset["outputs"][0]["links"]:
            wires[link] = wires[offset["inputs"][0]["link"]]

    prompt = {}
    for node_id, node in sorted(nodes.items()):
        kind = node["type"]
        if node_id == 120 or kind == "MarkdownNote":
            continue
        if node["mode"] != 0 or kind not in TITLES:
            raise ValueError(f"Review unsupported node #{node_id} ({kind})")
        inputs = dict(node.get("widgets_values_named", {}))
        if node.get("widgets_values") and not inputs:
            raise ValueError(f"Missing named widgets at #{node_id}")
        # Both are frontend controls, absent from the backend node schema.
        inputs.pop("control_after_generate", None)
        inputs.pop("upload", None)
        for pin in node.get("inputs", []):
            if pin["link"] is not None:
                inputs[pin["name"]] = wires[pin["link"]]
        prompt[str(node_id)] = {"inputs": inputs, "class_type": kind, "_meta": {"title": TITLES[kind]}}
    return prompt


def model_inputs(nodes, prompt, text):
    # Copy the file names, download metadata and sizes supplied by Comfy Org. No weights are fetched.
    note = next(n["widgets_values"][0] for n in nodes.values() if n["type"] == "MarkdownNote")
    sizes = dict(re.findall(r"\[([^]]+\.safetensors)\]\([^)]+\) \(([\d.]+ [MG]B)\)", note))
    for node_id, (name, label, widget) in MODELS.items():
        if not text and node_id >= 113:
            continue
        model, = nodes[node_id]["properties"]["models"]
        file = prompt[str(node_id)]["inputs"][widget]
        if file != model["name"] or not model["url"].endswith("/" + model["directory"] + "/" + file):
            raise ValueError(f"Model metadata disagrees with node #{node_id}")
        yield {
            "name": name, "label": label, "node_id": str(node_id), "input": widget, "type": "Model",
            "prefer": [file], "family": "MiniMax H3" if node_id >= 113 else "Comfy Tatami",
            "download": {"file": file, "folder": model["directory"], "size": sizes[file], "url": model["url"]},
        }


def build(canvas, text):
    nodes = {n["id"]: n for n in canvas["nodes"]}
    if len(nodes) != len(canvas["nodes"]) or canvas.get("definitions", {}).get("subgraphs"):
        raise ValueError("Expected the original flat Tatami template with unique node IDs")
    prompt = api_prompt(nodes, canvas["links"])
    if text:
        inputs = [
            {"name": "prompt", "label": "Surface", "node_id": "115", "input": "prompt", "type": "Text",
             "tooltip": "Describe a seamless surface viewed from above under even lighting.",
             "hints": {"unreal": {"source": "Prompt"}}},
            {"name": "seed", "label": "Seed", "node_id": "117", "input": "seed", "type": "Seed"},
        ]
    else:
        inputs = [
            {"name": "image", "label": "Source texture", "node_id": "99", "input": "image", "type": "File",
             "tooltip": "Select a texture in the Content Browser or choose an image file.",
             "hints": {"unreal": {"source": "SelectedTextures"}}},
        ]
    inputs.extend(model_inputs(nodes, prompt, text))
    outputs = []
    for node_id, (name, role, slot, rule) in MAPS.items():
        save = prompt[str(node_id)]
        if save["class_type"] != "SaveImageAdvanced" or save["inputs"]["filename_prefix"] != "tatami_" + name:
            raise ValueError(f"Expected the {name} output at #{node_id}")
        outputs.append({"name": name, "node_id": str(node_id), "kind": "Image", "role": role,
                        "hints": {"unreal": {"slot": slot, "import": rule}}})
    if text:
        outputs.append({"name": "texture", "node_id": "121", "kind": "Image", "role": "texture",
                        "hints": {"unreal": {"import": "Texture"}}})
    manifest = {
        "version": 1, "display_name": "Text to Material" if text else "Image to Material", "category": "Material",
        "description": ("MiniMax H3 Image generates a seamless texture from your prompt. "
                        "Comfy Tatami turns it into five PBR maps." if text else
                        "Comfy Tatami turns a texture into base color, normal, roughness, ambient occlusion and height maps."),
        "inputs": inputs, "outputs": outputs, "hints": {"unreal": {"group": "Starter"}},
    }
    if len(prompt) != (56 if text else 47) or len(inputs) != (17 if text else 13):
        raise ValueError("Unexpected Tatami node or input count")
    for item in inputs:
        value = prompt[item["node_id"]]["inputs"][item["input"]]
        if type(value) is not (int if item["type"] == "Seed" else str):
            raise ValueError(f"Invalid binding for {item['name']}")
    return {"comfy_interface": manifest, "prompt": prompt}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check the committed bundles without writing.")
    parser.add_argument("--reference-dir", type=Path, help="Compare both prompts against real frontend exports.")
    args = parser.parse_args()
    for stem in ("image_tatami_i2mat", "image_tatami_t2mat"):
        source = RESOURCES / "Templates" / (stem + ".json")
        target = RESOURCES / "Workflows" / source.name
        bundle = build(json.loads(source.read_text(encoding="utf-8")), stem.endswith("_t2mat"))
        if args.reference_dir:
            reference = args.reference_dir / (stem + ".api.json")
            expected = json.loads(reference.read_text(encoding="utf-8"))
            if json.dumps(bundle["prompt"], sort_keys=True) != json.dumps(expected, sort_keys=True):
                raise SystemExit(f"API prompt differs from {reference}")
        content = json.dumps(bundle, ensure_ascii=False, indent=1, allow_nan=False) + "\n"
        if args.check:
            if not target.exists() or target.read_text(encoding="utf-8") != content:
                raise SystemExit(f"Regenerate {target} with {Path(__file__).name}")
        else:
            target.write_bytes(content.encode("utf-8"))
        interface = bundle["comfy_interface"]
        print(f"{stem}: {len(bundle['prompt'])} nodes, {len(interface['inputs'])} inputs, {len(interface['outputs'])} outputs")


if __name__ == "__main__":
    main()
