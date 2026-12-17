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
                     ["gpu-drm"], ["gpu-drm","--local-xnu","e"*64,"--mirror"],
                     ["gpu-air","--metallib","e"*63], ["linux","--metallib","e"*64],
                     ["tahoe-verify","--metallib","a"*64],["gpu-air","--metallib","../file"],
                     ["gpu-drm","--open-xnu","7","e"*64,"--tcg"],
                     ["installer", "--kc-data"], ["development"], ["attach-installer","--tcg"],
                     ["tahoe", "--mirror"], ["gpu","--mirror"],
                     ["tahoe-save", "--tcg"], ["tahoe-save", "--cpu-percent", "25"],
                     ["tahoe-status","--drivers"], ["tahoe-status","--kc-data"],
                     ["tahoe-status","--trial","trial.abcd/efg"],
                     ["tahoe-verify","--kc-data"], ["tahoe-start","--native-cpu"],
                     ["tahoe-msu","--native-cpu"], ["tahoe-verify","--tcg"],
                     ["tahoe-msu", "--tcg"], ["tahoe-msu", "--kc-data"],
                     ["tahoe-start","--tcg"], ["tahoe-start", "--trial", "trial.aaaaaaa/"],
                     ["tahoe-fork"], ["tahoe-fork", "--checkpoint", "../a"],
                     ["tahoe-fork", "--checkpoint", "checkpoint.abcdefgh", "--tcg"],
                     ["tahoe-save", "--trial", "trial.abc1234/"],
                     ["linux", "--checkpoint", "checkpoint.abc12345"],
                     ["linux", "--trial", "trial.abc12345"],
                     ["linux", "--local-xnu", "a"*63],
                     ["linux", "--local-xnu", "/" + "a"*63],
                     ["linux", "--local-xnu", "a"*64, "--open-xnu", "1", "a"*64],
                     ["development", "--local-xnu", "a"*64, "--tcg"],
                     ["tahoe-start", "--local-xnu", "a"*64],
                     ["check", "--local-xnu", "a"*64, "--kc-data"],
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

    def test_routes_and_privileges(self):
        digest="f"*64
        for args,expected in (
                (["tahoe-verify","--trial","trial.abc12345","--native-cpu"],
                 ["/usr/bin/env","RX_NATIVE_CPU=1","RX_TRIAL=trial.abc12345",
                  "/bin/bash","tools/wsl-lab.sh","tahoe-verify","kvm","fixture"]),
                (["tahoe-status","--trial","trial.abc12345"],
                 ["/usr/bin/env","RX_TRIAL=trial.abc12345","/bin/bash","tools/wsl-lab.sh","tahoe-status","kvm","fixture"]),
                (["check","--local-xnu",digest,"--drivers","--mirror"],
                 ["/usr/bin/env","RX_MIRROR=1","RX_DRIVERS=1","/bin/bash","tools/wsl-lab.sh","check","kvm","local",digest])):
            with self.subTest(mode=args[0]),patch.object(sys,"argv",["run_wsl"]+args), \
                    patch.object(run_wsl.os,"name","nt"), \
                    patch.object(run_wsl,"probe",side_effect=["1000","1000","992","kvm:x:992:"]) as probe, \
                    patch.object(run_wsl.subprocess,"run") as runner:
                runner.return_value.returncode=0
                self.assertEqual(run_wsl.main(),0)
                self.assertEqual(runner.call_args.args[0],run_wsl.WSL+["--exec"]+expected)
                self.assertEqual(probe.call_count,2 if args[0]=="tahoe-status" else 4)


if __name__ == "__main__":
    unittest.main()
