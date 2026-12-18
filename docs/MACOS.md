# Test Comfy for Unreal on an Apple Silicon Mac

Already cloned this branch? The [Mac session handoff](MAC_SESSION.md) covers the current status, checks and troubleshooting.

This branch builds the 0.2.0 plugin for the **UE 5.9 Mac editor**. It includes the same eight starter workflows as the Windows build. The test uses a small, separate project. You don't need the showcase level, local model weights or Comfy credentials.

## While Unreal downloads

1. Install full Xcode, open it once and finish setup. Epic recommends [Xcode 26.1.1 for UE 5.9](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-5-9-release-notes). In **Xcode → Settings → Locations**, select that installation under **Command Line Tools**. If Metal is missing, [install the Metal Toolchain](https://developer.apple.com/documentation/Xcode/downloading-and-installing-additional-xcode-components) under **Components**.
2. In a native Terminal window, run the following commands. `uname -m` should print `arm64`. The helper uses Python 3.9+ and the standard library.

```sh
uname -m
xcodebuild -version
xcrun -sdk macosx metal -v
git clone --branch feat/ue59-macos --single-branch https://github.com/XXJones21/Comfy-for-Unreal-Engine.git ComfyUnreal-Mac
cd ComfyUnreal-Mac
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
3. It runs the Comfy automation suite in the editor with rendering enabled, including the Tatami texture import test. A separate Python check verifies that the Canvas adapter sees all eight workflows. No generation is requested.
4. After both checks pass, it prints the path to `ComfyUnreal-0.2.0-UE5.9-Mac-arm64.zip` and writes a SHA-256 file beside it.

If a step fails, check the printed folder for `build.log`, `automation.log`, `canvas.log` or the corresponding console log. Share the first error and your macOS, Xcode and UE versions. Redact personal paths and credentials. Leave `candidate.zip` alone if a test failed.

## Sign in on Mac

Choose **Log in → Sign in with browser** in Studio. Google and GitHub on the Cloud login page use the same flow. Sign in with the intended account in your default browser, then approve the connection you just requested. Return to Unreal, wait for Cloud to load and choose **Back to Studio**. Use **Cancel sign-in** if you chose the wrong account. **Open in browser** just opens the website.

This uses the Comfy Desktop login-code flow. The Cloud page holds the PKCE verifier and uses the Firebase web client to finish sign-in. The plugin opens only the Cloud approval URL. Enterprise accounts with an SSO-only web session cannot redeem a Desktop code. Windows retains its existing popup flow.

The packaged Firebase helper is built from pinned dependencies. To regenerate it, run `npm ci --ignore-scripts && node build.mjs` in `tools/mac_auth`. Run `node --test tools/test_mac_login.mjs` from the checkout to test the handoff without signing in.

## Check the editor by hand

Open the printed `Probe/ComfyProbe.uproject` in UE 5.9. The extracted plugin is already in its `Plugins` directory.

- Confirm the editor loads without a missing-module or rebuild prompt. Open **Comfy** in the toolbar. Check the two Tatami cards, the six other templates and the layout at your usual Retina scaling.
- If Comfy Desktop is running locally, select **Desktop** and check discovery. Open **Graph**, then try **Send to Unreal**. For Cloud, check sign-in, reopening Studio and workspace selection. These steps don't require starting a generation.
- If you have Unreal Canvas installed, allow the extension and check **Run Comfy Workflow → Refresh workflows and pins**. The automated adapter check doesn't exercise the Canvas web interface.
- For an optional live test, [make a material](user/get-started.mdx#create-a-pbr-material-with-comfy-tatami) from text and from an image. Inspect the preview and open the imported instance to adjust roughness. Cloud and partner runs can use credits.

This build is for **local testing**. The script doesn't sign with a Developer ID, notarize, publish or change your other projects. For public distribution, [sign and notarize the plug-in](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution) and repeat the clean-install test on the downloaded archive.
