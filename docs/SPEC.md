# How Comfy for Unreal runs a workflow

[Build and test](DEVELOPMENT.md) · [Portable interface](MANIFEST.md) · [Backend profiles](INTEGRATIONS.md) · [Tatami walkthrough](TATAMI_WORKFLOWS.md)

The central API is [`UComfySubsystem`](../Source/ComfyCore/Public/ComfySubsystem.h), an Unreal engine subsystem. Comfy Studio, Blueprints, Python, Unreal MCP and the [Unreal Canvas node](UNREAL_CANVAS.md) all use it. Each submission returns a [`UComfyJob`](../Source/ComfyCore/Public/ComfyJob.h) that tracks progress, errors and outputs.

## From a graph to a form

A [`UComfyWorkflow`](../Source/ComfyCore/Public/ComfyWorkflow.h) pairs a ComfyUI API graph with a description of the inputs and outputs to expose. The graph describes the computation. The `comfy_interface` manifest names the fields, gives them types and maps them to graph nodes. It can also supply defaults, presets and Unreal import hints.

For example, the [Text to Material bundle](../Resources/Workflows/image_tatami_t2mat.json) exposes a surface prompt and a seed. The [original editor graph](../Resources/Templates/image_tatami_t2mat.json) retains the layout for **Open in Graph**. Studio’s **Texture Generator** can also [build a graph](../Source/ComfyEditor/Private/ComfyTextureRecipe.cpp) from the selected source, model, resolution and maps.

| Entry point | How it uses the interface |
| --- | --- |
| Comfy Studio | Builds the Run form and labels the results. **Send to Unreal** in Graph saves a reusable workflow. |
| [Blueprints](DEVELOPMENT.md#blueprints) | The [workflow node](../Source/ComfyBlueprint/Private/K2Node_RunComfyWorkflow.cpp) exposes typed pins and compiles them into runtime input bindings. |
| [Unreal MCP](DEVELOPMENT.md#unreal-mcp) | The [editor toolset](../Source/ComfyAgent/Public/ComfyToolset.h) describes the workflow and accepts named inputs. |
| Unreal Canvas | The [Python adapter](../Content/Python/comfy_unreal_canvas.py) supplies pins and rejects outdated graph revisions. |

## From a form to a job

1. **Resolve the request.** The subsystem snapshots the workflow, selects a backend profile, resolves model choices and fixes the seed for this run. `RunWorkflowChecked` adds a per-call spending decision to the profile’s policy.
2. **Bind inputs.** Explicit local file inputs are uploaded and replaced with backend references. Binding applies typed overrides while preserving linked widgets. Unreal records the SHA-256 digest of the resulting graph.
3. **Submit and monitor.** Native ComfyUI uses `/prompt`, WebSocket updates, `/history` and `/view`. API v2 profiles use `/api/v2/assets` and `/api/v2/jobs`, an idempotency key and polling. See [backend behavior](INTEGRATIONS.md) for Cloud sign-in, project routing and retries.
4. **Collect results.** Use `GetOutput` for the first match by name or node ID and `Outputs` for a batch. The local `JobId` identifies the run in Unreal. `RemoteId` identifies it on the backend.

Validation can finish a job immediately. When calling the subsystem directly, check `IsFinished()` before binding `OnProgress`, `OnCompleted` and `OnFailed`. Cancellation also takes the failure path.

[Router](INTEGRATIONS.md#call-a-router-model) uses the same job type for a single model call. Its input is a provider request body. The [schema helpers](../Source/ComfyCore/Public/ComfyRouterModel.h) can build that body from typed values and an OpenAPI document.

## From a job to Unreal assets

The [runtime library](../Source/ComfyCore/Public/ComfyRuntimeLibrary.h) loads transient textures and sounds. The [editor library](../Source/ComfyEditor/Public/ComfyEditorLibrary.h) creates Content Browser assets. For Tatami, `CreateMaterialFromJob` expects the complete five-map set. Studio’s Texture Generator can import a subset when you turn off individual maps.

The project stores downloads and `job.json` under `Saved/Comfy/Jobs/<JobId>/`. Studio reloads history from disk. Workflow provenance includes the bound graph digest, resolved inputs and backend details. Review job folders and asset metadata for private paths and prompts before sharing.
