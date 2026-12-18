# Run Comfy workflows in Unreal Canvas

**Run Comfy Workflow** adds the running editor’s workflow library, [backend profiles](INTEGRATIONS.md#choose-a-profile) and job history to **Unreal Canvas** in UE 5.9. Look for the node under **Generate** in the Canvas web view. The native Slate graph editor cannot load this JavaScript extension.

Canvas’s built-in **ComfyUI (local)** provider has its own server setting. This extension uses the profiles you configure in Unreal. **Graph** in Comfy Studio opens a separate ComfyUI editor for authoring workflows.

## Connect once

1. Install Comfy for Unreal with both `Content/Python` and `Resources/UnrealCanvas` intact. Enable **Comfy for Unreal** and **Unreal Canvas** in the project and restart the editor. Some UE installations omit the experimental Canvas plugin. The rest of Comfy for Unreal still works in those installations.
2. Open Unreal Canvas and choose **Settings → Extensions**. Under **Plugins**, locate **Comfy for Unreal** and select **Allow** after reviewing it. Canvas may ask again when the extension changes.
3. Check that Canvas is connected to the same editor and has access to Python. Canvas supports the Editor Toolset Python route or the Canvas Bridge Blueprint execution route. Both require Unreal’s **Python Editor Script Plugin**. Use a trusted editor and trusted canvases.
4. Choose a backend in **Comfy Studio**. Use a local Desktop profile for the first test. Sign in to Cloud in Studio or configure the backend’s API key in Unreal if needed.

The editor supplies the extension folder to Canvas through the process-local `MERLIN_PLUGINS_ROOTS` list. It preserves existing entries and leaves the Canvas permission prompt in place. A separately launched Canvas server can use `--plugins-root "<plugin folder>/Resources/UnrealCanvas"` instead. Its root must contain the `comfy-unreal` directory. If the plugin appears but the node is missing, verify that `comfy-unreal/dist/index.js` is present and reload the plugin.

## Run a graph

1. Open a **Graph** inside Canvas. Right-click an empty area and search for **Run Comfy Workflow**.
2. Select **Refresh workflows and pins** in the node’s controls. Choose a workflow, for example **Seamless Texture**. The controls and pins now reflect the workflow’s exposed interface.
3. Choose **Active** to follow the Comfy Studio selection, or pin a named Desktop, Cloud or deployment profile. If Studio is set to Router, choose a named workflow profile here. Router handles single-model calls.
4. Wire values from upstream nodes or enter overrides in the controls. For **Seamless Texture**, enter a surface description and wire the image output to a viewer or a graph output. Click **Run this node**.
5. Inspect the connected output and the **Comfy job ID** pin. Unreal records the run under `Saved/Comfy/Jobs`. Use Comfy Studio to import the results into the Content Browser.

**Allow credits** starts off. A paid run needs permission from both the node and the backend profile. A local run with spending disabled requires a current node catalog with no paid nodes in the workflow. The node refuses live loops. Stopping a run requests cancellation. A submitted job can still incur charges.

The graph saves this permission. Changing the node’s backend or workflow, or refreshing to a new workflow revision, turns it off again. With **Active**, switching profiles in Studio can change the destination without resetting the checkbox. Pin a profile if the destination matters.

### Example with Tatami

Select **Image to Material** and connect an upstream image file to the image input. Route `basecolor`, `normal`, `roughness`, `ao` and `height` to separate outputs. To turn the maps into a material instance, use the completed job in Studio or pass **Comfy job ID** to `CreateMaterialFromJob` through [Unreal MCP](DEVELOPMENT.md#unreal-mcp). See [the Tatami walkthrough](TATAMI_WORKFLOWS.md) for the map settings.

## Data and troubleshooting

- The node projects Unreal’s portable `comfy_interface` manifest into typed pins. Widgets connected inside Comfy stay internal. Refresh after editing an asset or changing projects. The node refuses a stale workflow revision before submission.
- Connected inputs take precedence. Blank controls use the workflow’s defaults, with seed and model selection handled by Unreal. For a large seed, type its decimal digits in the control. Unsafe JavaScript integers on wires are rejected.
- Feed media through Canvas file pins. A file must be accessible by absolute path to the editor. Canvas and the editor need access to the same paths. File defaults cannot request an upload from disk. Missing upstream values on connected pins fail the run.
- Text comes back as a value. Image, audio, video, mesh and generic files are handed to Canvas by local path. The first item feeds each named pin. Additional batch files stay with the same take. A missing connected output reports the job ID.
- The card stores the workflow path, interface, revision, overrides and backend choice. Its workflow metadata and authored inputs are visible to anyone who receives the graph. Keep secrets in Unreal. The node never asks for an API key.
- **Refresh** failing with an editor connection error means Canvas could not reach the Python route. Check the selected editor and MCP status. A missing `comfy_unreal_canvas` module indicates that the plugin’s Python content is missing or disabled.

## Developer checks

Run `node --test tools/test_canvas_adapter.mjs` with Node 22.15 or newer. This exercises the shipped module with mock Canvas bindings. The original host check used Canvas server 1.1.0 and the type check used plugin API 1.83.0.

For a disposable project with the plugin built and enabled, run the following from the plugin source directory in PowerShell. Set `UE_ROOT` to your UE 5.9 installation directory and update the project path to match the host.

```powershell
$editor = "$env:UE_ROOT\Engine\Binaries\Win64\UnrealEditor-Cmd.exe"
$project = 'C:\UnrealProjects\ComfyProbe\ComfyProbe.uproject'
$script = (Resolve-Path .\tools\test_unreal_canvas.py).Path
& $editor $project -run=pythonscript "-script=$script" -unattended -NullRHI -NoSound -nop4 -stdout
```

Look for `Comfy Canvas smoke test passed` in the editor log. This test reads the actual reflected catalog and starter workflows, checks stale revisions and simulates job progress, cancellation and failure. When a Cloud profile exists, it also verifies that the subsystem refuses a run with spending disabled before submission. This can add a local failure record in the test project.

The module in `Resources/UnrealCanvas/comfy-unreal/dist/index.js` is hand-authored ES module source loaded directly by Canvas. The host supplies React and `@merlin/plugin-api`. To check its types, install the declaration tarball from the Canvas server’s `plugin-sdk` folder, React 19 types and TypeScript in a scratch directory, copy `index.js` there, then run `tsc --target es2022 --lib es2022,dom --module esnext --moduleResolution bundler --skipLibCheck --noEmit --checkJs index.js`. No Epic binaries or declaration bundles are distributed with Comfy for Unreal.
