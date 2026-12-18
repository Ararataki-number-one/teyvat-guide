"""The scoped loopback setting never grants an arbitrary CLI, file, or progress write."""
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch
from learner import player
from learner.tests.test_r4_player import request, serving


class MarkerFilterTests(unittest.TestCase):
    def setUp(self):
        self.source=player.Source()
        self.enterContext(patch.object(player,"discover",return_value=self.source))
        self.enterContext(patch.object(player.core,"default_config",return_value={}))
        self.app=player.Player()
        self.app.executable=MagicMock(return_value=Path("TeyvatGuide.exe"))

    def test_scoped_filter(self):
        self.assertEqual(self.app.snapshot()["marker_filter"],"all")
        op={"op":"marker-filter","revision":self.source.revision,"marker_filter":"oculus"}
        with serving(self.app) as server, patch.object(player,"child",return_value=MagicMock(returncode=0)) as native:
            for bad in ("x","--config",False,["chest"],None):
                self.assertEqual(request(server,{**op,"marker_filter":bad})[0],400)
            self.assertEqual(request(server,{**op,"path":"config.json"})[0],400)
            self.assertEqual(request(server,{**op,"revision":"stale"})[0],400)
            self.assertEqual(request(server,op,Origin="https://foreign.invalid")[0],403)
            self.assertEqual(request(server,op,**{"X-TG-Session":None})[0],403)
            native.assert_not_called()
            self.assertEqual(request(server,op)[0],200)
            native.assert_called_once_with([Path("TeyvatGuide.exe"),"--r9-save-filter","oculus"],timeout=10)
            self.assertEqual(self.app.marker_filter,"oculus")
            native.return_value.returncode=1
            self.assertEqual(request(server,{**op,"marker_filter":"mora"})[0],400)
            self.assertEqual(self.app.marker_filter,"oculus")
            self.app.native=MagicMock();self.app.native.poll.return_value=None
            self.assertEqual(request(server,{**op,"marker_filter":"mora"})[0],400)
            self.assertEqual(native.call_count,2)
