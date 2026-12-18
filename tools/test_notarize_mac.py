"""Offline tests for selecting a team and validating Apple's notary response."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import notarize_mac as mac


class MacReleaseTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.candidate = self.folder / 'candidate.zip'
        self.candidate.write_bytes(b'test candidate')
        self.output = self.folder / 'test-Notarized.zip'
        self.hashes = [str(n)*40 for n in range(4)]
        self.state = dict(sha256=mac.sha(self.candidate), cdhashes=self.hashes, name=self.output.name)
        self.log = dict(status='Accepted', sha256=self.state['sha256'],
                        ticketContents=[dict(cdhash=h, arch='arm64') for h in self.hashes])
        self.state_file = self.folder / 'submission.json'
        self.state_file.write_text(json.dumps(self.state))

    def test_identity_is_specific_to_certificate_type_and_team(self):
        identities = (f' 1) {"A"*40} "Apple Development: Test (AAAAAAAAAA)"\n'
                      f' 2) {"B"*40} "Developer ID Application: Other (BBBBBBBBBB)"\n'
                      f' 3) {"C"*40} "Developer ID Application: Test (AAAAAAAAAA)"\n')
        with patch.object(mac, 'run', return_value=identities):
            self.assertEqual(mac.signing_identity('AAAAAAAAAA'), 'C'*40)
            self.assertEqual(mac.signing_identity('BBBBBBBBBB'), 'B'*40)
            with self.assertRaises(ValueError):
                mac.signing_identity('CCCCCCCCCC')

    def test_signing_does_not_accept_adhoc_or_wrong_team(self):
        with patch.object(mac, 'run'), patch.object(mac.subprocess, 'run') as proc:
            info = 'TeamIdentifier=AAAAAAAAAA\nAuthority=Developer ID Application: Test\n' \
                   'Timestamp=Test\nflags=0x10000(runtime)\nCDHash='+'a'*40
            proc.return_value.stderr = info
            self.assertEqual(mac.verify(self.candidate, 'AAAAAAAAAA'), 'a'*40)
            with self.assertRaises(ValueError):
                mac.verify(self.candidate, 'BBBBBBBBBB')
            proc.return_value.stderr = 'Signature=adhoc'
            with self.assertRaises(ValueError):
                mac.verify(self.candidate, 'AAAAAAAAAA')

    def test_modified_archive_never_submitted(self):
        self.candidate.write_bytes(b'changed')
        with patch.object(mac, 'run') as tool, self.assertRaises(ValueError):
            mac.notarize(self.folder, 'test')
        tool.assert_not_called()

    def test_no_output_for_missing_ticket_then_resume_without_reupload(self):
        partial = dict(self.log, ticketContents=self.log['ticketContents'][:-1])
        with patch.object(mac, 'run', side_effect=['{"id":"example"}', '', json.dumps(partial)]):
            with self.assertRaises(ValueError):
                mac.notarize(self.folder, 'test')
        self.assertFalse(self.output.exists())
        with patch.object(mac, 'run', side_effect=['', json.dumps(self.log)]) as tool:
            mac.notarize(self.folder, 'test')
            self.assertEqual([call.args[2] for call in tool.call_args_list], ['wait', 'log'])
        self.assertEqual(mac.sha(self.output), self.state['sha256'])
        self.assertEqual(self.output.with_suffix('.zip.sha256').read_text().split()[1], self.output.name)

    def test_rejection_and_wrong_archive_hash(self):
        for log in (dict(self.log, status='Invalid'), dict(self.log, sha256='a'*64)):
            self.state_file.write_text(json.dumps(self.state))
            with patch.object(mac, 'run', side_effect=['{"id":"example"}', '', json.dumps(log)]):
                with self.assertRaises(ValueError):
                    mac.notarize(self.folder, 'test')
            self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
