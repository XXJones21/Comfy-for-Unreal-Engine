# Backend and workflow compatibility

Comfy for Unreal 0.3 targets UE 5.9 on Windows and [Apple Silicon Macs](MACOS.md). ComfyCore follows the [integrations MVP at 11a131b](https://github.com/Comfy-Org/comfy-python-sdk/tree/11a131bdef42339118e71a060b539982600bfbeb) from [SDK PR 256](https://github.com/Comfy-Org/comfy-python-sdk/pull/256). No Python SDK installation is required. The optional [Canvas adapter](UNREAL_CANVAS.md) uses the editor's Python reflection API.

[Connect a profile](#choose-a-profile) · [Quote a Router request](#use-router-with-unreal-mcp) · [Track credit use](#track-credit-use) · [Recover a job](#recover-a-job) · [Choose an output](#handle-multiple-outputs)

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

**Connections** in Studio shows each profile's last result and credential source. **Check** tests that profile without switching the active backend. For a default Cloud profile with no project ID, Studio can fall back to a signed-in page when the key is missing or refused. Watch for a change in the billing source. A key bills its own workspace and the browser balance may belong to another one.

[Streamer Mode](user/get-started.mdx#share-your-screen) hides account details, profile names, history inputs, file paths, diagnostics and embedded web pages in Studio. Live prompts and previews remain visible. Review settings windows, logs, files and agent responses separately before sharing.

### Tatami on standard Cloud

Both [bundled Tatami workflows](TATAMI_WORKFLOWS.md) ran at 2048 × 2048 on standard Cloud. Its catalog can omit the five Tatami LoRA files for base color, normal, height, roughness and ambient occlusion. For these exact filenames on `LoraLoaderModelOnly.lora_name` at `https://cloud.comfy.org`, Unreal lets the service check availability on submission. Local and custom profiles retain their model checks. [Test both workflows with Unreal MCP](DEVELOPMENT.md#test-both-tatami-workflows-on-standard-cloud).

## Bind and run

1. Import a [portable workflow](MANIFEST.md). The Unreal importer migrates existing host tags. For strict SDK interpretation in C++, call `LoadDocument(Json, true, false, Error)`. Use `GetInterfaceManifestJson()` to export the interface.
2. Resolve a preset with `GetPresetValues`, apply overrides by input name and validate typed JSON with `BindInputsJson` when reading external data. Supply local files explicitly. File defaults and imported presets cannot authorize a local upload. Image inputs check the extension and signature of local files. A linked widget keeps its connection and an omitted linked seed is preserved.
3. Submit through the subsystem. Each job uses a workflow snapshot. Read `GetOutput(Name, File)` for the first named result and `Outputs` for the full batch. Comfy retains roles, import rules and local filenames. Inline text is saved as UTF-8.
4. Use `GetProvenanceJson()` on a workflow job to inspect the graph SHA-256 and run metadata. The digest covers the bound graph sent to the backend. Job history under `Saved/Comfy/Jobs` and imported asset metadata can contain prompts, paths and identifiers. Review these before sharing.

Studio validates the form before queuing a workflow batch. Starter forms apply limits such as 1–47 seconds for Sound Effect and 10–240 seconds for Music Track. Reopening a run restores its actual editable seeds. **New variation** changes those seeds without submitting. Each running job retains the import options that were selected when it started.

## Call a Router model

Router accepts one model ID and a provider-specific JSON object. For **Tatami**, select **Comfy Router** in Studio's Texture Generator or call `RunTatamiRouter` on the Comfy subsystem. This handles [input validation, image upload and named maps](TATAMI_WORKFLOWS.md#tatami-on-comfy-router). Both the profile and the call must allow credit spend. To submit a ComfyUI graph with `RunWorkflow`, choose Desktop, Cloud or a deployment.

For other models or a custom request body, use the generic Router API.

1. Call `ListRouterModels` and pass the returned `next_cursor` for the next page. Use `GetRouterModelSchema` to fetch the chosen model's OpenAPI document.
2. Use the offline [Router helpers](../Source/ComfyCore/Public/ComfyRouterModel.h). `DescribeRouterModel` turns that schema into a portable interface. `ValidateRouterInputs` checks partial values. `BuildRouterRequest` checks required fields and reads explicitly supplied input files. Pass only trusted absolute paths.
3. To submit from the subsystem, call `RunRouterModelFromSchema` with the schema, typed inputs as JSON, profile name and explicit spending permission. If you already have the native request body, `RunRouterModel` accepts it directly and follows the profile's credit policy. Read the returned job's `Outputs` for named media and text.

### Use Router with Unreal MCP

Use the [Comfy toolset](../Source/ComfyAgent/Public/ComfyToolset.h) from [Unreal MCP](DEVELOPMENT.md#unreal-mcp). Pass the same named Router profile through discovery, estimate and run. If you omit the name, the plugin uses the active Router or the only configured Router. With multiple Router profiles and another backend active, specify the intended profile.

1. Call `ListBackends` and `CheckBackend`. Check `billing_source` in the list. The credential source identifies how Unreal authenticates. Verify the workspace that owns the key separately.
2. Use `ListRouterModels` to browse and `DescribeRouterModel` to fetch a model's OpenAPI document. Build the native JSON body. For Tatami Image to Material, the body must already contain a Comfy-signed `image_url`. Studio and `RunTatamiRouter` handle uploads from local files.
3. Call `EstimateRouterModel` with `modelId`, `requestJson`, `backend` and `count` (1–10,000 identical requests). It returns the combined estimate, billing source, `within_budget` and a message if the limit would be exceeded. This call sends the body for validation and pricing. It queues no jobs and reserves no funds.
4. After the user approves the input, backend and spending, call `RunRouterModel` with the same body and backend and set `bAllowCreditSpend` to true. Each call submits one request. Save the returned local `job_id`.
5. Use `GetJob` or `WaitForJob` with that ID. If tracking stops, [resume the same job](#recover-a-job). Use `ImportJobOutputs` for a finished result or `CreateMaterialFromJob` for a supported image or Tatami set. `GetCreditReport` returns the project ledger as JSON.

For a graph, use `DescribeWorkflow` and `RunWorkflow` with the chosen workflow backend. **Agents Must Confirm Credit Spend** defaults to enabled. Estimate calls and account checks do not grant permission to run. A wait timeout ends the wait only. Use `ListJobs` or `GetJob` before considering another submission.

### Track credit use

Router's [billing guide](https://docs.comfy.org/development/comfy-router/billing) distinguishes a quote from a reported charge. Studio's Tatami confirmation sends the exact request to `POST /v2/models/{provider}/{model}/estimate`. Image mode uploads the file to Comfy first to obtain a signed URL. Declining the generation leaves the upload in Cloud. In C++, call `QuoteRouterModelNative` for an estimate and `CheckRouterBudget` with the intended count. Generic submissions without a cap can use the estimate returned when Router accepts the job.

| Router response | Interpretation |
| --- | --- |
| `exact` | List price in `credits`. |
| `estimated` | Range from `min_amount` to `max_amount` in USD, converted at 211 credits per dollar. |
| `free` | Explicit zero price. |
| `unknown`, unrecognized or unavailable | No reliable figure. A missing price can still lead to a charge. |

Set these optional controls under **Project Settings → Plugins → Comfy → Credits**.

| Setting | What it checks |
| --- | --- |
| **Router Batch Credit Limit** | The requested count times the upper quote plus active Router reservations. Detaching a generation keeps its reservation until its outcome is known. |
| **Router Project Credit Limit** | Router jobs recorded by 0.3 in this project. A missing charge reserves the upper quote. An earlier unpriced submission can block new capped runs. |
| **Paid Workflow Batch Limit** | A count of 1–16 runs for one Studio workflow batch that might use credits. Cloud workflow expenses are tracked separately from Router. |

Each Router limit defaults to zero (disabled). With either limit enabled, actual Router submissions require a known quote. The plugin checks the budget again at dispatch. These controls depend on local project records. Other clients, negotiated rates and settlement differences can change the workspace total.

**Jobs → Export credit report** writes CSV or JSON to `Saved/Comfy/Reports`. The subsystem also exposes `GetCreditReport` and `ExportCreditReport`. Reports include older saved jobs beyond the recent list. The ledger counts one Router request per backend and idempotency key or remote request ID. Status and result reads update the same `reported_credits` from `X-Comfy-Credits-Used`. A zero is a reported zero. An absent value stays unknown.

The JSON summary separates `router_reported_credits`, `router_unreported_runs`, `cloud_workflow_runs` and `unreadable_records`. Older jobs can lack prices. Check the workspace billing records for the settled amount. Reports omit prompts and signed links but still include backend names and job identifiers.

## Recover a job

Cloud, deployment and Router runs can retain the original remote request ID and download progress under `Saved/Comfy/Jobs`. Use **Jobs** in Studio or read the following fields with `GetJob`.

| Job field | Action |
| --- | --- |
| `can_detach` | `DetachJob` saves progress and stops local tracking. The service can keep running and charging. |
| `can_resume` | `ResumeJob` rechecks the original request and fetches missing files. It submits no new generation. |
| `cancellation_pending` | The service has yet to confirm cancellation. Use `ResumeJob` when available to check for a final result. |
| `generation_completed` and `transfer_failed` | Retry collection first. A failed download can follow a successful, billable generation. |
| `outputs[].downloaded` | Check whether the file is available on disk. A model may offer several [output formats](#handle-multiple-outputs). |

Recovery checks the original profile, server, project and API key or Cloud account and workspace. Reopen Studio and let the account load for a browser job. Closing Unreal can leave a remote job running. Reopen **Jobs** and choose **Resume** when available. This avoids repeating the first attempt's import, assignment and Blueprint callbacks. Explicitly import the recovered result when needed.

A local job, an older record without recovery data or a submission missing its remote ID cannot use this path. A provider can also expire an old result. Check the service's history before submitting again. In automation, inspect `state` and `can_resume` along with `finished`. An interrupted local tracker can be finished while the service is still working.

## Handle multiple outputs

When a model returns a mesh or audio file alongside previews or alternate formats, **Primary output** controls import. Router downloads the preferred file and companion images. Choose **Download and select** to retrieve another format from the same request. If that transfer fails, Studio keeps the previous selection. A preview or reference image accompanying a mesh stays separate from material imports.

Studio prefers GLB, FBX, glTF and OBJ for static meshes and supports WAV, FLAC, OGG and MP3 for sound when the corresponding Unreal importer is available. Use **Show file** for a download-only result. The runtime sound loader requires 16-bit PCM WAV.

Studio tracks saved imports in `Saved/Comfy/Imports` by project, job and selected output. **Show in Content Browser** only locates existing assets. Imported names preserve a job identifier and output channel where applicable. Imports avoid overwriting existing packages.

For selection changes, `GenerateMaterial` captures targets at submission when assignment is requested. An explicit component selection takes priority over actor selection. Multiple slots or instances require [interactive review](user/get-started.mdx#replace-a-material-or-mesh). Unattended calls skip changes that require review. Check `assigned_components` and any `assignment` message even when material creation succeeded. Changed targets are skipped on apply and revert.

## Failure handling

An explicit API v2 rate-limit response can be retried with the same idempotency key. When submission may have succeeded despite a transport or server error, check the service using the saved request information before trying again. A new run creates a new key. Canceling a submitted job cannot guarantee a refund.

Authenticated status and cancellation links must stay on the backend origin. A signed off-origin storage URL receives no Comfy headers. The plugin removes directory components from output filenames, protects job metadata filenames and disambiguates duplicates.

Generic Router history preserves input parameters, nested settings and integer seeds. The plugin [filters sensitive values](../Source/ComfyCore/Private/ComfyPrivacyFilter.cpp) such as credential fields, inline media and signed URLs from stored Router inputs and result JSON. Tatami keeps the downloaded maps and skips saving the signed response. Keep secrets out of prompts, model parameters and filenames.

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

The harness starts two loopback HTTP servers and an Unreal automation process with dummy keys. It registers `Comfy.Backend.Loopback` and checks native, v2 and Router traffic, including numeric tokens, project and credential handling, ambiguous submission, quotes, polling and downloads. The Tatami fixtures simulate a signed input link and shuffled map URLs. **Paid live runs of both Router models are still pending for 0.3.** The 2048 × 2048 results above cover standard Cloud workflows.

See the [developer checks](DEVELOPMENT.md#developer-checks) for workflow and JavaScript tests and [Canvas checks](UNREAL_CANVAS.md#developer-checks) for the editor reflection test.
