"""tools/agent_install.py on fake memory sticks (temporary folders). No card or PSP needed."""
import os
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import agent_install as AI  # noqa: E402

LINE = "ms0:/seplugins/psp-nou/pnou_agent.prx 1"


class Install(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.card = os.path.join(self.tmp.name, "card")
        self.build = os.path.join(self.tmp.name, "build")
        os.makedirs(os.path.join(self.card, "PSP", "GAME", "PSPLINK"))
        os.makedirs(os.path.join(self.card, "SEPLUGINS"))  # upper case, as the PSP format made it
        os.makedirs(os.path.join(self.build, "psp", "PNOURUN"))
        self.write(os.path.join(self.build, "psp", "pnou_agent.prx"), b"agent")
        self.write(os.path.join(self.build, "psp", "PNOURUN", "EBOOT.PBP"), b"runner")

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, path, data):
        with open(path, "wb") as f:
            f.write(data)

    def read(self, *parts):
        with open(os.path.join(self.card, *parts), "rb") as f:
            return f.read()

    def test_pro_fresh(self):
        AI.run(self.card, self.build)
        self.assertEqual(self.read("SEPLUGINS", "psp-nou", "pnou_agent.prx"), b"agent")
        self.assertEqual(self.read("PSP", "GAME", "PNOURUN", "EBOOT.PBP"), b"runner")
        self.assertEqual(self.read("SEPLUGINS", "vsh.txt"), (LINE + "\n").encode())
        self.assertEqual(self.read("SEPLUGINS", "game.txt"), (LINE + "\n").encode())
        self.assertFalse(os.path.exists(os.path.join(self.card, "seplugins")))  # no second folder

    def test_pro_keeps_other_lines_and_crlf(self):
        self.write(os.path.join(self.card, "SEPLUGINS", "vsh.txt"), b"ms0:/seplugins/other.prx 1\r\nms0:/seplugins/x.prx 0")
        AI.run(self.card, self.build)
        want = b"ms0:/seplugins/other.prx 1\r\nms0:/seplugins/x.prx 0\r\n" + LINE.encode() + b"\r\n"
        self.assertEqual(self.read("SEPLUGINS", "vsh.txt"), want)
        self.assertEqual(self.read("SEPLUGINS", "vsh.txt.pnou-bak"), b"ms0:/seplugins/other.prx 1\r\nms0:/seplugins/x.prx 0")
        actions = AI.run(self.card, self.build)  # again: no change
        self.assertTrue(all(a.startswith(("unchanged", "CFW")) for a in actions), actions)
        self.assertEqual(self.read("SEPLUGINS", "vsh.txt"), want)

    def test_pro_replaces_a_disabled_line(self):
        self.write(os.path.join(self.card, "SEPLUGINS", "game.txt"), b"ms0:/seplugins/psp-nou/pnou_agent.prx 0\n")
        AI.run(self.card, self.build)
        self.assertEqual(self.read("SEPLUGINS", "game.txt"), (LINE + "\n").encode())

    def test_uninstall(self):
        self.write(os.path.join(self.card, "SEPLUGINS", "vsh.txt"), b"ms0:/seplugins/other.prx 1\n")
        AI.run(self.card, self.build)
        AI.run(self.card, self.build, uninstall=True)
        self.assertEqual(self.read("SEPLUGINS", "vsh.txt"), b"ms0:/seplugins/other.prx 1\n")
        self.assertEqual(self.read("SEPLUGINS", "game.txt"), b"")
        self.assertTrue(os.path.exists(os.path.join(self.card, "SEPLUGINS", "psp-nou", "pnou_agent.prx")))

    def test_no_game(self):
        AI.run(self.card, self.build, game=False)
        self.assertFalse(os.path.exists(os.path.join(self.card, "SEPLUGINS", "game.txt")))

    def test_ark(self):
        self.write(os.path.join(self.card, "SEPLUGINS", "PLUGINS.TXT"), b"game, ms0:/seplugins/cheat.prx, on\n")
        actions = AI.run(self.card, self.build)
        self.assertIn("CFW plugin format: ARK", actions)
        self.assertEqual(self.read("SEPLUGINS", "PLUGINS.TXT"),
                         b"game, ms0:/seplugins/cheat.prx, on\nvsh, ms0:/seplugins/psp-nou/pnou_agent.prx, on\n"
                         b"game, ms0:/seplugins/psp-nou/pnou_agent.prx, on\n")
        self.assertFalse(os.path.exists(os.path.join(self.card, "SEPLUGINS", "vsh.txt")))

    def test_dry_run_writes_nothing(self):
        actions = AI.run(self.card, self.build, dry_run=True)
        self.assertTrue(any(a.startswith("would copy") for a in actions))
        self.assertEqual(os.listdir(os.path.join(self.card, "SEPLUGINS")), [])

    def test_not_a_card(self):
        with self.assertRaises(AI.Fail):
            AI.run(self.tmp.name, self.build)

    def test_missing_build(self):
        os.unlink(os.path.join(self.build, "psp", "pnou_agent.prx"))
        with self.assertRaises(AI.Fail):
            AI.run(self.card, self.build)


if __name__ == "__main__":
    unittest.main()
