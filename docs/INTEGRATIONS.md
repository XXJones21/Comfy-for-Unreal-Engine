# Backend and workflow compatibility

Comfy for Unreal 0.3 targets UE 5.9 on Windows and [Apple Silicon Macs](MACOS.md). ComfyCore follows the [integrations MVP at 11a131b](https://github.com/Comfy-Org/comfy-python-sdk/tree/11a131bdef42339118e71a060b539982600bfbeb) from [SDK PR 256](https://github.com/Comfy-Org/comfy-python-sdk/pull/256). No Python SDK installation is required. The optional [Canvas adapter](UNREAL_CANVAS.md) uses the editor's Python reflection API.

## Choose a profile

Set profiles in **Project Settings → Plugins → Comfy**. The default profiles are **Desktop**, **Comfy Cloud** and **Comfy Router**. Add a profile for a named server or deployment. Give it a unique name, choose its kind, and enter a base URL without credentials, query parameters or a fragment. Profiles are shared with the project. Enter only a variable name in **API Key Environment Variable Name**. Use the [private API Key field](#accounts-and-workspaces) for a personal key.

| Profile | Credentials and routing |
| --- | --- |
| Local · Native | Desktop starts at `http://127.0.0.1:8188`. **Find Local Comfy** can discover other local ports. Turn it off to pin a specific server. Ordinary runs send no shared key. For Partner Nodes on a trusted server, enable **Send Partner Node Key** and name a dedicated key variable. This disables discovery for that profile. |
| Local · API v2 | Start the proxy separately. Set the base URL and use a dedicated key variable if required. |
| Cloud | `https://cloud.comfy.org` accepts the shared Comfy key. An unscoped profile can also use the signed-in Studio page. |
| Deployment | Enter the serverless instance's base URL. The plugin appends the API v2 routes. Official HTTPS deployments under `.run.comfy.app` accept the shared key. |
| Router | Use `https://api.comfy.org` and a key for [single-model requests](#call-a-router-model), including [both Tatami models](TATAMI_WORKFLOWS.md#tatami-on-comfy-router). |
| Custom origin | Set a dedicated environment variable for that service. Global `COMFY_API_KEY`, `COMFY_CLOUD_API_KEY`, session and editor keys are excluded. |

For Cloud and deployment profiles, **Project ID** sends `X-Comfy-Project-ID` on v2 asset uploads and job creation. Leave it empty for the default project. An explicit ID must use 1–128 printable ASCII characters without spaces. Use an API key for scoped jobs. The browser session cannot ensure project routing.

**Allow Credit Spend** defaults to enabled on profiles. Disable it to block paid submissions through that profile. The [Canvas card](UNREAL_CANVAS.md) starts with spending disabled. Use `RunWorkflowChecked` for an explicit per-run decision. If either switch is off, the plugin blocks Cloud and deployment jobs. A local run then requires a fresh catalog from the selected server, all requested classes present and no Partner Nodes. Failure to verify stops the job before upload. The ordinary `RunWorkflow` API follows the profile setting. Review custom nodes and the server you use, since the server supplies the catalog.

### Accounts and workspaces

**Cloud sign-in** works with the default Cloud profile. In Comfy Studio, choose **Log in**, complete sign-in ([Mac instructions](MACOS.md#sign-in-on-mac)), then choose **Back to Studio** and select **Comfy Cloud**. Keep Studio open while browser-backed jobs run.

You may need to sign in once after upgrading from 0.2. Studio uses Unreal's persistent browser profile for the official Cloud account on Windows and a dedicated project profile on Mac. Local graphs have a separate temporary context. Other embedded pages using the same Windows browser profile can share the Cloud login on the same origin. Check the active workspace before submitting. Clearing the browser cache or an expired session can require a fresh login.

**API keys** work independently of Cloud sign-in. Router requires one. Open **Plugins → Comfy** in either **Editor Preferences** or **Project Settings**. Both panels show the same masked **API Key** field. Click **Save** or press Enter. The field clears and the status confirms storage. Enter a replacement to update it or choose **Remove** to delete the saved key.

The editor stores the key in Windows Credential Manager or macOS Keychain for your OS account and the current `.uproject` path. Moving or renaming the project changes that path. On upgrade, the editor tries to migrate a previous key from your generated `EditorPerProjectUserSettings.ini`. If a warning says the old value remains, check file and credential store access, then save the intended key again or remove it.

For default shared profiles, Unreal checks `COMFY_API_KEY`, `COMFY_CLOUD_API_KEY`, the key set by `SetSessionApiKey`, then the saved key. Naming a dedicated variable stops fallback to shared keys. A valid key takes precedence over the embedded session. Changing workspaces or logging out leaves that key in place. If a run appears in an unexpected workspace, check the process environment and **Project ID**.

### Tatami on standard Cloud

Both [bundled Tatami workflows](TATAMI_WORKFLOWS.md) ran at 2048 × 2048 on standard Cloud. Its catalog can omit the five Tatami LoRA files for base color, normal, height, roughness and ambient occlusion. For these exact filenames on `LoraLoaderModelOnly.lora_name` at `https://cloud.comfy.org`, Unreal lets the service check availability on submission. Local and custom profiles retain their model checks. [Test both workflows with Unreal MCP](DEVELOPMENT.md#test-both-tatami-workflows-on-standard-cloud).

## Bind and run

1. Import a [portable workflow](MANIFEST.md). The Unreal importer migrates existing host tags. For strict SDK interpretation in C++, call `LoadDocument(Json, true, false, Error)`. Use `GetInterfaceManifestJson()` to export the interface.
2. Resolve a preset with `GetPresetValues`, apply overrides by input name and validate typed JSON with `BindInputsJson` when reading external data. Explicitly supply local files. File defaults and imported presets cannot authorize a local upload. Linked widgets stay linked and an omitted linked seed is preserved.
3. Submit through the subsystem. Each job uses a workflow snapshot. Read `GetOutput(Name, File)` for the first named result and `Outputs` for the full batch. Comfy retains roles, import rules and local filenames. Inline text is saved as UTF-8.
4. Use `GetProvenanceJson()` on a workflow job to inspect the graph SHA-256 and run metadata. The digest covers the bound graph sent to the backend. Job history under `Saved/Comfy/Jobs` and imported asset metadata can contain prompts, paths and identifiers. Review these before sharing.

## Call a Router model

Router accepts one model ID and a provider-specific JSON object. For **Tatami**, select **Comfy Router** in Studio's Texture Generator or call `RunTatamiRouter` on the Comfy subsystem. This handles [input validation, image upload and named maps](TATAMI_WORKFLOWS.md#tatami-on-comfy-router). Both the profile and the call must allow credit spend. To submit a ComfyUI graph with `RunWorkflow`, choose Desktop, Cloud or a deployment.

For other models or a custom request body, use the generic Router API.

1. Call `ListRouterModels` and pass the returned `next_cursor` for the next page. Use `GetRouterModelSchema` to fetch the chosen model's OpenAPI document.
2. Use the offline [Router helpers](../Source/ComfyCore/Public/ComfyRouterModel.h). `DescribeRouterModel` turns that schema into a portable interface. `ValidateRouterInputs` checks partial values. `BuildRouterRequest` checks required fields and reads explicitly supplied input files. Pass only trusted absolute paths.
3. To submit from the subsystem, call `RunRouterModelFromSchema` with the schema, typed inputs as JSON, profile name and explicit spending permission. If you already have the native request body, `RunRouterModel` accepts it directly and follows the profile's credit policy. Read the returned job's `Outputs` for named media and text.

With [Unreal MCP](DEVELOPMENT.md#unreal-mcp), `DescribeRouterModel` fetches the OpenAPI document. Pass the native JSON body as `requestJson` to `RunRouterModel`. For Tatami Image to Material this body must already contain a Comfy-signed `image_url`. The MCP tools use the first configured Router profile. For a specific profile, pass its name to the subsystem methods.

## Failure handling

An explicit API v2 rate-limit response can be retried with the same idempotency key. When submission may have succeeded despite a transport or server error, check the service using the saved request information before trying again. A new run creates a new key. Canceling a submitted job cannot guarantee a refund.

Authenticated status and cancellation links must stay on the backend origin. A signed off-origin storage URL receives no Comfy headers. The plugin removes directory components from output filenames, protects job metadata filenames and disambiguates duplicates.

## Reproduce the checks

Use a disposable UE 5.9 project with this plugin installed. Run `Automation RunTests Comfy.` in the editor console. Confirm the individual test results in the log. The [reference cases](../Tests/Conformance/index.json) and [feature coverage](../Tests/Conformance/coverage.json) live with the source checkout.

To run the separate loopback test, close the disposable project. From the plugin source directory, set `UE_ROOT` to the engine installation and substitute your project's path.

**Windows (PowerShell)**

```powershell
$editor = "$env:UE_ROOT\Engine\Binaries\Win64\UnrealEditor-Cmd.exe"
$project = 'C:\UnrealProjects\ComfyProbe\ComfyProbe.uproject'
python -B tools/test_comfy_backends.py $editor $project
```

**macOS (Terminal)**

```sh
editor="$UE_ROOT/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
project="$HOME/UnrealProjects/ComfyProbe/ComfyProbe.uproject"
python3 -B tools/test_comfy_backends.py "$editor" "$project"
```

The harness starts two loopback HTTP servers and an Unreal automation process with dummy keys. It registers `Comfy.Backend.Loopback` and checks native, v2 and Router traffic, including numeric tokens, project and credential handling, ambiguous submission, polling and downloads. The Tatami fixtures simulate a signed input link and shuffled map URLs. **Paid live runs of both Router models are still pending for 0.3.** The 2048 × 2048 results above cover standard Cloud workflows.

See the [developer checks](DEVELOPMENT.md#developer-checks) for workflow and JavaScript tests and [Canvas checks](UNREAL_CANVAS.md#developer-checks) for the editor reflection test.
