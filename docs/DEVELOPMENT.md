# Comfy for Unreal developer guide

[Quick start](../README.md) · [Architecture](SPEC.md) · [Build](#build-from-source) · [Starters](#starter-workflows) · [Blueprints](#blueprints) · [Python](#python) · [C++](#c-api) · [Unreal MCP](#unreal-mcp) · [Tests](#developer-checks)

## Build from source

A Git checkout or GitHub source ZIP contains the plugin source. On Apple Silicon, follow the [Mac build and test guide](MACOS.md). On Windows, use the C++ toolchain for Unreal Engine 5.9.

1. Close the editor. Put the source in `YourProject/Plugins/ComfyUnreal` so that `ComfyUnreal.uplugin` sits directly inside that folder.
2. Enable `ComfyUnreal` in the project and regenerate the project files.
3. Build the project's **Development Editor** target for **Win64**. Reopen the project and click **Comfy** in the level editor toolbar.

The plugin enables Epic's ToolsetRegistry and Python Editor Script Plugin. [Unreal Canvas](UNREAL_CANVAS.md) is optional.

### Package the plugin

For a separate Win64 package, run the following in PowerShell from the repository root. Set `UE_ROOT` to your UE 5.9 installation directory. The command writes the package to a new folder under `%TEMP%`. Copy its contents into the destination project’s `Plugins/ComfyUnreal` folder while the editor is closed.

```powershell
$plugin = (Resolve-Path .\ComfyUnreal.uplugin).Path
$out = Join-Path $env:TEMP ("ComfyUnreal-" + [guid]::NewGuid())
& "$env:UE_ROOT\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin "-Plugin=$plugin" "-Package=$out" -TargetPlatforms=Win64
```

Keep `Content` and `Resources` with the binaries. Canvas needs `Content/Python` and `Resources/UnrealCanvas`. Texture Generator needs `Resources/TextureGenerator`. The Tatami cards use `Resources/Templates`, `Resources/Workflows` and `Resources/Icons/Tatami`. Graph view uses the scripts in `Resources/Bridge`.

### Source layout

| Module | Responsibility |
| --- | --- |
| [ComfyCore](../Source/ComfyCore) | Runtime workflows, input binding, backend clients, job history, output provenance and loaders |
| [ComfyBlueprint](../Source/ComfyBlueprint) | The **Run Comfy Workflow** node and typed pins, compiled into runtime input bindings |
| [ComfyEditor](../Source/ComfyEditor) | Comfy Studio, Details forms, workflow assets, texture imports and material graphs |
| [ComfyAgent](../Source/ComfyAgent) | Editor tools exposed to Unreal MCP via ToolsetRegistry |

The [Unreal Canvas extension](../Resources/UnrealCanvas/comfy-unreal) calls the [Python adapter](../Content/Python/comfy_unreal_canvas.py) in the selected editor. Both the adapter and the native tools use the same Comfy subsystem.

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

For the material workflows, see [Tatami inputs, maps and import behavior](TATAMI_WORKFLOWS.md). The bundled assets expose a fixed graph. Texture Generator in Studio builds a graph from the selected model, resolution and maps each time you run it.

## Run a workflow from code

### Blueprints

In an Editor Utility Blueprint, add **Run Text to Material** or place **Run Comfy Workflow** and select `image_tatami_t2mat`. Choosing a workflow exposes its typed input pins. If the asset's interface changes, right-click the node and choose **Refresh Node**.

![A Generate Cobblestone event runs Text to Material and passes On Completed and Job to Create Material from Job](screenshots/blueprint-tatami.png)

This wiring example was assembled for illustration and was not executed.

1. Connect a custom event to the run node. Supply **Self** if **World Context Object** is visible. Enter the surface description and choose a workflow backend. **Active backend** follows Studio, including a selected deployment. The run node follows the profile's credit policy.
2. Connect **On Completed** to **Create Material from Job** and wire **Job** into its matching input. Use a Content Browser path such as `/Game/Comfy/Materials`. Leave **Assign to Selection** off to avoid replacing materials on selected actors.
3. Use **On Progress** to update the UI. Handle **On Failed** for both errors and cancellation. Read **Error Message** when a job is available.

Tatami uses the generated maps directly. Of the split material options shown above, only **Tiling** and **Assign to Selection** apply to Tatami. For a transient image at runtime, use **Load Texture From Job** after completion with an output name such as `basecolor` for Tatami or `albedo` for Seamless Texture. Creating Content Browser assets requires the editor.

To reuse a form, create a **Comfy Inputs** variable, select its workflow in **Default Value**, then connect it to **Inputs** and leave the node's **Workflow** pin empty. **Instance Editable** lets designers change values per actor. Chain **Set Text**, **Set Seed** or **Set Texture** to override individual fields. Set an exposed seed to `-1` for a fresh value on each run. See the [texture pad tutorial](user/tutorial-texture-pad.mdx).

For a single model call, use **Run Comfy Router Model** with a model ID and its native JSON request body. Choose **Comfy Router** on that node. [Router schema tools](INTEGRATIONS.md#call-a-router-model) can validate and build the body before you spend credits.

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

The call returns immediately. On a later tick, check `job.is_finished()` before reading `job.succeeded()`, or open **Recents**. A failed job exposes `job.error_message`. A successful job exposes `job.outputs` and `job.get_provenance_json()`. Keep the editor thread free while the job runs.

### C++ API

Add `ComfyCore` to your module dependencies. Use `UComfySubsystem::Get()->RunWorkflowChecked` to make the spending decision explicit. Check `Job->IsFinished()` for an immediate failure before subscribing to `Job->OnFinishedNative`. Use `Job->GetOutput` to look up a named result and `Job->Outputs` for the full batch. Asset creation through `UComfyEditorLibrary` requires `ComfyEditor` in an editor target.

## Unreal MCP

With Epic's Unreal MCP connected to your editor, use `list_toolsets` and `describe_toolsets` to inspect `ComfyAgent.ComfyToolset`. Use `call_tool` with the argument names returned by your editor.

| Step | Tools |
| --- | --- |
| Check the active service | `ListBackends`, `CheckBackend`, `SetActiveBackend` |
| Find the workflow and its inputs | `ListWorkflows`, `DescribeWorkflow`, `ImportWorkflow` |
| Start a run and follow it | `RunWorkflow`, `WaitForJob`, `GetJob`, `ListJobs`, `DetachJob`, `ResumeJob`, `CancelJob` |
| Create project assets | `ImportJobOutputs`, `CreateMaterialFromJob`, `GenerateMaterial` |
| Use Router | `ListRouterModels`, `DescribeRouterModel`, `EstimateRouterModel`, `RunRouterModel`, `GetCreditReport` |
| Show the editor panel | `OpenStudio` |

Use a unique backend name for each payer. If two names differ only in capitalization, rename one in Project Settings. For paid Router requests, pass the same explicit backend name to the estimate and generation calls. Review the quote and credential source before authorizing a run. A project key can bill a different workspace from the one open in the browser.

Use `DetachJob` to stop tracking an acknowledged remote request. `ResumeJob` looks up that request and collects missing files. If submission ended without a remote ID, check the provider before trying again. Repeating the generation call can incur another charge.

For **Image to Material**, check `Desktop` and describe `image_tatami_i2mat`. The description reports missing nodes for the **active** backend. Pass the absolute path of an image accessible to the editor as `inputs.image`. For a project texture, export it to a PNG first. Call `RunWorkflow` with `backend` set to `Desktop` and `bAllowCreditSpend` set to `false`. Use the returned `job_id` with `WaitForJob` or `GetJob`. A wait timeout leaves the job running.

After success, call `CreateMaterialFromJob` with `bAssignToSelection` set to `false` to create the instance without changing any actors. Use `ImportJobOutputs` if you only want the textures. Keep **Agents Must Confirm Credit Spend** enabled for the per-call check. Disabling it lets agent runs use the profile's spending policy even when the caller passes `false`.

### Test both Tatami workflows on standard Cloud

1. Use `CheckBackend` with `Comfy Cloud`. Verify the profile points to `https://cloud.comfy.org`. Confirm the workspace and get approval for both paid runs.
2. Describe `image_tatami_t2mat`. Call `RunWorkflow` with a surface description in `inputs.prompt`, an optional fixed `inputs.seed`, `backend` set to `Comfy Cloud` and `bAllowCreditSpend` set to `true`. The bundled MiniMax H3 graph generates a 2048 × 2048 image.
3. Wait for success. Find the output named `texture` and use its local `file` path as `inputs.image` for `image_tatami_i2mat`. The `basecolor` output is already a processed map. Use the same backend and spending settings for the second run.
4. Check that both jobs returned `basecolor`, `normal`, `roughness`, `ao` and `height`. Use separate destinations if you import both sets. The SDK-compatible job record and original downloads live under `Saved/Comfy/Jobs`.

## Developer checks

Run these checks from the source checkout with Python 3.10 or newer and Node.js 22.15 or newer.

```powershell
python -B tools/build_starter_workflows.py --check
python -B tools/build_tatami_workflows.py --check
node --test tools/test_canvas_adapter.mjs tools/test_page_bridge.mjs tools/test_template_bridge.mjs tools/test_mac_login.mjs
```

In a disposable editor project, enter `Automation RunTests Comfy.` in the console and check the individual results in the Output Log. Run `Automation RunTests Comfy.Editor.Tatami.Import` in a rendering editor to include texture resource checks. `-NullRHI` skips those assertions.

The [backend loopback test](INTEGRATIONS.md#reproduce-the-checks) registers only when its Python harness supplies a port. Run the [Canvas reflection check](UNREAL_CANVAS.md#developer-checks) separately. See [SDK conformance coverage](../Tests/Conformance/coverage.json) for the portable workflow and Router fixtures.

### Replay a local generation archive

The optional `Comfy.Editor.Archive.Lethariel` regression uses the original 90-job test collection. Leave it off on machines without that private collection. To enable it in the disposable editor, add `-ComfyArchiveManifest="<path-to-sources.json>"` and `-ComfyArchiveJobs="<path-to-Saved/Comfy/Jobs>"` to the editor command line. Run `Automation RunTests Comfy.Editor.Archive`. Keep the collection outside the checkout.

The test reads job records and Router responses, checks GLB and PNG headers, runs output selection and checks generated asset names. It makes no requests, imports no assets and writes no history. The regular suite uses synthetic files for actual import, replacement and browser checks.

### What we verified on UE 5.9 Win64

The 0.3 restart check uses the same disposable project and two separate, rendering-enabled editor processes. Start with a fresh 32-digit hexadecimal ID for the dummy vault entry. Clear the Comfy key variables only in the test process. Use this PowerShell block with `$editor` and `$project` set to the full paths of the editor executable and scratch project.

```powershell
$probe = [guid]::NewGuid().ToString("N")
foreach ($phase in "Write", "Read") {
    $log = Join-Path (Split-Path $project) "restart-$phase.log"
    & $editor $project -unattended -RenderOffscreen -NoSound -NoLiveCoding -nop4 `
        "-ComfyBrowserProbe=$phase" "-ComfyVaultProbe=$probe" `
        "-ExecCmds=Automation RunTests Comfy.Editor.BrowserProfile+Comfy.Settings.VaultRestart" `
        "-TestExit=Automation Test Queue Empty" "-abslog=$log" | Out-Null
    foreach ($name in "Comfy.Editor.BrowserProfile", "Comfy.Settings.VaultRestart") {
        if (-not (Select-String -Path $log -SimpleMatch "Path={$name.$phase}" | Select-String -SimpleMatch "Result={Success}")) {
            throw "Check $name in $log"
        }
    }
}
```

Check the named results even when Unreal exits with code zero. These tests use synthetic browser data and a unique vault entry. Real Cloud sign-in, workspace recovery and logout need a separate interactive check.

### Prior workflow checks

- Both bundled Tatami graphs passed validation against ComfyUI 0.49.2. The editor tests cover workflow binding, backend handling, generator controls, saved inputs, and full and partial material imports.
- Through Unreal MCP, Image to Material produced all five maps from a 512 × 512 source on Comfy Desktop. On standard Comfy Cloud we ran both workflows at 2048 × 2048, using the Text run's source PNG as the Image input. We checked all eleven files, including both 16-bit height maps, and verified both material instances in Unreal.
- These checks cover the bundled defaults. Availability and performance vary by model and backend.

When reporting a problem, include the editor and ComfyUI versions, backend type, workflow, steps and relevant error text. Remove API keys, cookies, private paths and prompts from logs before sharing.

## License and acknowledgements

The repository currently has no root license file. The [SDK fixtures and derived code](../Tests/Conformance/LICENSE) and [Tatami templates and previews](../Resources/Templates/README.md) retain their respective MIT notices. The separate ComfyUI extension is GPL-3.0.

Thanks to [ComfyUI](https://github.com/Comfy-Org/ComfyUI) and the [ComfyUI frontend](https://github.com/Comfy-Org/ComfyUI_frontend) for the graph editor and design resources. The Comfy logo is Comfy Org's mark. NVIDIA RTX Remix's ComfyUI integration informed the workflow tagging design.
