# Mac session handoff · Comfy for Unreal 0.3.0 preview

Open the cloned repository as your Codex workspace on the MacBook. Paste this into a new session.

> Read `docs/MAC_SESSION.md` and `docs/MACOS.md`. Verify that this checkout has the 0.3.0 preview changes. Build and test the Apple Silicon ZIP for UE 5.9 in the disposable project. Check Keychain and browser persistence across editor restarts. Fix reproducible issues, rerun the checks and keep a local task log. Leave the showcase level alone. Ask before live tests, signing or publishing.

## Where the last session stopped

- [v0.2.0](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.2.0) is the released baseline with signed Mac assets.
- **0.3.0 has not been verified on Mac.** At handoff, `feat/0.3-cloud-router` is local to the Windows checkout. A fresh clone alone will miss these changes. Use the complete preview source once transferred or pushed. A patch limited to tracked changes omits new source files.
- The changes to verify are Cloud login persistence, a masked per-project API key in macOS Keychain and both Tatami modes on Comfy Router.

## Start in the existing clone

Run from the folder containing `ComfyUnreal.uplugin`. Preserve local changes. Confirm the descriptor shows `0.3.0` and the new sources are present before building.

```sh
git status -sb
git log -1 --oneline
grep VersionName ComfyUnreal.uplugin
ls Source/ComfyCore/Private/Mac/ComfyCredentialVaultMac.mm \
   Source/ComfyCore/Private/ComfyTatamiRouter.cpp \
   Source/ComfyEditor/Private/Tests/ComfyBrowserProfileTest.cpp
uname -m
sw_vers -productVersion
python3 -c 'import platform, sys; print(platform.machine(), sys.version)'
xcodebuild -version
python3 tools/build_mac.py --check
python3 -B -m unittest discover -s tools -p 'test_*mac.py'
```

Both architecture checks should print `arm64`. Use Python 3.9+ and full Xcode with Metal. The helper looks for UE in `/Users/Shared/Epic Games/UE_5.9`. If needed, pass `--ue "/path/to/UE_5.9"` to both helper commands. That folder contains `Engine`.

If Unreal is still downloading, check Xcode and run the [offline developer checks](DEVELOPMENT.md#developer-checks) that the available tools support. Finish Xcode and Unreal first-run setup before the native build. Leave any license or account prompts to the user. Once ready, quit the first-run editor and start the build from the checkout.

```sh
python3 tools/build_mac.py
```

Keep the printed `~/ComfyUnrealBuilds/UE59-…` path. Each invocation creates a new run. Record the commit, environment, paths, failures and fixes in a local `TASK_LOG.md` at the repo root. Git ignores this log, so create it if absent.

## What to verify

| Stage | Evidence to collect |
| --- | --- |
| Compile and package | The extracted ZIP contains ARM64 libraries for `ComfyCore`, `ComfyBlueprint`, `ComfyEditor` and `ComfyAgent`. The bundled resources match the checkout. |
| Editor tests | `automation.log` shows the full suite passed, including `Comfy.Editor.Tatami.Import` with rendering enabled. Confirm the editor used Metal. |
| Canvas adapter | `canvas.log` reports eight workflows. The Python check runs separately with rendering disabled. It doesn't open the Canvas UI. |
| Local package | In the printed run directory, run `shasum -a 256 -c ComfyUnreal-0.3.0-UE5.9-Mac-arm64.zip.sha256`. A leftover `candidate.zip` is unverified. |
| Browser storage | Run the [two-launch CEF probe](MACOS.md#test-browser-storage-across-restarts) on the extracted build. Both Write and Read must pass. |
| Interactive checks | Follow the [pre-sign checklist](MACOS.md#check-the-editor-by-hand) for Keychain, legacy migration, Retina layout and integrations. Record live Cloud and Router results separately from offline tests. |

## If something breaks

Inspect the first actionable diagnostic in `build.log`, `automation.log` or `canvas.log`. For failures before Unreal opens a log, check `editor-console.log` or `canvas-console.log`. Review the generated project under `Probe/`, then fix the source checkout and rebuild. Changes made only to the extracted plugin disappear on the next run.

- **Missing packaged files** — compare [the packaging rules](../Config/FilterPlugin.ini) and the helper's staging list.
- **Studio or Desktop** — inspect [the browser bridge](../Source/ComfyEditor/Private/SComfyGraph.cpp) and [Mac Desktop discovery](../Source/ComfyCore/Private/ComfyLocalDetect.cpp).
- **Materials** — see [both Tatami conversions](TATAMI_WORKFLOWS.md) and the [rendered import test](../Source/ComfyEditor/Private/Tests/ComfyTatamiImportTest.cpp).

Use synthetic values for offline tests. Keep real credentials, browser data and signed download links out of the log. Mark any unapproved live checks as pending. Leave signing, notarization, merging and publishing for separate approval.

**Report back** with the tested commit, Mac and UE versions, pass counts, manual observations, skipped checks, fixes and the exact ZIP, checksum and project paths. If blocked, include the first relevant error with sensitive information removed and the smallest next step.
