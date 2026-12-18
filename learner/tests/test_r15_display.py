"""Production HTTP boundary, no browser permission, real game or settings file."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from learner import launcher_core as core, player
from learner.tests.test_r4_player import request, serving


class DisplayTests(unittest.TestCase):
    def test_config_projection_exact_types(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            def read(**extra):
                (base/"config.json").write_text(json.dumps({"format_version":1, **extra}))
                return core.default_config(base)
            self.assertEqual(read(hud_scale=85, overlay_opacity=100, auto_hide_menus=False),
                             dict(hud_scale=85,overlay_opacity=100,auto_hide_menus=False))
            self.assertEqual(read(hud_scale=101.0, overlay_opacity=59, auto_hide_menus=1), {})
            self.assertEqual(read(hud_scale=116, overlay_opacity=True, auto_hide_menus="on"), {})

    def test_effective_native_config_overrides_stale_portable_values(self):
        exe=Path("TeyvatGuide.exe")
        actual={"auto_hide_menus":False,"overlay_opacity":65,"hud_scale":115}
        with patch.object(player,"discover",return_value=player.Source()), patch.object(core,"default_config",return_value=core.DISPLAY_DEFAULTS), patch.object(core,"locate",return_value=exe), patch.object(player,"child") as read:
            read.return_value=MagicMock(returncode=0,stdout=json.dumps(actual).encode())
            app=player.Player()
            self.assertEqual(app.display,actual)
            read.assert_called_once_with([exe,"--r4-display-status"], timeout=3)
            for raw in (b"",b"[]",b"{}","x"*600,json.dumps(dict(actual,hud_scale=True)),json.dumps(dict(actual,path="private"))):
                read.return_value.stdout=raw.encode() if isinstance(raw,str) else raw
                app.sync_display();self.assertEqual(app.display,actual)

    def test_scoped_atomic_native_call(self):
        with patch.object(player, "discover", return_value=player.Source()), patch.object(core,"default_config",return_value={}):
            app=player.Player()
        exe=Path("TeyvatGuide.exe")
        app.executable=lambda:exe
        rev=app.source.revision
        op={"op":"display-prefs","revision":rev,"overlay_opacity":60,"hud_scale":115,"auto_hide_menus":False}
        with serving(app) as server, patch.object(player,"child",return_value=MagicMock(returncode=0)) as native:
            def send(**values):
                return request(server,{**op, **values})[0]
            for k,bad in {"hud_scale":(84,116,True,90.0,"90"),"overlay_opacity":(59,101,None,"90",90.0),
                          "auto_hide_menus":("on",0,1,None), "revision":("old",), "path":("config.json",)}.items():
                for value in bad:
                    self.assertEqual(send(**{k:value}),400)
            for name in ("hud_scale","overlay_opacity","auto_hide_menus"):
                self.assertEqual(request(server,{k:v for k,v in op.items() if k!=name})[0],400)
            self.assertEqual(request(server,op,Origin="https://foreign.invalid")[0],403)
            self.assertEqual(request(server,op,**{"X-TG-Session":None})[0],403)
            native.assert_not_called()
            self.assertEqual(send(),200)
            native.assert_called_once_with([exe,"--r15-save-display","--overlay-opacity","60","--hud-scale","115",
                                           "--auto-hide-menus","off"], timeout=10)
            self.assertEqual(send(),200);self.assertEqual(native.call_count,1)
            native.return_value.returncode=1
            self.assertEqual(send(**core.DISPLAY_DEFAULTS),400)
            self.assertEqual(app.snapshot()["overlay_opacity"],60)
            saved=app.display.copy()
            app.tools=MagicMock();app.tools.poll.return_value=None
            self.assertEqual(send(**core.DISPLAY_DEFAULTS),400)
            app.tools=None; app.native=MagicMock(); app.native.poll.return_value=None
            self.assertEqual(send(**core.DISPLAY_DEFAULTS),400);self.assertEqual(app.display,saved)
            self.assertEqual(native.call_count,2)
            app.native=None; native.return_value.returncode=0
            self.assertEqual(send(**core.DISPLAY_DEFAULTS),200);self.assertEqual(app.display,core.DISPLAY_DEFAULTS)
