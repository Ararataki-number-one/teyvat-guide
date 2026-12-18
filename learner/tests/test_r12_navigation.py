"""The scoped loopback setting never grants an arbitrary CLI, file, or progress write."""
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch
from learner import player
from learner.tests.test_r4_player import request, serving


class NavigationModeTests(unittest.TestCase):
    def setUp(self):
        self.source=player.Source()
        self.enterContext(patch.object(player,"discover",return_value=self.source))
        self.enterContext(patch.object(player.core,"default_config",return_value={}))
        self.app=player.Player()
        self.app.executable=MagicMock(return_value=Path("TeyvatGuide.exe"))

    def test_legacy_migration(self):
        for old, expected in (("auto", "up_graph"), ("gps", "terrain_guess"), ("video", "video"), ("other", "up_graph"), (None, "up_graph")):
            self.assertEqual(player.core.canonical_nav(old), expected)
        self.assertEqual(player.core.NAVIGATION_MODES, ("up_graph", "video", "terrain_guess"))

    def test_scoped_navigation_mode(self):
        self.assertEqual(self.app.snapshot()["navigation_mode"],"up_graph")
        op={"op":"navigation-mode","revision":self.source.revision,"navigation_mode":"terrain_guess"}
        with serving(self.app) as server, patch.object(player,"child",return_value=MagicMock(returncode=0)) as native:
            for bad in ("x","--config",False,["chest"],None):
                self.assertEqual(request(server,{**op,"navigation_mode":bad})[0],400)
            self.assertEqual(request(server,{**op,"path":"config.json"})[0],400)
            self.assertEqual(request(server,{**op,"revision":"stale"})[0],400)
            self.assertEqual(request(server,op,Origin="https://foreign.invalid")[0],403)
            self.assertEqual(request(server,op,**{"X-TG-Session":None})[0],403)
            native.assert_not_called()
            self.assertEqual(request(server,op)[0],200)
            native.assert_called_once_with([Path("TeyvatGuide.exe"),"--r12-save-navigation","terrain_guess"],timeout=10)
            self.assertEqual(self.app.navigation_mode,"terrain_guess")
            native.return_value.returncode=1
            self.assertEqual(request(server,{**op,"navigation_mode":"video"})[0],400)
            self.assertEqual(self.app.navigation_mode,"terrain_guess")
            self.app.native=MagicMock();self.app.native.poll.return_value=None
            self.assertEqual(request(server,{**op,"navigation_mode":"video"})[0],400)
            self.assertEqual(native.call_count,2)
