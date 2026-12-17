# SPDX-License-Identifier: GPL-2.0-only
import contextlib
import io
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import run_wsl


class WSLLauncherTest(unittest.TestCase):
    def test_shared_cpu_limit(self):
        drop = run_wsl.identity("1000", "1000", "992", "kvm:x:992:")
        cmd = run_wsl.limited(drop, 65)
        self.assertIn("13000", cmd)
        self.assertIn("--reuid=1000", cmd)
        self.assertIn("--no-new-privs", cmd)
        self.assertNotIn("tools/", run_wsl.LIMIT)
        for quota in [-5, 0, 401, "50;id"]:
            with self.assertRaises(ValueError):
                run_wsl.limited(drop, quota)

    def test_identity(self):
        result = run_wsl.identity("1001", "1002", "984", "kvm:x:984:user")
        self.assertEqual(result, ["/usr/bin/setpriv", "--reuid=1001", "--regid=1002",
                                  "--groups=984", "--no-new-privs", "--reset-env"])
        for args in [("0", "100", "984", "kvm:x:984:"),
                     ("100", "0", "984", "kvm:x:984:"),
                     ("100", "100", "0", "kvm:x:0:"),
                     ("100", "100", "984", "admin:x:984:"),
                     ("100", "100", "985", "kvm:x:984:"),
                     ("1;id", "100", "984", "kvm:x:984:")]:
            with self.subTest(args=args), self.assertRaises(ValueError):
                run_wsl.identity(*args)

    def test_cli_rejects_mixed_inputs(self):
        for args in [["gpu", "--kc-data"], ["gpu-map", "--tcg"], ["setup", "--kc-data"],
                     ["installer", "--kc-data"], ["development"], ["attach-installer","--tcg"],
                     ["tahoe", "--mirror"], ["gpu","--mirror"],
                     ["tahoe", "--drivers"], ["development","--drivers"], ["setup","--drivers"],
                     ["development", "--open-xnu", "../4", "a"*64],
                     ["linux", "--open-xnu", "3", "b"*63],
                     ["portrait", "--open-xnu", "3", "a"*64, "--kc-data"],
                     ["tahoe", "--open-xnu", "3", "a"*64]]:
            with self.subTest(args=args), patch.object(sys, "argv", ["run_wsl"] + args), \
                    patch.object(run_wsl, "probe") as call, \
                    contextlib.redirect_stderr(io.StringIO()) as output, self.assertRaises(SystemExit):
                run_wsl.main()
            call.assert_not_called()
            self.assertNotIn("Run from Windows", output.getvalue())


if __name__ == "__main__":
    unittest.main()
