# Comfy Tatami templates

Comfy Org publishes these workflows and previews in
[workflow_templates](https://github.com/Comfy-Org/workflow_templates).
The files here come from `comfyui_workflow_templates` 0.11.139 installed with
ComfyUI 0.49.2. Both templates require ComfyUI 0.49.0 or later according to the
package's `templates/index.json`.

The JSON files are unchanged ComfyUI editor workflows (format 0.4) from
`comfyui_workflow_templates_json` 0.1.163. Each workflow references model
files that must be available on the backend. This directory contains no model
weights or sample inputs.

See [how we converted both templates for Unreal](../../docs/TATAMI_WORKFLOWS.md)
for the executable bundles, their exposed inputs and the verification steps.

The [preview PNGs](../Icons/Tatami/) show the fully rendered sandstone
(Image to Material) and foliage (Text to Material) spheres. FFmpeg converted
the 960 × 960 `-1.webp` files from `comfyui_workflow_templates_media_assets_03`
0.1.19 to PNG. The decoded RGBA pixels match the originals.

## SHA-256 checksums

The upstream JSON and WebP hashes match `manifest.json` in
`comfyui_workflow_templates_core` 0.3.428, bundle `media-assets-03`.
Use LF line endings when verifying the original JSON bytes.

| File | SHA-256 |
| --- | --- |
| `image_tatami_i2mat.json` | `eced863381dc0833e1dc580a802ab38a7aae6d22a2f338a89a3a019aa1d92952` |
| `image_tatami_i2mat-1.webp` | `0dc187ff502aee3b1c97cdaf2e85215189b7da97323e7579e62b9f2e19a93e55` |
| `image_tatami_i2mat.png` | `1ddf1b45006e89d53be8d694a1c8e89348904a2411143e92a8dd64eaa8f0efb4` |
| `image_tatami_t2mat.json` | `c5ae27d5c193500bc8658c7e92c45318bb89b7fc57da7f8b7cb94ada7b547d33` |
| `image_tatami_t2mat-1.webp` | `8fd3253a76cc81981d8254a59202e95bec95b49bbbc5e7e13491c4584c384af3` |
| `image_tatami_t2mat.png` | `459ecde589d2a732c735e5f5e47d42a76047a799a98980c15d0f84c6e3ad1731` |

## Upstream license

```text
MIT License

Copyright (c) 2023-present Comfy Org

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
