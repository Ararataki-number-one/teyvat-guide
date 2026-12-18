"""Local R11 protocol, assets, explicit native preferences and destructive confirmation."""
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from learner import player
from learner.tests.test_r4_player import request, serving


real_default_config = player.core.default_config
TOTALS = {"chest":407, "oculus":145, "wingdrop":42, "mora":113, "spincrystal":18}


class R11Player(unittest.TestCase):
    def setUp(self):
        self.source = player.Source()
        self.source.doc = {**self.source.doc, "map_sha256":player.SNEZH_SHA}
        self.enterContext(patch.object(player, "discover", return_value=self.source))
        self.prefs = self.enterContext(patch.object(player.core, "default_config", return_value={}))
        self.app = player.Player()
        self.app.executable = MagicMock(return_value=Path("TeyvatGuide.exe"))

    def native(self):
        payload = {"version":1, "bvid":player.BVID, "demo":False, "map_sha256":player.SNEZH_SHA, "current":2,
                   "parts":[dict(number=p["part"], available=False, total=0, completed=0, skipped=0,
                                 remaining=0) for p in self.source.doc["parts"]],
                   "official_revision":"a"*64, "official_total":725, "official_completed":1,
                   "official_completed_ids":[107686],
                   "official_categories":{k:dict(total=v, completed=int(k=="chest"), remaining=v-int(k=="chest"))
                                          for k,v in TOTALS.items()}}
        return payload

    def test_png_allowlist_served_and_bounded(self):
        with serving(self.app) as srv:
            for name in player.PNG_ASSETS:
                code, headers, body = request(srv,url="/"+name,method="GET")
                self.assertEqual((code, headers["Content-Type"]), (200, "image/png"))
                self.assertEqual(body[:8], b"\x89PNG\r\n\x1a\n")
                self.assertEqual(body, (player.ASSET_DIR/name).read_bytes())
                self.assertLessEqual(len(body), 512 << 10)
            self.assertEqual(request(srv,url="/itto_hero_hud.png",method="GET")[0],404)
        with self.assertRaises(TypeError):
            player.ASSETS["/evil.png"] = ("evil.png", "image/png")
        with tempfile.TemporaryDirectory() as d:
            new = Path(d)
            for f, _ in player.ASSETS.values():
                shutil.copy2(player.ASSET_DIR/f,new/f)
            name = new/"itto_hero.png"
            with patch.object(player, "ASSET_DIR",new):
                player.check_assets()
                name.write_bytes(bytes((512<<10)+1))
                with self.assertRaises(ValueError): player.check_assets()
                if hasattr(Path, "symlink_to"):
                    name.unlink()
                    try: name.symlink_to(new/"onikabuto.png")
                    except OSError: return  # Windows without permission to create symlinks
                    with self.assertRaises(ValueError): player.check_assets()

    def test_counters_are_scoped_and_checked(self):
        obj = self.native()
        player.read_status(obj,self.source)
        p = self.source.snapshot()["official_progress"]
        self.assertEqual((p["total"],p["completed"]), (725,1))
        self.assertEqual(p["categories"], obj["official_categories"])
        self.assertNotIn("official_revision",self.source.snapshot())
        for bad in ({"chest": dict(total=725,remaining=725,completed=1)},
                    {"chest":dict(total=725,remaining=724,completed=True)},
                    {"x<script>":dict(total=725,remaining=724,completed=1)}, []):
            self.assertIsNone(player.official_counts({**obj,"official_categories":bad},self.source))
        future = {"future_jewel":{"total":725,"completed":1,"remaining":724}}
        self.assertEqual(player.official_counts({**obj,"official_categories":future},self.source)["categories"],future)
        self.source.demo = True
        self.assertIsNone(player.official_counts(obj,self.source))

    def test_prepare_confirm_single_use_stale_changed_running_origin(self):
        obj = self.native()
        self.source.series = Path("series.json")
        self.app.query = MagicMock(return_value=obj)
        rev = self.source.revision
        with serving(self.app) as srv:
            def api(op, **fields):
                return request(srv, {"op":op, "revision":rev, **fields})
            def prep():
                status, _, data = api("prepare-official-reset")
                self.assertEqual(status,200,data)
                return json.loads(data)["confirm"]
            reset = "reset_official"
            self.assertEqual(api(reset,confirm="guessed")[0],400)
            self.assertEqual(api("reset-official")[0],400)
            self.assertEqual(api("prepare-official-reset",path="x")[0],400)
            for headers in ({"Origin":"https://invalid.test"},{"Host":"untrusted"},
                            {"X-TG-Session":None}):
                self.assertEqual(request(srv,{"op":"prepare-official-reset","revision":rev},**headers)[0],403)
            self.app.query.assert_not_called()
            code = prep()
            self.assertEqual(api(reset,confirm=code,revision="old")[0],400)
            obj["official_revision"]="b"*64
            self.assertEqual(api(reset,confirm=code)[0],400)
            code = prep()
            with patch.object(player.time, "monotonic",return_value=10**14):
                self.assertEqual(api(reset,confirm=code)[0],400)
            code = prep()
            self.app.native = MagicMock()
            self.app.native.poll.return_value = None
            self.assertEqual(api(reset,confirm=code)[0],400)
            self.app.native = None
            self.assertEqual(api(reset,confirm=code)[0],400)
            code = prep()
            def simulate(op, *args, **kwargs):
                if op == "--r4-status": return obj
                self.assertEqual(op,"--r11-reset-official")
                self.assertEqual(kwargs["item"],("--expect-map",player.SNEZH_SHA,"--expect-bvid",player.BVID,
                                                  "--expect-official-revision","b"*64))
                obj.update(official_completed=0,official_revision="c"*64,official_completed_ids=[],
                           reset_official=True, cleared=1)
                obj["official_categories"]["chest"].update(completed=0,remaining=407)
                return obj
            self.app.query.side_effect = simulate
            status, _, data = api(reset,confirm=code)
            self.assertEqual(status,200,data)
            self.assertFalse(json.loads(data)["can_reset_official"])
            self.assertEqual(api(reset,confirm=code)[0],400)
            self.assertEqual(api("prepare-official-reset")[0],400)
            self.assertEqual([c.args[0] for c in self.app.query.call_args_list].count("--r11-reset-official"), 1)

    def test_sound_kwarg_restore_save_forward_and_native_tray_reread(self):
        self.assertTrue(self.app.snapshot()["sound_cue"])
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/"config.json"
            p.write_text('{"format_version":1,"sound_cue":false}')
            self.assertIs(real_default_config(Path(d))["sound_cue"],False)
            p.write_text('{"format_version":1,"sound_cue":"false"}')
            self.assertNotIn("sound_cue",real_default_config(Path(d)))
        payload=dict(op="sound-cue",revision=self.source.revision,sound_cue=False)
        with serving(self.app) as srv, patch.object(player,"child",return_value=MagicMock(returncode=0)) as native:
            for bad in (0, "off", [], None):
                self.assertEqual(request(srv,{**payload,"sound_cue":bad})[0],400)
            native.assert_not_called()
            code, _, obj = request(srv,payload)
            self.assertEqual(code,200)
            self.assertFalse(json.loads(obj)["sound_cue"])
            native.assert_called_once_with([Path("TeyvatGuide.exe"),"--r8-save-prefs","--sound-cue","off"],timeout=10)
        with patch.object(self.source, "args",return_value=["--series","series.json"]), patch.object(
                player.subprocess,"Popen") as popen:
            proc = popen.return_value
            proc.wait.side_effect = subprocess.TimeoutExpired("native",.35)
            proc.poll.return_value = None
            self.app.start(2)
            command = popen.call_args.args[0]
            self.assertEqual(command[command.index("--sound-cue")+1],"off")
            self.prefs.return_value = {"sound_cue":True}
            proc.poll.return_value = proc.returncode = 0
            self.assertFalse(self.app.running())
            self.assertTrue(self.app.snapshot()["sound_cue"])
