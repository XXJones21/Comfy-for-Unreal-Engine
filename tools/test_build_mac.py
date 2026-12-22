"""Offline checks for candidate ZIP inputs and the Unreal automation log."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import build_mac as mac


class MacStagingTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve() / "checkout"
        self.stage = Path(temp.name) / "staged"

    def test_only_distributable_inputs(self):
        expected = {
            "ComfyUnreal.uplugin", "Config/FilterPlugin.ini", "Source/Core/Private/Mac/ComfyCredentialVaultMac.mm",
            "Content/Python/comfy_unreal_canvas.py", "Resources/Bridge/firebase_signin.js",
            "Resources/Workflows/image_tatami_t2mat.json", "Tests/Conformance/cases/bind.json",
            "docs/screenshots/c-run.png", "tools/test_unreal_canvas.py", "tools/mac_auth/build.mjs",
            "tools/mac_auth/finish.js", "tools/mac_auth/package.json", "tools/mac_auth/package-lock.json",
        }
        excluded = {
            "Config/DefaultEditorPerProjectUserSettings.ini", "Config/certificate.p12", "docs/AuthKey_123.p8",
            "Content/identity.pfx", "Resources/Bridge/private.pem", "Source/team.mobileprovision",
            "Resources/Templates/credentials.json", "Resources/Workflows/api-key.json",
            "Tests/Conformance/.secrets/user.json", "Tests/Conformance/submission.json",
            "Tests/Conformance/notary-log.json", "docs/design/example.png", "tools/private.py",
            "tools/mac_auth/.env.local", "tools/mac_auth/.npmrc", "tools/mac_auth/keychain-db",
            "tools/mac_auth/node_modules/dependency/package.json", "tools/mac_auth/AuthKey_123.p8",
        }
        for name in expected | excluded:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(name, encoding="utf-8")
        staged = mac.stage_files(self.root, self.stage, mac.PLUGIN_FILES + mac.TOOL_FILES)
        self.assertEqual({p.as_posix() for p in staged}, expected)
        self.assertEqual({p.relative_to(self.stage).as_posix() for p in self.stage.rglob("*") if p.is_file()}, expected)

    def test_reject_link_to_non_payload_file(self):
        self.root.mkdir()
        link = self.root / "README.md"
        link.write_bytes(b"fixture")
        # Exercise the linked-path check even on Windows without symlink privileges.
        resolve = Path.resolve

        def linked(path):
            return self.root / "private.pem" if path == link else resolve(path)

        with patch.object(Path, "resolve", linked), self.assertRaisesRegex(RuntimeError, "linked file"):
            mac.stage_files(self.root, self.stage, ("README.md",))
        self.assertFalse((self.stage / "README.md").exists())


class MacAutomationTests(unittest.TestCase):
    required = {"Comfy.Editor.Tatami.Import", "Comfy.Router.Tatami.Requests", "Comfy.Router.Tatami.Outputs",
                "Comfy.Editor.Home.Account", "Comfy.Job.ProvenanceVersion",
                "Comfy.Settings.ProjectKey", "Comfy.Editor.Settings.MaskedKey", "Comfy.Editor.Home.RouterTatami",
                "Comfy.Router.Tatami.Upload", "Comfy.Router.Tatami.DownloadedMap",
                "Comfy.Editor.Privacy.StreamerMode", "Comfy.Editor.Privacy.Connections",
                "Comfy.Backend.Recovery.Cloud", "Comfy.Router.Credits", "Comfy.Router.MixedOutputs",
                "Comfy.Editor.Import.Variants", "Comfy.Editor.Replacement.ConflictSafety",
                "Comfy.Workflow.StarterInputs", "Comfy.Studio.ReopenRun",
                "Comfy.Job.HistoryFilter", "Comfy.Router.ProfileSelection", "Comfy.Editor.Gallery.MixedOutputs"}

    def log(self, names):
        tests = list(names) + [f"Comfy.Fixture.{i}" for i in range(25)]
        lines = [f"Test Completed. Result={{Success}} Path={{{name}}}" for name in tests]
        return "\n".join(lines + [f"Automation Test Queue Empty {len(tests)} tests performed"])

    def test_complete_suite(self):
        mac.check_tests(self.log(self.required))

    def test_named_gates_must_run_even_with_enough_passing_tests(self):
        for missing in self.required:
            with self.subTest(missing=missing), self.assertRaisesRegex(RuntimeError, missing):
                mac.check_tests(self.log(self.required - {missing}))

    def test_reject_failures_duplicates_and_truncated_logs(self):
        log = self.log(sorted(self.required))
        for invalid in (log.replace("Success", "Fail", 1), log.replace("Fixture.1}", "Fixture.2}"),
                        log.rsplit("\n", 1)[0]):
            with self.assertRaises(RuntimeError):
                mac.check_tests(invalid)


if __name__ == "__main__":
    unittest.main()
