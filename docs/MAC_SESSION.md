# Mac session handoff · Comfy for Unreal 0.3.0 preview

Open the repository as your Codex workspace on the MacBook. Paste this into a new session.

> Fetch `feat/0.3-cloud-router` from the Comfy for Unreal GitHub repository. Preserve local work and use a clean checkout. Read `docs/MAC_SESSION.md` and `docs/MACOS.md` on that branch. Record the commit, build and test the Apple Silicon ZIP for UE 5.9 in the disposable project, then verify Keychain and browser persistence across editor restarts. Fix reproducible issues, rerun the checks and keep a local task log. Leave the showcase level alone. Report the signing checklist and any gaps. Ask before live tests, signing or publishing.

## Where the last session stopped

- [v0.2.0](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.2.0) is the released baseline with signed Mac assets.
- **0.3.0 needs native Mac verification.** Use the latest commit of [the preview branch](https://github.com/XXJones21/Comfy-for-Unreal-Engine/tree/feat/0.3-cloud-router). Check Cloud login, masked Keychain storage, Router Tatami, privacy, job recovery, credit reporting, workflow replay and safe replacement.

## Get the preview branch

For a fresh checkout, use a new directory.

```sh
git clone --branch feat/0.3-cloud-router https://github.com/XXJones21/Comfy-for-Unreal-Engine.git ComfyUnreal-0.3
cd ComfyUnreal-0.3
```

For an existing clone, confirm `origin` points to `XXJones21/Comfy-for-Unreal-Engine`. Run this from the repository root. The block stops before switching if there are local edits or if the local preview branch has commits outside the fetched history.

```sh
(
  set -e
  branch=feat/0.3-cloud-router
  changes=$(git status --porcelain)
  if [ -n "$changes" ]; then
    git status -sb
    echo "Local changes found. Use a fresh checkout."
    exit 1
  fi
  git fetch origin "$branch"
  if git show-ref --verify --quiet "refs/heads/$branch"; then
    git merge-base --is-ancestor "$branch" FETCH_HEAD || {
      echo "The local preview has separate commits. Use a fresh checkout."
      exit 1
    }
    git switch "$branch"
  else
    git switch --no-track -c "$branch" FETCH_HEAD
  fi
  git pull --ff-only origin "$branch"
  test "$(git rev-parse HEAD)" = "$(git rev-parse FETCH_HEAD)"
  git status -sb
)
```

If the block stops, resolve the issue or use a separate clean clone. Preserve any local work. If GitHub cannot find the branch, confirm the push and repository access before continuing.

## Check the build environment

Confirm the branch, record the full commit and check that the descriptor shows `0.3.0`. Run the checks from the directory containing `ComfyUnreal.uplugin`.

```sh
git status -sb
git rev-parse HEAD
grep VersionName ComfyUnreal.uplugin
ls Source/ComfyCore/Private/Mac/ComfyCredentialVaultMac.mm \
   Source/ComfyCore/Private/ComfyTatamiRouter.cpp \
   Source/ComfyEditor/Private/ComfyReplacement.cpp \
   Source/ComfyEditor/Private/SComfyJobs.cpp \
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
| Editor tests | `automation.log` shows the full suite passed, including the [required tests](../tools/build_mac.py) for Tatami, credentials, privacy, recovery, credits, output selection, replay and replacement. Confirm the editor used Metal for `Comfy.Editor.Tatami.Import`. |
| Canvas adapter | `canvas.log` reports eight workflows. The Python check runs separately with rendering disabled. It doesn't open the Canvas UI. |
| Backend simulation | `loopback.log` ends with `Loopback backend checks passed.` The local servers check credit limits and missing-file retries without a paid run. |
| Local package | In the printed run directory, run `shasum -a 256 -c ComfyUnreal-0.3.0-UE5.9-Mac-arm64.zip.sha256`. A leftover `candidate.zip` is unverified. |
| Restart tests | Run the [two-launch browser and Keychain probe](MACOS.md#test-browser-storage-across-restarts) on the extracted build. Require four successful results, one Write and one Read for each test. |
| Interactive checks | Follow the [pre-sign checklist](MACOS.md#check-the-editor-by-hand). Record live Cloud and Router results separately from offline tests. |
| Signing decision | Match the commit and local ZIP checksum to the tested artifact. Review the [signing gates](MACOS.md#before-signing) and flag anything still pending. |

## If something breaks

Inspect the first actionable diagnostic in `build.log`, `automation.log`, `canvas.log` or `loopback.log`. For failures before Unreal opens a log, check `editor-console.log` or `canvas-console.log`. Review the generated project under `Probe/`, then fix the source checkout and rebuild. Changes made only to the extracted plugin disappear on the next run.

- **Missing packaged files** — compare [the packaging rules](../Config/FilterPlugin.ini) and the helper's staging list.
- **Studio or Desktop** — inspect [the browser bridge](../Source/ComfyEditor/Private/SComfyGraph.cpp) and [Mac Desktop discovery](../Source/ComfyCore/Private/ComfyLocalDetect.cpp).
- **Materials** — see [both Tatami conversions](TATAMI_WORKFLOWS.md) and the [rendered import test](../Source/ComfyEditor/Private/Tests/ComfyTatamiImportTest.cpp).

Use synthetic values for offline tests. Keep real credentials, browser data and signed download links out of the log. Mark any unapproved live checks as pending. Leave signing, notarization, merging and publishing for separate approval.

**Report back** with the tested commit, Mac and UE versions, pass counts, manual observations, skipped checks, fixes and the exact ZIP, checksum and project paths. If blocked, include the first relevant error with sensitive information removed and the smallest next step.
