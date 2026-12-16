# Backend and workflow compatibility

This Win64 editor build follows the [integrations MVP at 11a131b](https://github.com/Comfy-Org/comfy-python-sdk/tree/11a131bdef42339118e71a060b539982600bfbeb) from [SDK PR 256](https://github.com/Comfy-Org/comfy-python-sdk/pull/256). The implementation lives in ComfyCore. No Python SDK installation is required. The optional [Canvas adapter](UNREAL_CANVAS.md) uses the editor's Python reflection API.

## Choose a profile

Set profiles in **Project Settings → Plugins → Comfy**. Keep secrets outside the project. A profile names an environment variable, so changing machines does not require editing a workflow.

| Profile | Credentials and routing |
| --- | --- |
| Desktop, native ComfyUI | Automatic discovery checks local addresses. A normal local job receives no shared account key. For a trusted server that runs Partner Nodes, pin the URL, enable **Send Partner Node Key** and specify a dedicated environment variable containing the partner key. This disables discovery for that profile. |
| Local API v2 | Start the proxy separately. Set the base URL and use a dedicated key variable if required. |
| Cloud | The official endpoint accepts the shared Comfy key. An unscoped profile can also use the signed-in Studio page. |
| Deployment | Official HTTPS deployments under `.run.comfy.app` accept the shared key. |
| Router | Use the official `https://api.comfy.org` endpoint and a key. Router executes a model request directly. |
| Custom origin | Set a dedicated environment variable for that service. Global `COMFY_API_KEY`, `COMFY_CLOUD_API_KEY`, session and editor keys are excluded. |

For Cloud and deployment profiles, **Project ID** sends `X-Comfy-Project-ID` on v2 asset uploads and job creation. Leave it empty for the default project. An explicit ID must use 1–128 printable ASCII characters without spaces. Use an API key for scoped jobs. The browser session cannot ensure project routing.

**Allow Credit Spend** defaults to enabled on existing profiles for compatibility. Disable it on any profile that must never launch a paid run. The Canvas card starts with spending disabled. Use `RunWorkflowChecked` for an explicit per-run decision. A false value at either level blocks remote submissions. Local runs with spending disabled require a fresh node catalog at the selected address, all requested classes present and no Partner Nodes. Failure to verify stops the job before upload. The ordinary `RunWorkflow` API follows the profile setting. Review custom nodes and the server you use, since the catalog is supplied by that server.

### Accounts and workspaces

In Comfy Studio, **Log in** opens the Cloud sign-in page. Choose **Back to Studio** and select **Comfy Cloud**. A valid configured API key takes precedence over the embedded session. Changing workspaces or logging out leaves that key in place. Check the key and **Project ID** if a run appears under an unexpected account. Keep Studio open while browser-backed jobs run.

### Tatami on standard Cloud

Both bundled Tatami workflows ran at 2048 × 2048 on the standard Cloud service. Its catalog can omit the five Tatami LoRA files for base color, normal, height, roughness and ambient occlusion. For these exact filenames on `LoraLoaderModelOnly.lora_name` at `https://cloud.comfy.org`, Unreal lets the service check availability on submission. Local and custom profiles retain their model checks. [Test both workflows with Unreal MCP](DEVELOPMENT.md#test-both-tatami-workflows-on-standard-cloud).

## Bind and run

1. Import a [portable workflow](MANIFEST.md). The Unreal importer migrates existing host tags. For strict SDK interpretation in C++, call `LoadDocument(Json, true, false, Error)`. Use `GetInterfaceManifestJson()` to export the interface.
2. Resolve a preset with `GetPresetValues`, apply overrides by input name and validate typed JSON with `BindInputsJson` when reading external data. Explicitly supply local files. File defaults and imported presets cannot authorize a local upload. Linked widgets stay linked and an omitted linked seed is preserved.
3. Submit through the subsystem. Each job uses a workflow snapshot. Read `GetOutput(Name, File)` for the first named result and `Outputs` for the full batch. Comfy retains roles, import rules and local filenames. Inline text is saved as UTF-8.
4. Use `GetProvenanceJson()` on a workflow job to inspect the graph SHA-256 and run metadata. The digest covers the bound graph sent to the backend. Job history under `Saved/Comfy/Jobs` and imported asset metadata can contain prompts, paths and identifiers. Review these before sharing.

For Router, fetch a schema with `GetRouterModelSchema`. `DescribeRouterModel`, `ValidateRouterInputs` and `BuildRouterRequest` expose the model interface and request construction offline. `RunRouterModelFromSchema` requires an explicit credit decision. The raw `RunRouterModel` call remains available and obeys the profile setting. Provider-specific result parsing handles named files and text. The experimental Python Partner Node mapping is outside this build.

## Failure handling

An explicit API v2 rate-limit response can be retried with the same idempotency key. When submission may have succeeded despite a transport or server error, check the service using the saved request information before trying again. A new run creates a new key. Canceling a submitted job cannot guarantee a refund.

Authenticated status and cancellation links must stay on the backend origin. A signed off-origin storage URL receives no Comfy headers. The plugin removes directory components from output filenames, protects job metadata filenames and disambiguates duplicates.

## Reproduce the checks

Use a disposable UE 5.9 project with this plugin installed. Run `Automation RunTests Comfy.` in the editor console. Confirm the individual test results in the log. The [v2 reference cases](../Tests/Conformance/index.json) and [feature coverage](../Tests/Conformance/coverage.json) live with the plugin. Keep the upstream cases unchanged when updating them.

Run the following from the plugin directory with the editor executable and disposable project paths in `$editor` and `$project`.

```powershell
python -B tools/build_starter_workflows.py --check
python -B tools/build_tatami_workflows.py --check
node --test tools/test_canvas_adapter.mjs tools/test_page_bridge.mjs tools/test_template_bridge.mjs
python -B tools/test_comfy_backends.py $editor $project
```

The last command starts two loopback HTTP servers and an Unreal automation process with dummy keys. It checks native, v2 and Router traffic, including actual numeric tokens, project and credential handling, ambiguous submission, polling and downloads. See the [Canvas checks](UNREAL_CANVAS.md#developer-checks) for the separate editor reflection test.
