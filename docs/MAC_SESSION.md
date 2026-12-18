# Mac session handoff · Comfy for Unreal 0.2.0

Open the cloned repository as your Codex workspace on the MacBook. Paste this into a new session.

> Read `docs/MAC_SESSION.md` and `docs/MACOS.md`. Continue the Apple Silicon port of the UE 5.9 editor plugin on `feat/ue59-macos`. Run the checks, build and test the ZIP, fix reproducible issues, then rerun the checks. Use the disposable project and leave the showcase level alone. Keep a local task log and report what you verified.

## Where the last session stopped

- [v0.2.0](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.2.0) at `5b7fba8` is the Windows baseline. The published ZIP contains Windows DLLs. Start from this branch's source.
- Commit [2a37c6f](https://github.com/XXJones21/Comfy-for-Unreal-Engine/commit/2a37c6f94e0c5054dfe899be34c1f1dbe5f98ea9) added the [Mac build helper](../tools/build_mac.py) and [setup guide](MACOS.md). The Windows session simulated the Mac commands and checked the log parser against UE 5.9 results.
- On Apple Silicon, the plugin built and loaded in UE 5.9.0 (build `61469031`). All 25 Unreal tests passed, including the Metal Tatami import. Canvas found all eight workflows. After [browser sign-in](MACOS.md#sign-in-on-mac), Studio displayed the signed-in account. The local Mac package is for testing and has not been notarized.
- The Windows build passed 25 Unreal tests, the Canvas adapter check with eight workflows, backend loopback tests and a rendered Tatami import. Use these as comparison points. No Mac build artifacts or credentials are needed from the Windows machine.

## Start in the existing clone

Run from the folder containing `ComfyUnreal.uplugin`. Check the branch and preserve any local changes. If a default clone opened on `main`, switch to `feat/ue59-macos` before editing. If the checkout has newer work, keep it.

```sh
git status -sb
git log -1 --oneline
uname -m
sw_vers -productVersion
python3 -c 'import platform, sys; print(platform.machine(), sys.version)'
xcodebuild -version
python3 tools/build_mac.py --check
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
| Local package | In the printed run directory, run `shasum -a 256 -c ComfyUnreal-0.2.0-UE5.9-Mac-arm64.zip.sha256`. A leftover `candidate.zip` is unverified. |
| Interactive test | Open that run's `Probe/ComfyProbe.uproject`. Check that it loads without recompiling, then open **Comfy** and verify the two Tatami cards, six other templates and Retina layout. Use the [manual checklist](MACOS.md#check-the-editor-by-hand) for any available Desktop, Graph and Canvas integrations. Record skipped checks separately. |

## If something breaks

Inspect the first actionable diagnostic in `build.log`, `automation.log` or `canvas.log`. For failures before Unreal opens a log, check `editor-console.log` or `canvas-console.log`. Review the generated project under `Probe/`, then fix the source checkout and rebuild. Changes made only to the extracted plugin disappear on the next run.

- **Missing packaged files** — compare [the packaging rules](../Config/FilterPlugin.ini) and the helper's staging list.
- **Studio or Desktop** — inspect [the browser bridge](../Source/ComfyEditor/Private/SComfyGraph.cpp) and [Mac Desktop discovery](../Source/ComfyCore/Private/ComfyLocalDetect.cpp).
- **Materials** — see [both Tatami conversions](TATAMI_WORKFLOWS.md) and the [rendered import test](../Source/ComfyEditor/Private/Tests/ComfyTatamiImportTest.cpp).

Keep work on the Mac branch and use the disposable project. The baseline needs no live generation, model downloads or API keys. Leave paid runs, signing, notarization, merging and publishing for separate approval.

**Report back** with the tested commit, Mac and UE versions, pass counts, manual observations, skipped checks, fixes and the exact ZIP, checksum and project paths. If blocked, include the first relevant error with sensitive information removed and the smallest next step.
