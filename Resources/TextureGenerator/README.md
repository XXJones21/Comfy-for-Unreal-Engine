# Texture Generator model presets

[`models.json`](models.json) contains the source-image stage of Text to Material.
The 2026-12-16 snapshot covers 8 open models and 25 partner models, with 49
ComfyUI API graphs across the available resolution choices. MiniMax H3 Image
is the default. The plugin adds the requested Tatami map branches separately.

## Source

The presets follow Comfy-Org's [Texture Generator](https://comfy.org/apps/texture-generator/desktop.html)
as loaded by [Comfy Desktop](https://github.com/Comfy-Org/Comfy-Desktop/blob/e36d340/packages/host-contract/src/shared/appsLocation.ts).
The upstream [workflow](https://comfy.org/apps/texture-generator/workflow.js?v=390b66545291),
[open models](https://comfy.org/apps/texture-generator/open-models.js?v=390b66545291)
and [partner models](https://comfy.org/apps/texture-generator/partner-images.js?v=390b66545291)
define the graph inputs, available sizes and model dependencies. This file
contains data only. Model weights and the web app are separate.

## Using the data

- Pick the entry by `id` and copy its `2k` graph, or its `4k` graph if `big`
  is true. These are Desktop's requested tiers. The actual dimensions depend
  on the model.
- Replace `__COMFY_SURFACE_PROMPT__` with the full formatted surface prompt
  as a JSON string value. Apply Desktop's surface formatting only once.
- When `seed` is true, replace every numeric `123456789` input marker.
  Ideogram uses both `seed` and `noise_seed`. Partner graphs use the seed
  modulo 2³¹. Partner models can incur charges even through a local backend.
- `seamless` indicates source-model support for seamless generation.
  The presets retain all applicable tiling nodes. When tiling is disabled,
  bypass the tiling nodes in the assembled workflow.
- Node `121` saves the source as `texture_image`. Desktop and both the
  2K and 4K text recipes feed its output `["121", 0]` to the Tatami encoders.
- For local preflight, each `files` entry identifies a loader class in
  `node` and its filename input in `field`. Match `name` against the
  loader's choices. The remaining fields describe the model folder, label,
  byte size and download URL. Ideogram's LoRA uses the graph's actual
  `LoraLoader` class. Partner presets have an empty source file list.

## Checking an update

Compare each graph with the upstream text workflow for its model and size
using `maps: []` and `seamless: true`. Vary the prompt and seed to locate
all dynamic inputs. After normalizing these inputs and the filename prefix,
all remaining node inputs and links should match. Check that every node is
reachable from `121`, each graph contains a single prompt marker, and a
`4k` graph exists exactly when `big` is true.
