"""R19 loopback UI projection. No external URL is visited; no game/Windows process starts."""
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from learner import launcher_core as core, player
from learner.tests.test_r4_player import request, serving


class R19Launcher(unittest.TestCase):
    def setUp(self):
        self.src = player.Source()
        self.enterContext(patch.object(player, "discover", return_value=self.src))
        self.enterContext(patch.object(core, "locate", return_value=None))
        self.cfg = self.enterContext(patch.object(core, "default_config", return_value={}))
        self.app = player.Player()
        self.exe = Path("TeyvatGuide.exe")
        self.app.executable = lambda: self.exe

    def test_pin_http_200_mime_exact_and_invalid_dimension(self):
        expected = {f"pin_{x}.png" for x in (
            "chest", "oculus", "investigate", "wingdrop", "button", "blueprint", "mora", "spincrystal", "teleport")}
        self.assertEqual(set(player.PIN_ASSETS), expected)
        self.assertLessEqual(expected, set(player.PNG_ASSETS))
        with serving(self.app) as srv:
            for pin in sorted(expected):
                status, headers, data = request(srv, url="/"+pin, method="GET")
                self.assertEqual((status, headers["Content-Type"]), (200, "image/png"))
                self.assertEqual(headers["X-DNS-Prefetch-Control"], "off")
                self.assertEqual(data, (player.ROOT/"assets"/"map_icons"/pin).read_bytes())
                self.assertEqual(data[16:26], bytes.fromhex("00000040000000400806"))
            self.assertEqual(request(srv, url="/pin_other.png", method="GET")[0], 404)
        with tempfile.TemporaryDirectory() as d:
            shutil.copytree(player.ASSET_DIR, Path(d)/"ui")
            icon = Path(d)/"ui"/"pin_chest.png"
            icon.write_bytes(icon.read_bytes()[:19] + b"\x20" + icon.read_bytes()[20:])
            with patch.object(player, "ASSET_DIR", icon.parent), self.assertRaises(ValueError):
                player.check_assets()

    def test_bilibili_url_canonical_rejects_injection_and_invalid_part(self):
        good = player.BVID
        for n in (1,2,29,256):
            self.assertEqual(player.part_video_url(good,n),f"https://www.bilibili.com/video/{good}?p={n}")
        for v in (None, 12, "", "bv"+good[2:], good+"\n", good+"?p=8", good+"/", "https://b23.tv/x",
                  "https://www.bilibili.com/video/"+good, "BV！"+good[3:], good[:-1], good+"a", player.DEMO_BVID):
            self.assertIsNone(player.part_video_url(v,2))
        for n in (None,True,False,0,-1,257,2.0,"2","2&x","02"):
            self.assertIsNone(player.part_video_url(good,n))
        self.assertIsNone(player.part_video_url(good,2,demo=True))
        for row in self.src.snapshot()["parts"]:
            self.assertEqual(row["video_url"], player.part_video_url(good,row["number"]))
        self.src.demo = True
        self.assertTrue(all(p["video_url"] is None for p in self.src.snapshot()["parts"]))

    def test_display_native_roundtrip_update_legacy_preserve_and_rollback(self):
        defaults = core.DISPLAY_DEFAULTS
        self.assertEqual(self.app.visibility, {"allow_capture":False, "show_part_chain":True})
        fields = {"op":"display-prefs","revision":self.src.revision,**defaults}
        with serving(self.app) as srv, patch.object(player, "child", return_value=MagicMock(returncode=0)) as write:
            for key in core.GUIDE_VISIBILITY_DEFAULTS:
                for wrong in (1, 0, None, "off", []):
                    self.assertEqual(request(srv, {**fields,key:wrong})[0],400)
            write.assert_not_called()
            code, _, data = request(srv, {**fields,"show_part_chain":False,"allow_capture":True})
            self.assertEqual(code,200)
            self.assertIs(json.loads(data)["allow_capture"],True)
            self.assertIs(json.loads(data)["show_part_chain"],False)
            write.assert_called_once_with([self.exe,"--r15-save-display","--overlay-opacity","95","--hud-scale","100",
                       "--auto-hide-menus","on","--show-part-chain","off","--capture-visible","on"],timeout=10)
            write.return_value.returncode = 1
            self.assertEqual(request(srv,{**fields,"show_part_chain":True})[0],400)
            self.assertIs(self.app.visibility["show_part_chain"],False)
            write.return_value.returncode = 0
            self.assertEqual(request(srv,{**fields,"hud_scale":101})[0],200)
            command = write.call_args.args[0]
            self.assertNotIn("--capture-visible",command)
            self.assertNotIn("--show-part-chain",command)
            self.assertEqual(self.app.visibility,{"allow_capture":True,"show_part_chain":False})
            self.assertEqual(request(srv,{**fields,"revision":"old","allow_capture":False})[0],400)
        committed = {**defaults,"allow_capture":True,"show_part_chain":False}
        with patch.object(core,"locate",return_value=self.exe), patch.object(player,"child") as read:
            read.return_value = MagicMock(returncode=0,stdout=json.dumps(committed).encode())
            again = player.Player()
            self.assertEqual(again.visibility,self.app.visibility)
            read.return_value.stdout = json.dumps(dict(committed,allow_capture="on",show_part_chain=True)).encode()
            again.sync_display()
            self.assertEqual(again.visibility,self.app.visibility)

    def test_positive_only_launch_flag_default_and_enabled(self):
        with patch.object(self.src,"args",return_value=["--series","mock.json"]), patch.object(player.subprocess,"Popen") as popen:
            native = popen.return_value
            native.wait.side_effect = subprocess.TimeoutExpired("mock",.35)
            native.poll.return_value = None
            for enabled in (False,True,False):
                self.app.visibility["allow_capture"] = enabled
                self.app.start(2)
                args = popen.call_args.args[0]
                self.assertEqual(args.count("--allow-capture"), int(enabled))
                self.assertNotIn("--capture-visible",args)
                self.assertFalse(popen.call_args.kwargs["shell"])
                self.app.clear_launch()
