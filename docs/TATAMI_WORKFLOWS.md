# How the Tatami templates become Unreal workflows

[Developer guide](DEVELOPMENT.md) · [Portable interface](MANIFEST.md) · [Template sources and checksums](../Resources/Templates/README.md)

Open **Text to Material** in Graph and you can trace the wires from MiniMax H3 to five material maps. Pick the same workflow in a Blueprint and you get a **Surface** input and a **Seed**. Both views come from the same ComfyUI template. This guide follows the conversion and shows how to check it when a template changes.

Desktop, Comfy Cloud and deployments run the converted graphs. If you selected **Comfy Router** in Texture Generator, skip to [the two hosted models](#tatami-on-comfy-router). They use the same Unreal material importer and take different inputs.

![The texture generation group of the bundled Text to Material template, with MiniMax H3 conditioning, seamless tiling and sampling nodes in the embedded ComfyUI editor](screenshots/tatami-graph.png)

## Start with the two source files

We took the original editor graphs from `comfyui_workflow_templates` 0.11.139 as installed with ComfyUI 0.49.2. The [source notes](../Resources/Templates/README.md) identify the JSON package, upstream license and SHA-256 hashes. Keep each template's filename the same across these three directories.

| Workflow | ComfyUI editor graph | Generated API bundle | Unreal asset |
| --- | --- | --- | --- |
| Image to Material | [48 nodes, 69 links](../Resources/Templates/image_tatami_i2mat.json) | [47 nodes, 13 inputs, 5 outputs](../Resources/Workflows/image_tatami_i2mat.json) | [image_tatami_i2mat](../Content/Workflows/image_tatami_i2mat.uasset) |
| Text to Material | [58 nodes, 81 links](../Resources/Templates/image_tatami_t2mat.json) | [56 nodes, 17 inputs, 6 outputs](../Resources/Workflows/image_tatami_t2mat.json) | [image_tatami_t2mat](../Content/Workflows/image_tatami_t2mat.uasset) |

The template preserves the canvas layout, notes, groups, widget values and bypass states. The generated bundle pairs a runnable `prompt` with a version 1 [`comfy_interface`](MANIFEST.md). The `UComfyWorkflow` asset holds both representations so a Blueprint can reference the workflow by its Unreal package path.

## Follow one wire through the converter

The [Python converter](../tools/build_tatami_workflows.py) implements the export rules for these two flat graphs. For a different workflow, use **Send to Unreal** in Graph or import an API export.

1. **Index and validate.** `build()` requires unique IDs and rejects nested subgraphs. `api_prompt()` checks the destination link ID and both socket types. Each linked input becomes a pair such as `["124", 0]`, meaning output zero of node 124.
2. **Bind values by name.** Start with `widgets_values_named`, drop the frontend controls `upload` and `control_after_generate`, then apply the wires. A connection takes precedence over a widget value. Preserve each active node's ID as a string, its `class_type`, inputs and frontend display title in `_meta.title`.
3. **Resolve the bypass.** The text template routes decoded pixels from node 124 through an optional half-tile inspection offset at 120. Its mode is 4, so the API graph connects 124 directly to `SaveImage` at 121. Keep 121. It saves the source texture **and** feeds three VAE encoders. The image template feeds the same encoders from `LoadImage` at 99.
4. **Read the notes.** Both templates contain a `MarkdownNote` with model sizes. The converter uses it for the model list and omits it from execution. It checks filenames against loader metadata and download paths. The conversion runs offline and downloads no weights.

You can inspect the resulting text prompt in [the generated JSON](../Resources/Workflows/image_tatami_t2mat.json). These are the connections to check after a template update.

| Input | Text to Material | Image to Material |
| --- | --- | --- |
| `121.inputs.images` | `["124", 0]` | No source save |
| `101.inputs.pixels`, `105.inputs.pixels`, `109.inputs.pixels` | `["121", 0]` | `["99", 0]` |

## Give inputs and outputs stable names

The interface binds each input by node ID and widget. The numbers in the table describe the **base** workflows.

| Form field | Interface name and type | Target |
| --- | --- | --- |
| Source texture | `image` · File | `99.image` with the `SelectedTextures` hint |
| Surface | `prompt` · Text | `115.prompt` with the `Prompt` hint |
| Seed | `seed` · Seed | `117.seed` |

Image mode takes one file plus 12 model inputs. Select a texture or choose a file. The template's `stratified_sandstone.png` is a sample reference. After upload, node 99 receives a server filename on native ComfyUI or a typed `core/ASSET` reference on API v2. The plugin keeps the local path out of the submitted graph.

Text mode takes the prompt and seed plus 15 model inputs. The shared 12 cover Qwen Image Edit 2509, five map-specific LoRAs and three conditioning/VAE pairs. Text mode adds the MiniMax model, text encoder and VAE at 113, 114 and 118. The converter's `MODELS` table names each loader by purpose so two nodes of the same class can expose different files.

The backend matches saved images to the interface by **save node ID**. That keeps the maps identifiable when downloads finish out of order or filenames change.

| Save node | Output name | Portable role | Unreal use |
| --- | --- | --- | --- |
| 69 | `basecolor` | `base_color` | sRGB base color |
| 91 | `normal` | `normal` | Tangent-space normal map |
| 66 | `roughness` | `roughness` | Linear grayscale |
| 79 | `ao` | `ambient_occlusion` | Linear ambient occlusion |
| 82 | `height` | `height` | 16-bit grayscale for parallax |
| 121 | `texture` | `texture` | Separate sRGB source in text mode |

The [Tatami importer](../Source/ComfyEditor/Private/ComfyEditorLibrary.cpp) checks for ambiguous outputs, mismatched map sizes and invalid height precision before creating assets. Preserve the 16-bit grayscale PNG settings on node 82. Its red channel drives a shared `BumpOffset`. For recognized Tatami jobs Unreal flips the normal map's green channel at texture build time and preserves the original pixels. A full material import adds a parent and an instance to the textures, giving seven assets for Image and eight for Text.

For a partial import, select only the outputs you need. A selected source texture can supply base color if the generated `basecolor` map is absent. A height map by itself can be imported as a texture. Include another map to see its parallax effect in a material.

If a fabric looks glossy, open the [imported material instance](user/get-started.mdx#adjust-a-tatami-material-in-unreal) and adjust `RoughnessScale` and `RoughnessBias`. The parent clamps `map.r × scale + bias` to the range 0–1. A positive bias can lift the darkest patches while the map keeps its variation. The viewer's preview controls are temporary. Set lasting overrides on the instance.

## Know which graph you are looking at

| Starting point | What happens |
| --- | --- |
| Home → **Open in Graph** or Texture Generator → **Original template** | The [template bridge](../Resources/Bridge/comfy_unreal_template.js) opens the original editor JSON in a fresh ComfyUI tab. Opening it queues no job. |
| Blueprint → **Run Comfy Workflow** | [`BuildGraph`](../Source/ComfyCore/Private/ComfyWorkflow.cpp) binds the supplied values and uploaded file references to the asset's API graph. |
| Home → **Open in Run** with Desktop, Cloud or a deployment | [Texture Generator](../Source/ComfyEditor/Private/SComfyTextureGenerator.cpp) builds a temporary workflow from the selected model, resolution, seamless setting and maps. |
| Home → **Open in Run** with Comfy Router | Texture Generator calls one hosted model. There is no submitted graph to reopen. |
| Completed workflow → **Open in ComfyUI** | The editor binds the selected job's saved inputs and opens that API graph. ComfyUI lays out its nodes. If the backend or workspace changed, you may need to select the source image again. |

The [recipe builder](../Source/ComfyEditor/Private/ComfyTextureRecipe.cpp) replaces the text branch starting at ID 113 with a [model recipe](../Resources/TextureGenerator/README.md) and preserves the connection through 121. It walks backward from the selected saves, prunes unused branches and bypasses tiling nodes when requested or unsupported. Text can save just the source. Image needs at least one map. This is why a single-map run can have fewer nodes than the base bundle.

## Tatami on Comfy Router

In 0.3, open either Tatami card in **Run** and choose **Comfy Router**. You need a [Comfy API key](INTEGRATIONS.md#accounts-and-workspaces) and permission to spend credits. Router chooses the underlying model and resolution, enables tiling on both axes and generates all five maps. To change the recipe, resolution, tiling or which maps get generated, choose a workflow backend.

| Mode | Router model ID | Request fields |
| --- | --- | --- |
| Text to Material | `comfy-cloud/comfy-tatami-text-to-material` | `prompt` must contain a non-space character and fit within 4,096 Unicode code points. Use an integer `seed` from 0 through 9007199254740991 for exact queue round trips. |
| Image to Material | `comfy-cloud/comfy-tatami-image-to-material` | `image_url` must be a Comfy-signed download link. Use PNG, JPEG or WebP up to 25 MiB, with 64–8192 pixels per side and at most 32,000,000 pixels in total. |

From Blueprint or C++, call [`RunTatamiRouter`](../Source/ComfyCore/Public/ComfySubsystem.h). Set `bText` to true for `Prompt` and `Seed`, or false for an absolute local `ImageFile` path. Supply the Router profile name and set `bAllowCreditSpend` only for an approved run.

1. **Image upload.** For the official `https://api.comfy.org` profile, the [uploader](../Source/ComfyCore/Private/Backends/ComfyTatamiUpload.cpp) validates the bytes and uploads the input under a generated filename to `POST https://cloud.comfy.org/api/v2/assets`. It reads the signed `url` from `GET /api/v2/assets/{id}` and sends that as `image_url`. Text mode skips this step.
2. **Queue.** The subsystem submits the model's JSON to `POST /v2/models/{provider}/{model}/requests`, polls the [Router queue](https://docs.comfy.org/development/comfy-router/queue) and fetches the result. To inspect today's request and response schemas without generating anything, pass the model ID to `GetRouterModelSchema`.
3. **Download and import.** The [result parser](../Source/ComfyCore/Private/ComfyTatamiRouter.cpp) requires a completed task with named PNG links under `output_urls`. It matches `basecolor`, `normal`, `roughness`, `ao` and `height` to the [same roles as the workflow outputs](#give-inputs-and-outputs-stable-names). Text mode also returns `texture`. Unreal downloads the maps immediately because the links expire. Use the job's `Outputs` for local files. The plugin skips saving the raw Tatami response containing those signed links.

The [loopback checks](INTEGRATIONS.md#reproduce-the-checks) cover both request shapes and map downloads without spending credits. Live Router generation with these models still needs verification.

## Reproduce the conversion

Run these checks from the plugin root with Python 3.10+ and Node.js 22.15+. They require no running backend, GPU or generation credits.

```sh
python -B tools/build_tatami_workflows.py --check
node --test tools/test_template_bridge.mjs
```

The first command rebuilds both bundles in memory and compares their serialized contents with the tracked files. The [bridge tests](../tools/test_template_bridge.mjs) use a simulated frontend to check tab handling, UTF-8, error recovery and accidental submissions. A successful conversion verifies the JSON. Check model availability separately on the chosen backend.

### Compare with a real ComfyUI export

An independent check catches a converter and a generated file that agree with each other but differ from ComfyUI. Create an empty `Saved/TatamiReference` directory under the plugin root for the reference files. These exports are local test inputs.

1. In a clean ComfyUI 0.49.2 browser session, load the unmodified **editor JSON** from `Resources/Templates`. Wait for the graph to finish loading. Leave the seed and image widgets untouched.
2. In Chromium DevTools, run the following expression. It copies only the API output to the clipboard and does not queue the graph.

   ```js
   copy(JSON.stringify((await window.app.graphToPrompt()).output, null, 2))
   ```

3. Save the copied JSON as UTF-8 in `Saved/TatamiReference` with the matching filename. Repeat for the other template.

   - `image_tatami_i2mat.api.json`
   - `image_tatami_t2mat.api.json`

4. Compare both reference prompts and both generated bundles.

```sh
python -B tools/build_tatami_workflows.py --check --reference-dir Saved/TatamiReference
```

The comparison sorts JSON object keys. It still checks connections, titles, values and list order. If it fails, check for a changed sample filename, a randomized seed, a wrapper around `output` or different frontend titles. Keep the references independent of the Python output.

### Refresh the shipped assets

After intentionally updating a template, review the converter's node IDs, allowed classes, bypass state, save prefixes and count checks. Update the [source hashes](../Resources/Templates/README.md) and review the recipe builder if the source branch changed. The next command **writes** the two JSON bundles. It also checks each prompt against the corresponding frontend export before writing that bundle.

```sh
python -B tools/build_tatami_workflows.py --reference-dir Saved/TatamiReference
python -B tools/build_tatami_workflows.py --check --reference-dir Saved/TatamiReference
git diff -- Resources/Templates Resources/Workflows
```

1. [Build the plugin](DEVELOPMENT.md#build-from-source) in a disposable Unreal Engine 5.9 project. Open the full editor with a writable plugin copy. The [editor module](../Source/ComfyEditor/Private/ComfyEditorModule.cpp) calls [`ComfyBuiltInAssets::Sync()`](../Source/ComfyEditor/Private/ComfyBuiltInAssets.cpp) at startup. Commandlets skip this step.
2. [`FComfyBuiltInSource`](../Source/ComfyCore/Private/ComfyWorkflow.cpp) pairs the two JSON files by filename, normalizes line endings for the hash and stores the layout in `UiGraphJson`. Changing just the layout also changes the source hash. Sync creates missing packages and refreshes clean, writable assets it owns in `Content/Workflows`.
3. Enable **Show Plugin Content** and inspect both assets under `/ComfyUnreal/Workflows`. Check **Output Log** for `LogComfy` warnings and confirm the expected `.uasset` files changed in the plugin copy you plan to ship. The [workflow library](../Source/ComfyCore/Private/ComfySubsystem.cpp) can use fresh JSON in memory when a generated asset is stale and read-only. A working Studio card alone cannot confirm a refreshed disk asset.
4. Run `Automation RunTests Comfy.` in the editor console. Review [workflow bindings](../Source/ComfyCore/Private/Tests/ComfyTatamiTests.cpp), [shuffled outputs and upload names](../Source/ComfyCore/Private/Tests/ComfyTatamiBackendTests.cpp), [recipe selection](../Source/ComfyEditor/Private/Tests/ComfyTextureRecipeTest.cpp) and [material imports](../Source/ComfyEditor/Private/Tests/ComfyTatamiImportTest.cpp). Keep both source graphs, both bundles and their matching assets together when distributing the plugin.
