# Portable workflow interface

New bundles pair `prompt` (the ComfyUI API graph) with `comfy_interface` version 1. The Unreal importer also accepts the older `comfy_unreal` and server-library `manifest` wrappers. `GetInterfaceManifestJson()` exports just the portable interface. For a complete bundle, pair that object with the workflow’s `ApiGraphJson` parsed as JSON.

When a ComfyUI canvas and API graph arrive together, the importer reads the canvas’s `extra` object. An explicit portable interface takes priority, followed by legacy migration, App Mode `linearData`, and graph detection. Missing input or output lists are detected independently. An explicit empty list stays empty. A malformed portable interface fails import and preserves the previous workflow.

## Example bundle

For a complete example with multiple outputs, see [how we converted both Tatami workflows](TATAMI_WORKFLOWS.md). This small example exposes one file input and one saved image.

```json
{
  "comfy_interface": {
    "version": 1,
    "display_name": "Image pass-through",
    "category": "Texture",
    "hints": {"unreal": {"group": "Utilities"}},
    "inputs": [
      {"name": "source", "node_id": "1", "input": "image", "type": "File",
       "hints": {"unreal": {"source": "SelectedTextures"}}}
    ],
    "outputs": [
      {"name": "albedo", "node_id": "2", "kind": "Image", "role": "base_color",
       "hints": {"unreal": {"slot": "BaseColor"}}}
    ]
  },
  "prompt": {
    "1": {"class_type": "LoadImage", "inputs": {"image": ""}},
    "2": {"class_type": "SaveImage", "inputs": {"images": ["1", 0], "filename_prefix": "Comfy"}}
  }
}
```

## Values and presets

Each input needs a unique name, an existing node and widget, and a type. Supported types are `String`, `Text`, `Int`, `Float`, `Bool`, `Seed`, `File`, `Enum` and `Model`. The portable JSON uses typed values. Unreal text maps remain available for Blueprint and editor compatibility. Enum options, numeric bounds, and target conflicts are checked before submission. `step` is a UI hint.

Named overrides win over the manifest default, then the saved graph. A new run draws a new seed when unset or negative. A linked widget keeps its connection. Imported file defaults never authorize reading a local file. Pick a file or wire an asset to upload it. The graph can already contain a remote reference. File overrides in imported presets are rejected.

For example, a preset can contain `{"name":"Draft","values":{"steps":8,"enabled":true}}` when those names and types are exposed. Use `GetPresetValues` to retrieve a checked text map. Use `BindInputsJson` to validate typed input values.

Model fields can list preferred files in `prefer`, a model `family` and a `download` object with file, folder, size and URL. Matching tries filenames and then substrings. A required model with no match stops the run.

## Outputs

Use `Image`, `Audio`, `Video`, `Mesh`, `Text` or `File`. A role describes the output across hosts. Put Unreal choices under `hints.unreal`. Older Texture, Music and Sound kinds migrate to Image or Audio. Other host hints are preserved.

| Output or slot | Unreal result |
| --- | --- |
| Image, BaseColor or Emissive | sRGB Texture2D |
| Normal | Linear normal map |
| Roughness, Metallic, AO, Height, ORM or Opacity | Linear masks |
| Audio | SoundWave |
| Mesh | StaticMesh |
| Text, video or other files | Job folder on disk |

A slot can be overridden through `hints.unreal.slot`. An explicit `hints.unreal.import` selects Texture, NormalMap, Masks, UserInterface, Sound, StaticMesh, Auto or None. All members of a batch stay in the job’s outputs. `GetOutput` returns the first match by name, then falls back to node ID.
