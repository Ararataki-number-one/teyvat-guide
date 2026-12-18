"""Public loopback entry point, progress isolation and HUD label font portability."""
import json
from pathlib import Path
import re
import unittest
from unittest.mock import MagicMock, patch

from learner import player
from learner.tests.test_r4_player import request, serving


class R10Player(unittest.TestCase):
    def test_loopback_preference(self):
        with patch.object(player.core, "default_config", return_value={}), patch.object(player, "discover", return_value=player.Source()):
            app = player.Player()
        app.executable = MagicMock(return_value=Path("TeyvatGuide.exe"))
        data={"op":"hide-completed","hide_completed":True,"revision":app.source.revision}
        with serving(app) as server, patch.object(player, "child", return_value=MagicMock(returncode=0)) as native:
            code,_,html=request(server,url="/",method="GET")
            self.assertEqual(code,200)
            for ident in (b'id="hide_completed"',b'id="officialProgress"'):
                self.assertIn(ident,html)
            for bad in ("off", 1, None, [], {"foo":1}):
                self.assertEqual(request(server,{**data,"hide_completed":bad})[0],400)
            self.assertEqual(request(server,{**data,"revision":"old"})[0],400)
            self.assertEqual(request(server,{**data,"file":"config.json"})[0],400)
            self.assertEqual(request(server,data,Origin="https://foreign.invalid")[0],403)
            native.assert_not_called()
            code,_,out=request(server,data); self.assertEqual(code,200)
            self.assertIs(json.loads(out)["hide_completed"],True)
            native.assert_called_once_with([Path("TeyvatGuide.exe"),"--r8-save-prefs","--hide-completed","on"],timeout=10)
            native.return_value.returncode=1
            self.assertEqual(request(server,{**data,"hide_completed":False})[0],400)
            self.assertTrue(app.hide_completed)
            app.native=MagicMock();app.native.poll.return_value=None
            self.assertEqual(request(server,{**data,"hide_completed":False})[0],400)
            self.assertEqual(native.call_count,2)

    def test_status_is_separate_and_atlas_bound(self):
        s=player.Source();s.doc={**s.doc,"map_sha256":"9"*64}
        obj={"map_sha256":"9"*64,"official_total":725,"official_completed":2,
             "official_completed_ids":[133,580]}
        self.assertEqual(player.official_counts(obj,s),{"completed":2,"total":725})
        for bad in ({"map_sha256":"a"*64},{"official_total":True},{"official_completed_ids":[133,133]},
                    {"official_completed":0},{"official_invalid":True},{"official_completed_ids":[1,"2"]}):
            self.assertIsNone(player.official_counts({**obj,**bad},s))
        self.assertIsNone(player.official_counts({},s))  # legacy native, unknown (not a fake 0/725)
        s.demo=True
        self.assertIsNone(player.official_counts(obj,s))

    def test_native_hud_labels_are_bmp(self):
        root=Path(__file__).resolve().parents[2]
        # Check actual UTF-8 source in addition to escaped UTF-16/UTF-32 forms;
        # Linux wchar_t alone cannot reveal pairs emitted on Windows.
        files=[*(root/"runtime"/"overlay").glob("*.hpp"),root/"runtime/overlay/overlay_win.cpp",
               root/"runtime/app/main_win.cpp",root/"runtime/app/guide_health.hpp",root/"runtime/kinds.hpp"]
        for f in files:
            source=f.read_text(encoding="utf-8")
            self.assertFalse(any(ord(ch)>0xffff for ch in source),f.name)
            for match in re.finditer(r"\\(?:U([0-9a-fA-F]{8})|u([0-9a-fA-F]{4})|x([0-9a-fA-F]+))",source):
                code=int(next(n for n in match.groups() if n),16)
                self.assertFalse(code>0xffff or 0xd800<=code<=0xdfff,f.name)
