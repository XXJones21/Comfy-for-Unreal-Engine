<div align="center">

<img src="Resources/Icons/ComfyIcon40.png" width="56" height="56" alt="Comfy logo">

# Comfy for Unreal

**Unreal Engine 5.9 · Windows x64 · 0.2.0 alpha**

[Install](#install) · [Comfy Tatami](#create-a-material-with-comfy-tatami) · [Backends](#backends-and-accounts) · [Unreal Canvas](#unreal-canvas) · [Unreal MCP](#unreal-mcp) · [Developer checks](#developer-checks)

</div>

Run ComfyUI workflows in the Unreal Editor and import the results as textures, materials, sound waves and static meshes. **Comfy Studio** gives artists a native form and an embedded ComfyUI graph. Unreal Canvas, Blueprints, Python, C++ and Unreal MCP can use the same workflow assets.

![Comfy Studio Home in Unreal Engine 5.9 with both Tatami workflows and the six other starters](docs/screenshots/studio-home-ue59.png)

The two material cards show the [official Tatami template previews](Resources/Templates/README.md). Choose **Open in Run** for native inputs or **Open in Graph** for the full ComfyUI workflow.

## Install

This alpha targets the **UE 5.9 Win64 editor**. You need a running ComfyUI backend with the nodes and models your workflow uses. Comfy Desktop can host it locally. The backend clients are built into the plugin. You can run the starters without installing the Python SDK or a ComfyUI extension.

1. Close the project in Unreal. Place the plugin folder under your project's `Plugins` directory. The descriptor should be at `YourProject/Plugins/ComfyUnreal/ComfyUnreal.uplugin`.
2. For a Git checkout or a source ZIP, follow [Build from source](#build-from-source). If you have a compiled package matching your editor build, use the included Win64 binaries.
3. Open the project and enable **Edit → Plugins → Comfy for Unreal**. Restart the editor when prompted. The plugin enables Epic's ToolsetRegistry and Python Editor Script Plugin. [Unreal Canvas](#unreal-canvas) is optional.
4. Start a local ComfyUI installation in Comfy Desktop. In Unreal, click **Comfy** in the level editor toolbar or open **Tools → Comfy Studio**.
5. On **Home**, pick **Desktop** above **Settings**. Choose **Check** or **Retry** and verify that the connected address is the one you intended. For a hosted backend, see [Backends and accounts](#backends-and-accounts).

## Create a material with Comfy Tatami

Tatami requires ComfyUI **0.49.0 or later**. The templates shipped here come from ComfyUI 0.49.2. Install the model weights separately on the machine running ComfyUI. The sizes below describe disk space.

| Workflow | Local model requirements |
| --- | --- |
| Image to Material | [12 Tatami files](https://huggingface.co/Comfy-Org/Comfy-Tatami) totaling about 27.74 GiB |
| Text to Material | The same 12 files plus the [MiniMax H3 image model and VAE](https://huggingface.co/Comfy-Org/MiniMax-H3-Image) and [text encoder](https://huggingface.co/Comfy-Org/MiniMax-H3). About 73.65 GiB for all 15 files |

1. Open **Models** on the Home card for paths relative to ComfyUI's model directory. Preserve the subfolders when installing the files. Use **Check** in Studio after installing them.
2. Choose **Open in Run**. For **Image to Material**, select a 2D texture in the Content Browser and click **Use selection**, or drop a top-down image into **Source texture**. For **Text to Material**, describe the surface and set a seed or leave **Randomize** on.
3. Expand **Models** in the form to review the selected files. Keep **Create a PBR material from all five maps** enabled. Choose a destination, which defaults to `/Game/Comfy/Generated`.
4. Press **Run**. Use the map tabs to inspect **base color**, **normal**, **roughness**, **ambient occlusion** and **16-bit height**. If you turned off **Import results when they finish**, click **Import**.
5. Click **Show in Content Browser** and double-click the new material instance (`MI_…`) to inspect it on the preview sphere. To try it in your level, drag the instance onto a mesh or select a sphere and click **Replace on selection**. This replaces every material slot on the selected actors. Use **Revert** to restore the previous assignments.

The importer creates five textures, a parent material and an instance. Text to Material also keeps the generated source texture. Adjust `Tiling` and `HeightRatio` on the instance. Height drives parallax through `BumpOffset` and leaves the mesh geometry unchanged. For the two bundled Tatami workflows, Unreal enables **Flip Green Channel** on the normal texture to convert from +Y up. The source PNG stays intact. If you imported a material with an earlier build, enable this setting on its normal texture and save it. Imports identified only by map names keep the supplied orientation.

**Open in Graph** opens the original template in a new ComfyUI tab on Desktop or Cloud. Opening the form or the graph does not queue a run. In the image template, supply your own source image.

## Backends and accounts

Configure shared profiles in **Project Settings → Plugins → Comfy**. Desktop, Comfy Cloud and Comfy Router are available by default. Your active selection is saved per user. The picker and **Settings** move from the Home sidebar to the status line in the Run form and Graph.

| Profile | When to use it | Connection |
| --- | --- | --- |
| Desktop | Local or network ComfyUI | Native ComfyUI, default `http://127.0.0.1:8188`. Discovery checks configured Desktop ports, 8188 and 8000, plus 8189 when a local Desktop installation is detected. |
| Comfy Cloud | Hosted workflow runs | `https://cloud.comfy.org` with Studio sign-in or a Comfy API key |
| Deployment | A workflow deployed to Comfy API v2 | An HTTPS endpoint under `.run.comfy.app` and an API key |
| Local API v2 | ComfyUI behind a separately running API proxy | Set the local profile's protocol to API v2 and supply the proxy URL. |
| Comfy Router | A single partner model request | `https://api.comfy.org` and an API key. Use **Run Comfy Router Model**. Router has no workflow graph. |

**Sign in and switch workspaces.** Choose **Log in** on Home, complete sign-in in the embedded browser, then choose **Back to Studio**. Signing in leaves the current backend selected. Choose **Comfy Cloud** to run there. Click **Credits** to refresh your balance. Use the workspace menu to switch workspaces or **Log out**. Save Cloud graph edits first, since switching can reload the page. Keep Studio open until browser-backed jobs finish, then switch workspaces or sign out.

**Credentials.** The embedded session lives in `Saved/Comfy/Browser`. Signing out or switching workspaces leaves configured API keys unchanged. For the official services, set `COMFY_API_KEY` or enter your [API key](https://platform.comfy.org/profile/api-keys) in **Editor Preferences → Plugins → Comfy**. A valid API key takes precedence over the browser session. Cloud and deployment profiles with a **Project ID** require a key. For other origins, configure a dedicated environment variable. Local Partner Nodes also require **Send Partner Node Key** on a trusted, fixed endpoint.

**Credit use.** Cloud, deployments, Router and local Partner Nodes can spend credits. Profiles allow spending by default. Disable **Allow Credit Spend** on a profile to block paid runs. With spending disabled, Unreal checks the local server’s node catalog before upload and rejects unknown or paid nodes. Use trusted backends. See [routing, credentials and spending](docs/INTEGRATIONS.md) for details.

## Starter workflows

All eight starters ship as assets in `/ComfyUnreal/Workflows`. Enable **Show Plugin Content** in the Content Browser to find them. Check model and node availability on the chosen backend.

| Template | Asset name | Result |
| --- | --- | --- |
| Text to Material | `image_tatami_t2mat` | MiniMax H3 source texture and five Tatami maps |
| Image to Material | `image_tatami_i2mat` | Five Tatami maps from an existing image |
| Seamless Texture | `texture_seamless` | Surface texture from a prompt with FLUX.2 Klein |
| Texture Restyle | `texture_restyle` | Edited copy of a texture from an instruction with FLUX.2 Klein |
| Texture Upscale | `texture_upscale` | Higher-resolution image with Real-ESRGAN |
| Sound Effect | `audio_sound_effect` | Sound effect or ambience up to 47 seconds with Stable Audio Open |
| Music Track | `audio_music` | Instrumental music or vocals with ACE-Step 1.5 |
| Image to Mesh | `mesh_image_to_mesh` | Untextured static mesh from one image with Hunyuan3D |

### Bring your own workflow

- In **Graph**, select **Send to Unreal** to save the graph under `/Game/Comfy/Workflows`. To import a JSON file in the Content Browser, use ComfyUI's **Export (API)** format.
- Studio uses a portable [`comfy_interface` manifest](docs/MANIFEST.md) for named inputs, presets and outputs. It also reads older `comfy_unreal` and `manifest` tags, App mode choices and detected graph inputs. The optional separate ComfyUI extension can expose widgets, tag outputs and publish a server workflow library.
- **Workflows** lists project and server workflows. **Recents** reopens earlier jobs. The project stores job records and outputs in `Saved/Comfy/Jobs`. Review prompts, filenames and identifiers in job history and imported asset metadata before sharing.

## Unreal Canvas

The optional **Run Comfy Workflow** node runs in the **web Graph** of Epic's experimental Unreal Canvas. The extension targets Canvas server 1.1.0 and plugin API 1.83.0. The separate native Slate graph editor does not load this extension.

1. Enable **Unreal Canvas** alongside **Comfy for Unreal** and restart. In Canvas, review **Settings → Extensions → Plugins → Comfy for Unreal** and choose **Allow**.
2. Connect Canvas to the same editor and confirm Python access. Add **Run Comfy Workflow** to a web Graph, then choose **Refresh workflows and pins**.
3. Select a workflow and backend. Wire inputs or enter values, connect an output and click **Run this node**. The card also returns a **Comfy job ID**.

**Allow credits** starts off. Paid jobs need permission on both the node and the backend profile. See the [Canvas setup and troubleshooting guide](docs/UNREAL_CANVAS.md) for file pins, workflow revisions and connection options.

## Blueprints, Python and C++

### Blueprints

Place **Run Comfy Workflow** and choose a **Workflow** asset to expose its typed pins. The async node passes the job to **On Progress**, **On Completed** and **On Failed**. For an image, call **Load Texture From Job** with the output name, such as `basecolor` for Tatami or `albedo` for Seamless Texture. Use **Create Material From Job** in an Editor Utility Blueprint to build and save a material.

To reuse a form, create a **Comfy Inputs** variable, select its workflow in **Default Value**, then connect it to **Inputs** and leave the node's **Workflow** pin empty. **Instance Editable** lets designers change values per actor. Chain **Set Text**, **Set Seed** or **Set Texture** to override individual fields. An unset or negative seed randomizes on each run. See the [texture pad tutorial](docs/user/tutorial-texture-pad.mdx).

### Python

This editor example runs **Seamless Texture** on the local Desktop profile with credit use disabled. Install the workflow's models first.

```python
import unreal

comfy = unreal.get_engine_subsystem(unreal.ComfySubsystem)
workflow = unreal.ComfyEditorLibrary.find_workflow("texture_seamless")
if workflow is None:
    raise RuntimeError("Seamless Texture is missing from the workflow library")

job = comfy.run_workflow_checked(
    workflow, {"prompt": "weathered red brick"}, "Desktop", False
)
print(job.job_id, job.get_state_text())
```

The call returns immediately. Check `job.succeeded()` on a later tick or open **Recents**. A failed job exposes `job.error_message`. A successful job exposes `job.outputs` and `job.get_provenance_json()`. Keep the editor thread free while the job runs.

### C++

Add `ComfyCore` to your module dependencies. Use `UComfySubsystem::Get()->RunWorkflowChecked` to make the spending decision explicit. Check `Job->IsFinished()` for an immediate failure before subscribing to `Job->OnFinishedNative`. Use `Job->GetOutput` to look up a named result and `Job->Outputs` for the full batch. Asset creation through `UComfyEditorLibrary` requires `ComfyEditor` in an editor target.

## Unreal MCP

With Epic's Unreal MCP connected to your editor, use `list_toolsets` and `describe_toolsets` to inspect `ComfyAgent.ComfyToolset`. Use `call_tool` with the argument names returned by your editor.

| Step | Tools |
| --- | --- |
| Check the active service | `ListBackends`, `CheckBackend`, `SetActiveBackend` |
| Find the workflow and its inputs | `ListWorkflows`, `DescribeWorkflow`, `ImportWorkflow` |
| Start a run and follow it | `RunWorkflow`, `WaitForJob`, `GetJob`, `ListJobs`, `CancelJob` |
| Create project assets | `ImportJobOutputs`, `CreateMaterialFromJob`, `GenerateMaterial` |
| Use Router | `ListRouterModels`, `DescribeRouterModel`, `RunRouterModel` |
| Show the editor panel | `OpenStudio` |

For **Image to Material**, check `Desktop` and describe `image_tatami_i2mat`. Pass the absolute path of an image accessible to the editor as `inputs.image`. For a project texture, export it to a PNG first. Call `RunWorkflow` with `backend` set to `Desktop` and `bAllowCreditSpend` set to `false`. Use the returned job ID with `WaitForJob` or `GetJob`. A wait timeout leaves the job running.

After success, call `CreateMaterialFromJob` with `bAssignToSelection` set to `false` to create the instance without changing any actors. Use `ImportJobOutputs` instead if you only want the textures. The default agent settings require confirmation before paid runs.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Desktop reports **Not connected** | Start the local installation in Comfy Desktop and click **Retry**. For a specific server, set the profile's **Base URL** and disable **Find Local Comfy**. |
| A model is missing | Expand **Models**, confirm the filename and place it in the indicated subfolder of the active installation's model directory. Click **Check** to refresh. |
| Tatami slows down during a local run | Check GPU and system memory while Unreal is open. Try a 512 × 512 copy of your source texture first. After canceling, wait for Desktop to release the job before submitting another. |
| Cloud uses a different workspace | Check whether the profile uses an API key or a Project ID. The workspace picker controls only the embedded session. |
| A template opens but cannot run | Check the backend's node catalog and model list. Cloud and local installations can offer different nodes and models. |
| A workflow or its Blueprint entry is missing | Enable **Show Plugin Content** and inspect `/ComfyUnreal/Workflows`. For custom workflows, verify that you imported the API graph. |
| Runtime audio fails to load | The runtime loader expects 16-bit PCM WAV. The audio starters produce FLAC files for editor import. |

See the [Studio guide](docs/user/get-started.mdx) for more on using results, saving graphs and troubleshooting connections.

## Build from source

Use a Windows C++ toolchain configured for UE 5.9. With the editor closed, put the source under `YourProject/Plugins/ComfyUnreal`, enable the `ComfyUnreal` plugin in the project, regenerate project files and build the project's **Development Editor** target for **Win64**. Restart the editor after replacing native binaries.

For a separate Win64 package, run the following in PowerShell from the repository root. Set `UE_ROOT` to your UE 5.9 installation directory. This command gives the package its own folder under `%TEMP%`.

```powershell
$plugin = (Resolve-Path .\ComfyUnreal.uplugin).Path
$out = Join-Path $env:TEMP ("ComfyUnreal-" + [guid]::NewGuid())
& "$env:UE_ROOT\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin "-Plugin=$plugin" "-Package=$out" -TargetPlatforms=Win64
```

Keep `Content` and `Resources` with the binaries. Canvas needs `Content/Python` and `Resources/UnrealCanvas`. The Tatami cards use `Resources/Templates`, `Resources/Workflows` and `Resources/Icons/Tatami`.

### Source layout

| Module | Responsibility |
| --- | --- |
| [ComfyCore](Source/ComfyCore) | Runtime workflows, input binding, backend clients, job history, output provenance and loaders |
| [ComfyBlueprint](Source/ComfyBlueprint) | The **Run Comfy Workflow** node and typed pins, compiled into runtime input bindings |
| [ComfyEditor](Source/ComfyEditor) | Comfy Studio, Details forms, workflow assets, texture imports and material graphs |
| [ComfyAgent](Source/ComfyAgent) | Editor tools exposed to Unreal MCP via ToolsetRegistry |

The [Unreal Canvas extension](Resources/UnrealCanvas/comfy-unreal) calls the [Python adapter](Content/Python/comfy_unreal_canvas.py) in the selected editor. Both the adapter and the native tools use the same Comfy subsystem.

## Developer checks

Run these checks from the source checkout with Python 3.10 or newer and Node.js 22.15 or newer.

```powershell
python -B tools/build_starter_workflows.py --check
python -B tools/build_tatami_workflows.py --check
node --test tools/test_canvas_adapter.mjs tools/test_page_bridge.mjs tools/test_template_bridge.mjs
```

Use `Automation RunTests Comfy.` in the console of a disposable editor project. Check the individual results in the Output Log. See the [backend loopback tests](docs/INTEGRATIONS.md#reproduce-the-checks), [SDK conformance coverage](Tests/Conformance/coverage.json) and [Canvas checks](docs/UNREAL_CANVAS.md#developer-checks).

The UE 5.9 Win64 checks cover workflow binding, backend handling, Studio navigation and five-map import. Both Tatami prompts passed validation against ComfyUI 0.49.2. A live Image to Material run through Unreal MCP and Comfy Desktop generated all five maps from a 512 × 512 texture. We verified the map bindings and previewed the material on a sphere in Unreal. The importer tests use known pixel values to check map assignments and 16-bit height precision. These checks do not establish inference speed, GPU requirements or model availability on hosted profiles.

When reporting a problem, include the editor and ComfyUI versions, backend kind, workflow, steps and relevant error text. Remove API keys, cookies, private paths and prompts from logs before sharing.

## License and acknowledgements

The repository currently has no root license file. The [SDK fixtures and derived code](Tests/Conformance/LICENSE) and [Tatami templates and previews](Resources/Templates/README.md) retain their respective MIT notices. The separate ComfyUI extension is GPL-3.0.

Thanks to [ComfyUI](https://github.com/Comfy-Org/ComfyUI) and the [ComfyUI frontend](https://github.com/Comfy-Org/ComfyUI_frontend) for the graph editor and design resources. The Comfy logo is Comfy Org's mark. NVIDIA RTX Remix's ComfyUI integration informed the workflow tagging design.
