# Test Comfy for Unreal on an Apple Silicon Mac

To use the plugin, download the **notarized Apple Silicon ZIP** from [v0.3.0](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.3.0). Follow the [install guide](user/get-started.mdx#install-the-plugin), then [sign in on Mac](#sign-in-on-mac). Studio's project-specific Cloud sessions require macOS 14 or later.

To build or test the plugin from source, use the [v0.3.0 source](https://github.com/XXJones21/Comfy-for-Unreal-Engine/tree/v0.3.0) to reproduce the release or [fetch the 0.3 branch](MAC_SESSION.md#get-the-preview-branch) for newer changes. The automated checks use a disposable project and need no Comfy credentials, showcase level or model weights.

## While Unreal downloads

1. Install full Xcode, open it once and finish setup. Epic recommends [Xcode 26.1.1 for UE 5.9](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-5-9-release-notes). In **Xcode → Settings → Locations**, select that installation under **Command Line Tools**. If Metal is missing, [install the Metal Toolchain](https://developer.apple.com/documentation/Xcode/downloading-and-installing-additional-xcode-components) under **Components**.
2. In a native Terminal window, run the following commands. `uname -m` should print `arm64`. The helper uses Python 3.9+ and the standard library.

```sh
uname -m
xcodebuild -version
xcrun -sdk macosx metal -v
```

After an Xcode update, run the Metal check again. If it reports a missing toolchain, run `xcodebuild -downloadComponent MetalToolchain` to install the version matching the selected Xcode.

## After UE 5.9 finishes installing

Launch the editor once to finish first-run setup, then quit it. From the checkout, run the following command.

```sh
python3 tools/build_mac.py
```

The script looks in `/Users/Shared/Epic Games/UE_5.9`. For another location, pass the folder containing `Engine`, for example `python3 tools/build_mac.py --ue "/Volumes/Dev/Epic Games/UE_5.9"`. Add `--check` to check the tools and installation without compiling.

If compilation causes heavy memory pressure, limit Unreal Build Tool to four concurrent jobs for that run with `UnrealBuildTool_BuildConfiguration__MaxParallelActions=4 python3 tools/build_mac.py`.

Each run gets a new folder under `~/ComfyUnrealBuilds/`. The script prints its path before starting. The first launch may take a while to compile shaders.

1. Unreal Automation Tool builds the four editor modules for ARM64. It skips game targets.
2. The script extracts a candidate ZIP into a fresh project, checks each module's architecture and compares the bundled workflows, Python adapter, resources and test fixtures to the source.
3. It runs the Comfy suite with rendering enabled. The [required tests](../tools/build_mac.py) cover account state, privacy, masked keys, Router Tatami, credits, interrupted jobs, mixed outputs, workflow inputs, import history and replacement conflicts. A separate Python check verifies that the Canvas adapter sees all eight workflows. No generation is requested.
4. It runs the backend harness with dummy keys and two temporary loopback servers. This checks quotes, simulated interrupted downloads and recovery without connecting to paid services.
5. After all checks pass, it prints the path to `ComfyUnreal-0.3.0-UE5.9-Mac-arm64.zip` and writes a SHA-256 file beside it.

If a step fails, check the printed folder for `build.log`, `automation.log`, `canvas.log`, `loopback.log` or the corresponding console log. Share the first error and your macOS, Xcode and UE versions. Redact personal paths and credentials. Leave `candidate.zip` alone if a test failed.

## Test browser storage across restarts

Run this extra check before signing. Replace `UE59-REPLACE` with the printed build folder name. For a custom installation set `UE_ROOT` to the UE 5.9 folder containing `Engine`. Close the probe editor first. The loop starts two rendered editor processes in sequence on the **same project**. Leave Metal enabled.

```sh
(
  set -e
  run="$HOME/ComfyUnrealBuilds/UE59-REPLACE"
  editor="${UE_ROOT:-/Users/Shared/Epic Games/UE_5.9}/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
  unset COMFY_API_KEY COMFY_CLOUD_API_KEY
  probe=$(uuidgen | tr -d '-')
  for phase in Write Read; do
    log="$run/browser-$phase.log"
    "$editor" "$run/Probe/ComfyProbe.uproject" -unattended -NoLiveCoding -NoSound -NoSplash -nop4 \
      "-ini:EditorPerProjectUserSettings:[/Script/ModelContextProtocol.ModelContextProtocolSettings]:bAutoStartServer=False" \
      "-ComfyBrowserProbe=$phase" "-ComfyVaultProbe=$probe" \
      "-ExecCmds=Automation RunTests Comfy.Editor.BrowserProfile+Comfy.Settings.VaultRestart" \
      "-TestExit=Automation Test Queue Empty" "-abslog=$log"
    grep -F 'Test Completed. Result={Success}' "$log" | grep -F "Path={Comfy.Editor.BrowserProfile.$phase}"
    grep -F 'Test Completed. Result={Success}' "$log" | grep -F "Path={Comfy.Settings.VaultRestart.$phase}"
  done
)
```

Require both success lines for **Write** and **Read**. The browser checks a persistent cookie, local storage and IndexedDB with an in-memory page. On the UE 5.9 Mac build without Chromium, Studio uses a dedicated WebKit data store keyed by the full project path. This requires macOS 14 or newer. Moving the project starts a separate Cloud session. Each local browser gets a temporary store. The test uses separate synthetic project paths, checks that another project and a reopened local browser see no markers, and checks the JavaScript bridge. Engine builds with Chromium continue to use the CEF profile test.

The Keychain test migrates a dummy key into a unique automation entry and reads it after restart. Read clears the test data. Real Cloud session recovery needs a separate interactive check.

## Sign in on Mac

Choose **Log in → Sign in with browser** in Studio. Google and GitHub on the Cloud login page use the same flow. Sign in with the intended account in your default browser, then approve the connection you just requested. Return to Unreal, wait for Cloud to load and choose **Back to Studio**. Use **Cancel sign-in** if you chose the wrong account. **Open in browser** just opens the website.

When switching accounts, log out in Studio and wait for the login form. Choose **Sign in with browser** and check the account shown in the browser before approving. If the browser still shows the previous account, cancel the attempt, switch accounts at [Comfy Cloud](https://cloud.comfy.org/) in that browser and start a fresh sign-in from Unreal. For email, choose **Use email instead** in the browser.

This uses the Comfy Desktop login-code flow. The embedded page holds the PKCE verifier. On approval, the plugin uses Cloud's own sign-in action and waits for Cloud to confirm the web session for that user before reloading. Only older pages without the web session store use the bundled Firebase client. The plugin opens only the Cloud approval URL. Enterprise accounts with an SSO-only web session cannot redeem a Desktop code. Windows retains its existing popup flow.

The packaged Firebase helper is built from pinned dependencies. To regenerate it, run `npm ci --ignore-scripts && node build.mjs` in `tools/mac_auth`. Run `node --test tools/test_mac_login.mjs` from the checkout to test the handoff without signing in.

## Check the editor by hand

Before signing, open the printed `Probe/ComfyProbe.uproject` in UE 5.9. The extracted plugin is already in its `Plugins` directory. Use **Desktop** and launch without session or environment key overrides for the offline Keychain checks.

- Confirm the editor loads without a missing-module or rebuild prompt. Open **Comfy** in the toolbar. Check the two Tatami cards, the six other templates and the layout at your usual Retina scaling.
- If Comfy Desktop is running locally, check discovery. Open **Graph**, then try **Send to Unreal**.
- If you have Unreal Canvas installed, allow the extension and check **Run Comfy Workflow → Refresh workflows and pins**. The automated adapter check doesn't exercise the Canvas web interface.
- Open **Connections** and check that each backend shows its own state and credential source. Turn on **Streamer Mode** and inspect the account panel, Graph, run history, tooltips and Jobs. Account details, workspace names, paths and history prompts should stay hidden. **Live prompts and previews remain visible.** Restart the editor, check the setting persisted, then turn it off before signing in.
- Open **Jobs** and export both CSV and JSON. Check `Probe/Saved/Comfy/Reports`. A missing price or charge should stay unknown. Confirm the exports contain no prompt text, credentials or signed download URLs.

### Project keys in macOS Keychain

1. In **Editor Preferences → Plugins → Comfy**, type a disposable value such as `test-only-key`. Confirm masking, click **Save** and check that the field clears. **Project Settings → Plugins → Comfy** should show the same saved status. In Keychain Access, check for **Comfy for Unreal** without revealing its value.
2. Quit the editor fully. Reopen the same project and confirm the saved status. Replace the test value from Project Settings and check both panels again. A separate scratch project at another path with the same plugin must start without that key.
3. In the original project, choose **Remove**. Verify the item disappears from Keychain and stays removed after restarting.
4. With the editor closed, add `ApiKey=test-only-legacy` under `[/Script/ComfyCore.ComfyUserSettings]` in the scratch project's generated `Saved/Config/MacEditor/EditorPerProjectUserSettings.ini`. Reopen the project. Verify the saved status and Keychain entry, confirm the old INI value was removed and restart once more. Remove the fixture key. Never use a real key in this file.

### Check a saved result in the disposable project

Use available test runs or a result from an approved live check. Skip unavailable fixtures and mark them pending.

1. Reopen a run with a fixed seed. Check restored values, then choose **New variation** on a workflow that supports it. Only the eligible seed values should change. No job should start until you press **Run**.
2. For a run with multiple mesh or audio formats, use **Primary output** to switch deliverables. Check that **Show in Content Browser** finds the imported variant after restart and doesn't create duplicates.
3. In a scratch level, select two actors and choose **Replace on selection**. Review the component and slot names, apply to one target and check **Undo**. Apply again, edit the same slot by hand and choose **Revert**. Your later edit should survive. Try the same with a mesh if available.

### Live checks with approval

- For **Cloud**, have the tester [sign in](#sign-in-on-mac) and select a workspace. Quit Unreal fully and reopen the same project. Check the signed-in account and workspace without another login. Log out in Studio, restart again and confirm it stays signed out.
- For **Router**, get approval for the account, image upload and credit spend first. Choose **Comfy Router** and verify the billing source and quote or unknown-price warning. Run **Text to Material** and **Image to Material** once each using approved inputs. Check the preview and imported material for base color, normal, roughness, ambient occlusion and height. Text mode should also return its source texture. Verify the material instance controls and history after restart.
- If an approved job offers **Detach**, try **Jobs → Detach**, restart and use **Resume** with the same backend and account. Verify one remote request, recovery of missing files and a single entry in the credit report. A detached job can continue to incur charges. The offline recovery test covers this flow with simulated Cloud responses.

Record skipped checks as pending. Keep credentials, browser storage and temporary output links out of logs and screenshots.

## Before signing

The build script produces a **local test ZIP**. Record the source commit, Xcode and UE versions, Metal test results, Canvas result, all four browser and Keychain results, manual checks and any pending live checks. Resolve failures and review outstanding checks with the release owner. If the source changes, rebuild and repeat verification.

From the printed build directory, run `shasum -a 256 -c ComfyUnreal-0.3.0-UE5.9-Mac-arm64.zip.sha256`. Match the digest with the tested artifact recorded in the task log. Keep the original ZIP intact. [Sign and notarize](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution) only after release approval, then repeat the clean-install test on the distributed archive.

## Sign and notarize a tested ZIP

Use a Mac with a local **Developer ID Application** certificate and its private key. In Xcode, open **Settings → Apple Accounts**, choose the paid developer team and use **Manage Certificates**. The Account Holder can [create the certificate](https://developer.apple.com/help/account/certificates/create-developer-id-certificates/). Distribution signatures identify the signing team publicly.

### Set up each team once

Choose a separate local Keychain profile per team. In Terminal, run the following command and follow Apple's prompts. For Apple Account authentication, leave the API key path blank and enter the team's ID and an [app-specific password](https://support.apple.com/en-us/102654) when prompted. Keep passwords, keys and profiles out of the repository.

```sh
xcrun notarytool store-credentials "my-team-notary"
```

### Prepare a release

Use the ZIP that passed the editor tests. Compare its SHA-256 against the recorded build result. Set the two environment variables for the intended team in the current shell. Switching publishers requires changing both values, then signing the original tested ZIP again and obtaining new tickets.

```sh
export COMFY_MAC_TEAM_ID="YOURTEAMID"
export COMFY_MAC_NOTARY_PROFILE="my-team-notary"
python3 tools/notarize_mac.py /path/to/tested.zip \
  --sha256 REPLACE_WITH_EXPECTED_SHA256 \
  --output "$HOME/ComfyUnrealBuilds/release-01"
```

Choose a new output directory outside the repository for each run. The helper selects a unique valid Developer ID Application identity for the team. It signs all four arm64 libraries with secure timestamps and hardened runtime, verifies the signatures and submits only the candidate ZIP to Apple. Add `--sign-only` to stop before upload.

If interrupted after signing, keep the directory intact and run the following with the original profile. An existing submission ID lets the helper wait for the same job.

```sh
python3 tools/notarize_mac.py --resume "$HOME/ComfyUnrealBuilds/release-01"
```

Review `notary-log.json` for warnings. The release ZIP and checksum are created only after Apple accepts the exact archive and returns tickets for all four modules. ZIP files and standalone libraries [cannot be stapled](https://developer.apple.com/documentation/security/customizing-the-notarization-workflow). Test a fresh download on a second Mac with internet access before recommending the release. Publish only the final `*-Notarized.zip` and its matching `.sha256` file. Keep submission records local.

Run `python3 -B -m unittest discover -s tools -p 'test_*mac.py'` for offline validation of staging, automation logs, signing and notarization checks.
