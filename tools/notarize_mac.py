"""Sign a tested ComfyUnreal Mac ZIP and submit it using a local notarytool profile."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
from zipfile import BadZipFile, ZipFile

MODULES = {"ComfyCore", "ComfyEditor", "ComfyAgent", "ComfyBlueprint"}
BIN = "ComfyUnreal/Binaries/Mac/"


def run(*args):
    return subprocess.run(args, check=True, text=True, stdout=subprocess.PIPE).stdout


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def signing_identity(team):
    identities = run("/usr/bin/security", "find-identity", "-v", "-p", "codesigning")
    pattern = r'\b([0-9a-fA-F]{40}) "Developer ID Application: .+ \(([A-Z0-9]{10})\)"'
    matches = {fingerprint for fingerprint, owner in re.findall(pattern, identities) if owner == team}
    if len(matches) != 1:
        raise ValueError(f"Expected one valid Developer ID Application identity for this team, found {len(matches)}.")
    return matches.pop()


def validate(z):
    names = set()
    for item in z.infolist():
        path = Path(item.filename)
        mode = item.external_attr >> 16
        key = item.filename.casefold()
        if (not item.filename.startswith("ComfyUnreal/") or ".." in path.parts or
                key in names or stat.S_ISLNK(mode) or item.flag_bits & 1):
            raise ValueError("Unsafe or duplicate ZIP entry")
        names.add(key)
    desc = json.loads(z.read("ComfyUnreal/ComfyUnreal.uplugin"))
    files = json.loads(z.read(BIN + "UnrealEditor.modules"))["Modules"]
    if set(files) != MODULES or {m["Name"] for m in desc["Modules"]} != MODULES:
        raise ValueError("Unexpected plugin modules")
    paths = {BIN + f"libUnrealEditor-{m}.dylib" for m in MODULES}
    if any(files[m] != f"libUnrealEditor-{m}.dylib" for m in MODULES):
        raise ValueError("Unexpected library name")
    if {n for n in z.namelist() if n.endswith(".dylib")} != paths:
        raise ValueError("Missing or extra library")
    if z.testzip():
        raise ValueError("Corrupt input archive")
    return sorted(paths)


def verify(path, team):
    run("/usr/bin/codesign", "--verify", "--strict", path)
    info = subprocess.run(["/usr/bin/codesign", "-dvvv", path], check=True,
                          stderr=subprocess.PIPE, text=True).stderr
    if (f"TeamIdentifier={team}" not in info.splitlines() or
            "Authority=Developer ID Application:" not in info or
            "Timestamp=" not in info or "runtime" not in info):
        raise ValueError(f"Unexpected signature on {path.name}")
    match = re.search(r"^CDHash=([0-9a-fA-F]{40})$", info, re.M)
    if not match:
        raise ValueError(f"No code directory hash found for {path.name}")
    return match[1].lower()


def sign(source, output, team, identity):
    # Only the native modules go to disk. Keep all other payload bytes intact
    # except for the obsolete warning in the original 0.2.0 alpha README.
    with tempfile.TemporaryDirectory() as tmp, ZipFile(source) as z:
        paths = validate(z)
        hashes = []
        with ZipFile(output, "x") as signed:
            for item in z.infolist():
                data = z.read(item)
                if item.filename in paths:
                    lib = Path(tmp) / Path(item.filename).name
                    lib.write_bytes(data)
                    lib.chmod(0o755)
                    if run("/usr/bin/xcrun", "lipo", "-archs", lib).strip() != "arm64":
                        raise ValueError(f"Expected arm64 library {lib.name}")
                    run("/usr/bin/codesign", "--force", "--sign", identity,
                        "--timestamp", "--options", "runtime", lib)
                    hashes.append(verify(lib, team))
                    data = lib.read_bytes()
                elif item.filename == "ComfyUnreal/README.md":
                    data = data.replace(
                        b"This build uses ad hoc signatures. It has no Developer ID signature or Apple notarization. macOS may block the plugin.",
                        b"This Mac alpha uses Developer ID signatures. Connect to the internet on first launch so macOS can check the notarization tickets.")
                signed.writestr(item, data)
    with ZipFile(output) as archive:
        validate(archive)
    return hashes


def notarize(folder, profile):
    state_file = folder / "submission.json"
    state = json.loads(state_file.read_text())
    candidate = folder / "candidate.zip"
    if sha(candidate) != state["sha256"]:
        raise ValueError("Candidate changed after signing")
    auth = ["--keychain-profile", profile]
    tool = ["/usr/bin/xcrun", "notarytool"]
    if not state.get("id"):
        response = run(*tool, "submit", candidate, *auth, "--output-format", "json")
        state["id"] = json.loads(response)["id"]
        state_file.write_text(json.dumps(state, indent=2))
    job = state["id"]
    print(f"Waiting for Apple submission {job}", flush=True)
    try:
        run(*tool, "wait", job, *auth, "--output-format", "json")
    except subprocess.CalledProcessError:
        # A rejected submission can still have a useful log.
        print("Wait failed. Checking the submission log.", file=sys.stderr)
    raw = run(*tool, "log", job, *auth)
    (folder / "notary-log.json").write_text(raw)
    log = json.loads(raw)
    if log["status"] != "Accepted" or log["sha256"].lower() != state["sha256"]:
        raise ValueError("Submission not accepted for this archive. Review notary-log.json.")
    tickets = {t["cdhash"].lower() for t in log["ticketContents"] if t.get("arch") == "arm64"}
    if len(set(state["cdhashes"])) != 4 or not set(state["cdhashes"]) <= tickets:
        raise ValueError("Apple's ticket does not cover all four libraries")
    if Path(state["name"]).name != state["name"] or not state["name"].endswith("-Notarized.zip"):
        raise ValueError("Unexpected output filename")
    out = folder / state["name"]
    if out.exists():
        raise ValueError("Output already exists")
    candidate.rename(out)
    out.with_suffix(".zip.sha256").write_text(f"{state['sha256']}  {out.name}\n")
    print(f"Accepted with {len(log.get('issues') or [])} issues. Review notary-log.json before publishing.")
    print(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="?")
    parser.add_argument("--sha256", help="Expected SHA-256 of the tested input ZIP")
    parser.add_argument("--team", default=os.getenv("COMFY_MAC_TEAM_ID"))
    parser.add_argument("--profile", default=os.getenv("COMFY_MAC_NOTARY_PROFILE"))
    parser.add_argument("--output", type=Path, help="New directory for this submission")
    parser.add_argument("--resume", type=Path, help="Existing submission directory")
    parser.add_argument("--sign-only", action="store_true", help="Prepare a candidate without uploading")
    args = parser.parse_args()
    if not args.sign_only and not args.profile:
        parser.error("Specify --profile or COMFY_MAC_NOTARY_PROFILE")
    if args.resume:
        if args.sign_only or args.archive or args.output or args.sha256:
            parser.error("Use --resume with the original profile only")
        return notarize(args.resume.resolve(), args.profile)
    if not args.archive or not args.output or not re.fullmatch("[A-Z0-9]{10}", args.team or ""):
        parser.error("Provide an archive, --output and the signing team's 10-character --team")
    if sha(args.archive) != args.sha256:
        parser.error("Pass the matching input --sha256")
    identity = signing_identity(args.team)
    folder = args.output.resolve()
    folder.mkdir(mode=0o700)
    candidate = folder / "candidate.zip"
    hashes = sign(args.archive, candidate, args.team, identity)
    state = dict(sha256=sha(candidate), cdhashes=hashes, name=args.archive.stem + "-Notarized.zip")
    (folder / "submission.json").write_text(json.dumps(state, indent=2))
    print(f"Signed four modules. Resume with --resume {folder}", flush=True)
    if not args.sign_only:
        notarize(folder, args.profile)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, BadZipFile, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
