"""R4 local page protocol. No system browser, real capture, network service or progress writes."""
from __future__ import annotations

from contextlib import contextmanager
from http.client import HTTPConnection
import json
from pathlib import Path
import subprocess
import threading
import time
import unittest
from unittest.mock import patch

from learner import player


class MockNative(player.Player):
    """For HTTP boundary tests only. Browser suite exercises native progress using tg-r4-probe."""
    def __init__(self):
        super().__init__(demo=True)
        self.done = set()
        self.route_key = "a"*64
        self.markable = True
        self.commits = 0

    def query(self, op, n=None, *, expected=None):
        if op == "--r4-mark-part":
            if expected != self.route_key:
                raise ValueError("wrong route")
            self.done.add(n)
            self.commits += 1
        obj = {"version":1, "demo":True, "bvid":player.DEMO_BVID}
        if op == "--r4-list-part":
            return {**obj,"number":n,"route_key":self.route_key,
                    "items":[{"id":"p0","ordinal":1,"state":"pending","kind":"chest","sequence":0}]}
        rows = [dict(number=i, available=True, markable=self.markable, total=2, route_key=self.route_key,
                     completed=2 if i in self.done else 0, remaining=0 if i in self.done else 2, skipped=0)
                for i in self.source.rows]
        return {**obj, "parts":rows, "current":1}


@contextmanager
def serving(app):
    with player.LocalServer(app) as srv:
        thread = threading.Thread(target=srv.serve_forever, args=(.05,),daemon=True)
        thread.start()
        try:
            yield srv
        finally:
            srv.shutdown()
            thread.join(timeout=3)


def request(srv, payload=None, url="/api", method="POST", **override):
    headers = {"Origin":srv.origin,"X-TG-Session":srv.token,"Content-Type":"application/json"}
    for k,v in override.items():
        if v is None:
            headers.pop(k,None)
        else:
            headers[k] = v
    conn = HTTPConnection("127.0.0.1", srv.server_port,timeout=4)
    try:
        body = payload if isinstance(payload,bytes) or payload is None else json.dumps(payload).encode()
        conn.request(method,url,body,headers)
        response = conn.getresponse()
        return response.status, dict(response.getheaders()), response.read()
    finally:
        conn.close()


class Safety(unittest.TestCase):
    def test_loopback_session_scope_assets_and_header_guards(self):
        with serving(MockNative()) as s:
            self.assertEqual(s.server_address[0],"127.0.0.1")
            code, headers, page = request(s,url="/",method="GET",Origin=None,**{"X-TG-Session":None})
            self.assertEqual(code,200)
            self.assertNotIn(s.token.encode(),page)
            self.assertEqual(headers.get("Cache-Control"), "no-store")
            self.assertNotIn("Access-Control-Allow-Origin",headers)
            self.assertIn("frame-ancestors 'none'",headers["Content-Security-Policy"])
            for path in ("/api","/../launcher.py","/%2e%2e/config.json","/player.css?redirect=1"):
                self.assertEqual(request(s,url=path,method="GET")[0],404)
            for attack in ({"Origin":None},{"Origin":"null"},{"Origin":"https://example.invalid"},
                           {"Host":"localhost:"+str(s.server_port)},{"Host":"evil.invalid"},
                           {"X-TG-Session":None},{"X-TG-Session":"guessed"},{"Sec-Fetch-Site":"cross-site"}):
                with self.subTest(headers=list(attack)):
                    self.assertEqual(request(s,{"op":"state"},**attack)[0],403)
            self.assertNotEqual(request(s,method="OPTIONS")[0],200)
            self.assertEqual(request(s,{"op":"state"})[0],200)
            self.assertEqual(request(s,{"op":"state"},**{"Content-Type":"text/plain"})[0],400)
            self.assertEqual(request(s,b'{"op":"state","op":"bye"}')[0],400)
            self.assertEqual(request(s,b'{"op":"state","x":NaN}')[0],400)
            self.assertEqual(request(s,b' '*2049)[0],400)

    def test_reject_freeform_argv_and_scope_changes(self):
        app = MockNative()
        with serving(app) as s:
            revision = app.source.revision
            for k in ("path","argv","command","file","source","series"):
                self.assertEqual(request(s,{"op":"import","revision":revision,k:"bad"})[0],400)
            for n in (True,False,"1",1.1,4,-1):
                self.assertEqual(request(s,{"op":"start","revision":revision,"part":n})[0],400)
            self.assertEqual(request(s,{"op":"switch","scope":"real","revision":revision})[0],200)
            self.assertEqual(request(s,{"op":"mark","revision":revision,"confirm":"a","part":1})[0],400)
            self.assertFalse(app.commits)

    def test_unavailable_and_zero_not_counted_as_done(self):
        doc = player.Source().snapshot()
        self.assertEqual(len(doc["parts"]),28)
        self.assertEqual(doc["parts"][0]["label"],"巡猎者木屋")
        self.assertEqual(doc["parts"][-1]["label"],"残香之引后续")
        self.assertFalse(any(p["markable"] or p["available"] or p["total"] for p in doc["parts"]))
        app = MockNative()
        app.markable = False
        with serving(app) as s:
            self.assertEqual(request(s,{"op":"state"})[0],200)
            self.assertEqual(request(s,{"op":"prepare","part":1,"revision":app.source.revision})[0],400)
            self.assertEqual(app.commits,0)

    def test_must_confirm_exact_part_once_after_validated_recheck(self):
        app = MockNative()
        app.action({"op":"state"})
        def act(op, n=1, **extra):
            return app.action({"op":op,"revision":app.source.revision,"part":n,**extra})
        mark = lambda code: act("mark",confirm=code)
        with self.assertRaises(ValueError):
            mark("arbitrary")
        with self.assertRaises(ValueError):
            act("mark",2,confirm=act("prepare")["confirm"])
        token = act("prepare")["confirm"]
        app.route_key = "b"*64
        with self.assertRaises(ValueError):
            mark(token)
        token = act("prepare")["confirm"]
        with patch.object(player.time,"monotonic",return_value=time.monotonic()+120):
            with self.assertRaises(ValueError):
                mark(token)
        self.assertEqual(app.commits,0)
        token = act("prepare")["confirm"]
        self.assertEqual(mark(token)["parts"][0]["completed"],2)
        with self.assertRaises(ValueError):
            mark(token)
        self.assertEqual(app.commits,1)

    def test_cross_scope_and_json_contract(self):
        app = MockNative()
        data = app.query("--r4-status")
        player.read_status(data,app.source)
        with self.assertRaises(ValueError):
            player.read_status({**data,"demo":False},app.source)
        data["parts"][0]["skipped"] = 2
        status, _ = player.read_status(data,app.source)
        self.assertEqual(status[1]["remaining"],2)
        data["parts"][0]["remaining"] = 0
        with self.assertRaises(ValueError):
            player.read_status(data,app.source)
        self.assertRaises(ValueError,player.Source,player.core.demo_series())

    def test_preview_is_standalone_and_launch_arguments_are_fixed(self):
        with patch.object(player.core,"default_config",return_value={"auto_mark_mode":"core","theme":"minimal"}):
            app = player.Player()
        self.assertEqual((app.auto, app.theme),("off","minimal")) # no unscoped legacy mode
        with patch.object(player.core,"need",return_value=Path("/trusted/TeyvatGuide.exe")), \
             patch.object(player.subprocess,"Popen") as create:
            create.return_value.wait.side_effect = subprocess.TimeoutExpired("native",.35)
            create.return_value.poll.return_value = None
            app.action({"op":"preview","revision":app.source.revision})
            self.assertEqual(create.call_args.args[0],["/trusted/TeyvatGuide.exe","--preview-roi"])
            self.assertFalse(create.call_args.kwargs["shell"])
            with self.assertRaises(ValueError):
                app.action({"op":"preview","revision":app.source.revision})
            demo = MockNative()
            demo.action({"op":"state"})
            demo.action({"op":"start","part":2,"revision":demo.source.revision})
            self.assertEqual(create.call_args.args[0][1:5],["--demo","--part","2","--theme"])
            self.assertNotIn("--auto-mark-mode",create.call_args.args[0])
            self.assertNotIn("--map",create.call_args.args[0])

    def test_minimal_snapshot_never_contains_local_directories_or_route_keys(self):
        app = MockNative()
        snap = json.dumps(app.action({"op":"state"}))
        self.assertNotIn(str(player.ROOT),snap)
        self.assertNotIn("route_key",snap)
        self.assertNotIn(".gmap",snap)


if __name__ == "__main__":
    unittest.main()

