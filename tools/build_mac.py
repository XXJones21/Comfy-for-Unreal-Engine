"""Build and test an Apple Silicon editor ZIP in a disposable UE 5.9 project."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_UE = "/Users/Shared/Epic Games/UE_5.9"
DESCRIPTOR = "ComfyUnreal.uplugin"
EDITOR = "Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
UAT = "Build/BatchFiles/RunUAT.sh"
REQUIRED_TESTS = {
    "Comfy.Editor.Tatami.Import", "Comfy.Router.Tatami.Requests", "Comfy.Router.Tatami.Outputs",
    "Comfy.Editor.Home.Account", "Comfy.Job.ProvenanceVersion",
    "Comfy.Settings.ProjectKey", "Comfy.Editor.Settings.MaskedKey", "Comfy.Editor.Home.RouterTatami",
    "Comfy.Router.Tatami.Upload", "Comfy.Router.Tatami.DownloadedMap",
    "Comfy.Editor.Privacy.StreamerMode", "Comfy.Editor.Privacy.Connections",
    "Comfy.Backend.Recovery.Cloud", "Comfy.Router.Credits", "Comfy.Router.MixedOutputs",
    "Comfy.Editor.Import.Variants", "Comfy.Editor.Replacement.ConflictSafety",
    "Comfy.Workflow.StarterInputs", "Comfy.Studio.ReopenRun",
    "Comfy.Job.HistoryFilter", "Comfy.Router.ProfileSelection", "Comfy.Editor.Gallery.MixedOutputs",
}

# UAT packages whole directories from FilterPlugin.ini. Stage only distributable
# inputs, even when building from a source archive without a Git index.
PLUGIN_FILES = (
    DESCRIPTOR, "README.md", "Config/FilterPlugin.ini",
    "Source/**/*.Build.cs", "Source/**/*.h", "Source/**/*.cpp", "Source/**/*.mm", "Source/**/*.inl",
    "Content/Python/comfy_unreal_canvas.py", "Content/Workflows/*.uasset",
    "Resources/Bridge/*.js", "Resources/Bridge/firebase_licenses.txt",
    "Resources/Icons/**/*.png", "Resources/Icons/**/*.svg",
    "Resources/Templates/*.json", "Resources/Templates/README.md",
    "Resources/TextureGenerator/models.json", "Resources/TextureGenerator/README.md",
    "Resources/UnrealCanvas/comfy-unreal/dist/index.js", "Resources/UnrealCanvas/comfy-unreal/manifest.json",
    "Resources/Workflows/*.json", "Tests/Conformance/LICENSE", "Tests/Conformance/README.md",
    "Tests/Conformance/**/*.json", "docs/*.md", "docs/user/*.mdx", "docs/screenshots/*.png",
)
TOOL_FILES = (
    "tools/build_*.py", "tools/test_*.py", "tools/test_*.mjs", "tools/notarize_mac.py",
    "tools/mac_auth/build.mjs", "tools/mac_auth/finish.js",
    "tools/mac_auth/package.json", "tools/mac_auth/package-lock.json",
)
PRIVATE_NAME = re.compile(
    r"(^|[._ -])(credentials?|secrets?|tokens?|passwords?|api[_-]?key|private[_-]?key|authkey|"
    r"notary-log|submission|keychain)([._ -]|$)", re.IGNORECASE)


def stage_files(root, target, patterns):
    root = root.resolve()
    staged = []
    for pattern in patterns:
        for source in root.glob(pattern):
            relative = source.relative_to(root)
            if any(part.startswith(".") or PRIVATE_NAME.search(part) for part in relative.parts):
                continue
            if source.resolve() != source:
                raise RuntimeError(f"Refusing to package a linked file: {relative}")
            if not source.is_file():
                continue
            destination = target / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination)
            staged.append(relative)
    return staged


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def check_host(engine):
    if sys.platform != "darwin" or platform.machine() != "arm64":
        raise RuntimeError("Run on Apple Silicon using native arm64 Terminal and Python, outside Rosetta.")
    subprocess.run(["xcodebuild", "-version"], check=True)
    for tool in ("clang", "lipo"):
        subprocess.run(["xcrun", "--find", tool], check=True)
    # Xcode can resolve a stub after an update. Run the same check as UE's Metal RHI.
    try:
        subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-v"], check=True)
    except subprocess.CalledProcessError as error:
        raise RuntimeError("Metal failed to start. Check Xcode's selected developer directory and "
                           "install the matching Metal Toolchain with xcodebuild -downloadComponent MetalToolchain.") from error
    for name in ("Build/Build.version", UAT, EDITOR,
                 "Plugins/Experimental/ToolsetRegistry/ToolsetRegistry.uplugin",
                 "Plugins/Experimental/PythonScriptPlugin/PythonScriptPlugin.uplugin"):
        if not (engine / name).is_file():
            raise RuntimeError(f"Missing {engine / name}. Check the installation or pass --ue /path/to/UE_5.9.")
    version = read_json(engine / "Build/Build.version")
    if (version["MajorVersion"], version["MinorVersion"]) != (5, 9):
        raise RuntimeError("Select Unreal Engine 5.9 with --ue.")
    print(f"UE 5.9.{version['PatchVersion']} build {version['Changelist']} at {engine}")
    subprocess.run(["xcrun", "lipo", engine / EDITOR, "-verify_arch", "arm64"], check=True)


def run_logged(args, log, env, timeout):
    print(f"Running {log.stem} — see {log}", flush=True)
    with log.open("wb") as stream:
        result = subprocess.run(args, stdout=stream, stderr=subprocess.STDOUT, env=env, timeout=timeout)
    if result.returncode:
        raise RuntimeError(f"{log.stem} exited with {result.returncode}. See {log}.")


def verify_plugin(plugin, staged):
    descriptor = read_json(ROOT / DESCRIPTOR)
    expected = {m["Name"] for m in descriptor["Modules"]}
    if read_json(plugin / DESCRIPTOR)["VersionName"] != descriptor["VersionName"]:
        raise RuntimeError("The packaged plugin version differs from the source.")
    binaries = plugin / "Binaries/Mac"
    modules = read_json(binaries / "UnrealEditor.modules")["Modules"]
    if set(modules) != expected:
        raise RuntimeError(f"Expected {sorted(expected)}, got {sorted(modules)}.")
    for name in modules.values():
        binary = binaries / name
        if not binary.is_file() or binary.suffix != ".dylib":
            raise RuntimeError(f"Missing native module {binary}")
        subprocess.run(["xcrun", "lipo", binary, "-verify_arch", "arm64"], check=True)
    for relative in staged:
        if relative.parts[0] in ("Content", "Resources", "Tests", "tools"):
            if (plugin / relative).read_bytes() != (ROOT / relative).read_bytes():
                raise RuntimeError(f"Packaged file differs from source: {relative}")


def check_tests(text):
    results = re.findall(r"Test Completed\. Result=\{([^}]+)\}.*?Path=\{(Comfy\.[^}]+)\}", text)
    passed = {name for status, name in results if status == "Success"}
    count = re.search(r"Automation Test Queue Empty (\d+) tests performed", text)
    missing = REQUIRED_TESTS - passed
    if missing:
        raise RuntimeError(f"Required Unreal tests missing or failed: {', '.join(sorted(missing))}. Check automation.log.")
    if (not count or len(passed) < 25 or len(passed) != int(count[1])
            or len(passed) != len(results)):
        raise RuntimeError(f"Unreal suite incomplete or failed ({len(passed)} passed). Check automation.log.")
    print(f"Passed {len(passed)} Comfy automation tests.")


def build(engine, work):
    # UAT empties its package directory. Always give it a new, isolated destination.
    src = work / "SourcePlugin"
    src.mkdir()
    staged = stage_files(ROOT, src, PLUGIN_FILES)

    env = os.environ.copy()
    for key in ("COMFY_API_KEY", "COMFY_CLOUD_API_KEY"):
        env.pop(key, None)
    package = work / "ComfyUnreal"
    run_logged(["/bin/bash", engine / UAT, "BuildPlugin", f"-Plugin={src / DESCRIPTOR}",
                f"-Package={package}", "-HostPlatforms=Mac", "-NoTargetPlatforms",
                "-Architecture_Mac=arm64"], work / "build.log", env, 3600)
    # BuildPlugin does not include the developer checks referenced by the guides.
    staged.extend(stage_files(ROOT, package, TOOL_FILES))

    # Exercise the contents of the ZIP with a fresh, content-only project.
    archive = work / "candidate.zip"
    project = work / "Probe/ComfyProbe.uproject"
    plugins = project.parent / "Plugins"
    plugins.mkdir(parents=True)
    # AppleDouble metadata files named ._*.dylib look like extra libraries to the signer.
    subprocess.run(["ditto", "-c", "-k", "--norsrc", "--noextattr", "--noacl",
                    "--keepParent", package, archive], check=True)
    subprocess.run(["ditto", "-x", "-k", archive, plugins], check=True)
    verify_plugin(plugins / "ComfyUnreal", staged)
    project.write_text(json.dumps({"FileVersion": 3, "EngineAssociation": "5.9",
                                   "Plugins": [{"Name": "ComfyUnreal", "Enabled": True}]}), encoding="utf-8")
    config = project.parent / "Config"
    config.mkdir()
    (config / "DefaultEngine.ini").write_text(
        "[/Script/EngineSettings.GameMapsSettings]\nEditorStartupMap=/Engine/Maps/Entry\n"
        "[/Script/PythonScriptPlugin.PythonScriptPluginSettings]\nbRunPipInstallOnStartup=False\n",
        encoding="utf-8")
    editor = [engine / EDITOR, project, "-unattended", "-NoLiveCoding", "-NoSound", "-NoSplash", "-nop4",
              "-stdout", "-FullStdOutLogOutput",
              "-ini:EditorPerProjectUserSettings:[/Script/ModelContextProtocol.ModelContextProtocolSettings]:bAutoStartServer=False"]
    # Keep rendering on for the texture resource assertions in the Tatami import test.
    log = work / "automation.log"
    run_logged(editor + ["-ExecCmds=Automation RunTests Comfy.", "-TestExit=Automation Test Queue Empty",
                         f"-abslog={log}"], work / "editor-console.log", env, 1800)
    check_tests(log.read_text(encoding="utf-8-sig", errors="replace"))
    log = work / "canvas.log"
    script = plugins / "ComfyUnreal/tools/test_unreal_canvas.py"
    run_logged(editor + ["-NullRHI", "-run=pythonscript", f"-script={script}",
                         f"-abslog={log}"], work / "canvas-console.log", env, 600)
    if "Comfy Canvas smoke test passed with 8 workflows." not in log.read_text(encoding="utf-8-sig", errors="replace"):
        raise RuntimeError(f"Canvas adapter check failed. See {log}.")

    # The backend tests register only in the harness process with a loopback port.
    script = plugins / "ComfyUnreal/tools/test_comfy_backends.py"
    log = work / "loopback.log"
    run_logged([sys.executable, "-B", script, engine / EDITOR, project], log, env, 360)
    if "Loopback backend checks passed." not in log.read_text(encoding="utf-8-sig", errors="replace"):
        raise RuntimeError(f"Backend loopback check failed. See {log}.")

    version = read_json(ROOT / DESCRIPTOR)["VersionName"]
    out = work / f"ComfyUnreal-{version}-UE5.9-Mac-arm64.zip"
    archive.rename(out)
    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    out.with_suffix(".zip.sha256").write_text(f"{digest}  {out.name}\n", encoding="ascii")
    print(f"Canvas adapter passed with 8 workflows.\nLocal test ZIP: {out}\nOpen for manual checks: {project}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ue", type=Path, default=os.environ.get("UE_ROOT") or DEFAULT_UE,
                        help="UE_5.9 installation directory containing Engine")
    parser.add_argument("--check", action="store_true", help="Only check the Mac, Xcode and UE installation")
    args = parser.parse_args()
    engine = args.ue.expanduser().resolve() / "Engine"
    check_host(engine)
    if not args.check:
        base = Path.home() / "ComfyUnrealBuilds"
        base.mkdir(exist_ok=True)
        work = Path(tempfile.mkdtemp(dir=str(base), prefix="UE59-"))
        print(f"Build and logs: {work}", flush=True)
        build(engine, work)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        sys.exit(f"Mac check failed: {error}")
