"""Official-pin preference and explicit elevation boundary, without Windows."""
from pathlib import Path
import json
import unittest
from unittest.mock import MagicMock, patch

from learner import player
from learner.native_elevation import windows_arguments
from learner.tests.test_r4_player import request, serving


class OverlayLauncher(unittest.TestCase):
    def setUp(self):
        self.source = player.Source()
        self.enterContext(patch.object(player, "discover", return_value=self.source))
        self.enterContext(patch.object(player.core, "default_config", return_value={}))
        self.app = player.Player()
        self.app.executable = MagicMock(return_value=Path("TeyvatGuide.exe"))

    def official(self, v):
        return self.app.action({"op":"official-pins", "revision":self.source.revision,
                                "show_official_pins":v})

    def test_default_toggle_uses_native_only(self):
        self.assertTrue(self.app.snapshot()["show_official_pins"])
        with patch.object(player, "child", return_value=MagicMock(returncode=0)) as native:
            self.assertFalse(self.official(False)["show_official_pins"])
            native.assert_called_once_with([Path("TeyvatGuide.exe"), "--r8-save-prefs",
                                            "--show-official-pins", "off"], timeout=10)
            self.assertFalse(self.official(False)["show_official_pins"])
            self.assertEqual(native.call_count, 1)
            native.return_value.returncode = 9
            with self.assertRaises(ValueError):
                self.official(True)
            self.assertFalse(self.app.snapshot()["show_official_pins"])

    def test_validation_never_discards_running(self):
        with patch.object(player, "child") as native:
            for value in (1,"off",None):
                with self.subTest(value=value), self.assertRaises(ValueError):
                    self.official(value)
            self.app.native=MagicMock()
            self.app.native.poll.return_value=None
            with self.assertRaises(ValueError):
                self.official(False)
            native.assert_not_called()

    def test_elevation_is_distinct_from_normal_launch(self):
        self.source.status[2] = {"available": True}
        with patch.object(self.app, "start") as start:
            for op in ("start", "start-elevated"):
                self.app.action(dict(op=op, revision=self.source.revision, part=2))
            self.assertEqual(start.call_args_list[0].kwargs,{})
            self.assertEqual(start.call_args_list[1].kwargs,{"elevated":True})
        with patch.object(player, "os", wraps=player.os) as sys:
            sys.name = "posix"
            with patch.object(player, "launch_elevated") as shell:
                with self.assertRaises(ValueError):
                    self.app.start(2, elevated=True)
                shell.assert_not_called()

    def test_loopback_settings_and_elevation_guards(self):
        rev=self.source.revision
        self.source.status[2]={"available":True}
        with serving(self.app) as server, \
             patch.object(player, "child", return_value=MagicMock(returncode=0)) as native, \
             patch.object(self.app, "start") as start:
            code, _, html=request(server,url="/",method="GET")
            self.assertEqual(code,200)
            self.assertIn(b'id="show_official_pins"',html)
            self.assertIn(b'id="startElevated"',html)
            setting={"op":"official-pins","revision":rev,"show_official_pins":False}
            launch={"op":"start-elevated","revision":rev,"part":2}
            self.assertEqual(request(server,setting,Origin="https://foreign.invalid")[0],403)
            self.assertEqual(request(server,{**setting,"revision":"stale"})[0],400)
            self.assertEqual(request(server,launch,**{"X-TG-Session":None})[0],403)
            self.assertEqual(request(server,{**launch,"argv":["--open"]})[0],400)
            native.assert_not_called();start.assert_not_called()
            code, _, state=request(server,setting)
            self.assertEqual(code,200)
            self.assertFalse(json.loads(state)["show_official_pins"])
            self.assertEqual(request(server,launch)[0],200)
            start.assert_called_once_with(2,elevated=True)

    def test_windows_argument_quoting(self):
        self.assertEqual(windows_arguments(["--series", "C:\\带 空格\\series.json",
                                           "a b\\", 'embedded"x', r'& echo not-a-shell']),
                         '--series "C:\\带 空格\\series.json" "a b\\\\" embedded\\"x "& echo not-a-shell"')
        for bad in ("embedded\0nul","a"*30001):
            with self.assertRaises(ValueError):
                windows_arguments([bad])
        self.assertEqual(windows_arguments([""]),'""')

    def test_cancel_does_not_fall_back_to_normal_launch(self):
        self.source.args = MagicMock(return_value=["--series","测试 路线.json"])
        self.app.make_stop = MagicMock(return_value=None)
        with patch.object(player, "os", wraps=player.os) as sys, \
             patch.object(player, "launch_elevated", side_effect=ValueError("UAC cancelled")) as elevated, \
             patch.object(player.subprocess, "Popen") as normal:
            sys.name="nt"
            with self.assertRaisesRegex(ValueError, "cancelled"):
                self.app.start(2, elevated=True)
            normal.assert_not_called()
            elevated.assert_called_once()
            self.assertIsNone(self.app.native)


if __name__=="__main__":
    unittest.main()
