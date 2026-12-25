"""tools/port_setup.py, behind the Transplant Mac app: what it finds in a game folder, the .args files it writes, and that
the game folder stays as it is. Needs capstone, no Xcode."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build as daisy_build  # noqa: E402
import build_ios  # noqa: E402
import port_setup  # noqa: E402

try:
    import capstone  # noqa: F401
except ImportError:
    capstone = None
LOADER32 = ROOT / "tests" / "ipados" / "data" / "loader-test.exe"
PROBE64 = ROOT / "tests" / "ipados64" / "data" / "probe64.exe"


def tiny(path, *needs):
    subprocess.run([sys.executable, "-B", str(ROOT / "tests" / "ios" / "tiny_dll.py"), "--32", str(path), *needs], check=True)


def settings(folder, **changes):
    return {"folder": str(folder), "exe": "loader-test.exe", "title": "Probe: One", "bits": 32, "files": ["b.dll", "a.dll"],
            "steam": "none", "steam_app_id": 0, "launch": "", "touch": "xinput", "menu_escape": False,
            "external_data": True, **changes}


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name).resolve()
        self.game = self.tmp / "Game"
        self.game.mkdir()
        shutil.copy(LOADER32, self.game)
        daisy_build.lib_index.cache_clear()

    def snapshot(self):
        return {p.relative_to(self.game).as_posix(): (p.stat().st_mtime_ns, p.read_bytes() if p.is_file() else None)
                for p in self.game.rglob("*")}


@unittest.skipUnless(capstone, "needs capstone")
class ScanTest(Case):
    def groups(self, found):
        return {g["id"]: {f["name"]: f["on"] for f in g["files"]} for g in found["groups"]}

    def test_groups_and_steam(self):
        for name in ("engine.dll", "libcef.dll", "crashhandler.dll", "steam_api.dll", "steamclient.dll", "d3d9.dll", "mssmp3.asi"):
            tiny(self.game / name)
        with open(self.game / "engine.dll", "ab") as f:
            f.write(b"\0*.asi\0")
        before = self.snapshot()
        found = port_setup.scan(self.game)
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(self.groups(found), {
            "game": {"engine.dll": True, "d3d9.dll": True}, "sound": {"mssmp3.asi": True},
            "browser": {"libcef.dll": False}, "tools": {"crashhandler.dll": False}})
        own = {f["name"]: f["own"] for g in found["groups"] for f in g["files"]}
        self.assertTrue(own["d3d9.dll"])        # runtime/ answers for it before a translated one
        self.assertFalse(own["engine.dll"])
        self.assertEqual({f["name"]: f["on"] for f in found["steam"]["files"]}, {"steam_api.dll": True, "steamclient.dll": False})
        self.assertEqual(set(found["steam"]["choices"].values()), {""})

    def test_no_steam_file_no_choice(self):
        found = port_setup.scan(self.game)
        self.assertIn("no steam_api.dll", found["steam"]["choices"]["game"])
        self.assertEqual(found["suggested"]["steam"], "none")

    def test_asi_only_beside_a_program_that_loads_them(self):
        tiny(self.game / "mod.asi")
        self.assertEqual(self.groups(port_setup.scan(self.game)), {})

    def test_64_bit(self):
        shutil.copy(PROBE64, self.game)
        found = port_setup.scan(self.game, PROBE64.name)
        self.assertEqual((found["bits"], found["groups"]), (64, []))
        self.assertTrue(found["steam"]["choices"]["account"] and found["steam"]["choices"]["game"])
        self.assertEqual(found["steam"]["choices"]["none"], "")

    def test_no_program(self):
        (self.game / "loader-test.exe").unlink()
        with self.assertRaisesRegex(SystemExit, "No Windows program"):
            port_setup.scan(self.game)

    def test_launcher_goes_after_the_game(self):
        rows = [{"exe": "Fun Launcher.exe", "why": "windowed, 1 MB"}, {"exe": "fun.exe", "why": "windowed, 2 MB"}]
        real, port_setup.intake = port_setup.intake, lambda *a: (0, json.dumps({"candidates": rows}), "")
        self.addCleanup(setattr, port_setup, "intake", real)
        self.assertEqual([r["exe"] for r in port_setup.programs(self.game)], ["fun.exe", "Fun Launcher.exe"])
        rows[1]["why"] = "looks like a helper"
        self.assertEqual(port_setup.programs(self.game)[0]["exe"], "Fun Launcher.exe")

    def test_presets_are_understood(self):
        for path in sorted((ROOT / "games").glob("*.args")):
            with self.subTest(path.name):
                lines = path.read_text().splitlines()
                self.assertEqual(port_setup.preset(lines[0]), (path.stem, lines))
                got = port_setup.preset_values(lines)
                self.assertTrue(got.display_name)
                self.assertEqual("--auto" in lines, got.auto)


class SaveTest(Case):
    def files(self, port):
        dest = port_setup.save(self.tmp / "port", port)
        return (dest / "modules.args").read_text().splitlines(), (dest / "options.args").read_text().splitlines()

    def test_steam_choices(self):
        modules, options = self.files(settings(self.game))
        self.assertEqual(modules, ["loader-test.exe", "b.dll", "a.dll"])
        self.assertIn("none", options)
        modules, options = self.files(settings(self.game, steam="game"))
        self.assertEqual(modules[-1], "steam_api.dll")
        self.assertEqual(options[options.index("--steam") + 1], "game")
        modules, options = self.files(settings(self.game, steam="account", steam_app_id=480))
        self.assertNotIn("steam_api.dll", modules)
        self.assertEqual(options[options.index("--steam-appid") + 1], "480")
        with self.assertRaisesRegex(SystemExit, "App ID"):
            self.files(settings(self.game, steam="account"))

    def test_files_keep_their_places(self):
        self.files(settings(self.game, files=["c.dll", "a.dll"]))
        modules, _ = self.files(settings(self.game, files=["a.dll", "b.dll", "c.dll"]))
        self.assertEqual(modules[1:], ["c.dll", "a.dll", "b.dll"])

    def test_launch_options(self):
        _, options = self.files(settings(self.game, launch='-w 1280 +name "Two Words"'))
        self.assertEqual(options[-1], "--args=-w,1280,+name,Two Words")
        for bad in ("-a b,c", 'open "quote'):
            with self.assertRaisesRegex(SystemExit, "Launch options"):
                self.files(settings(self.game, launch=bad))

    def test_refuses(self):
        for change in ({"files": ["--ipa"]}, {"files": ["../x.dll"]}, {"files": ["@x"]}, {"title": " "}, {"title": "a\nb"},
                       {"steam": "other"}, {"bits": "32"}):
            with self.subTest(change), self.assertRaises(SystemExit):
                self.files(settings(self.game, **change))
        with self.assertRaisesRegex(SystemExit, "outside the game folder"):
            port_setup.save(self.game / "port", settings(self.game))


class BuildTest(Case):
    def test_jobs_fit_in_memory(self):
        gb = 1 << 30
        self.assertEqual(port_setup.free_jobs(18, 100 * gb), 9)
        self.assertEqual(port_setup.free_jobs(4, 100 * gb), 4)
        self.assertEqual(port_setup.free_jobs(18, 2 * gb), 1)

    def test_zip_is_kept_until_the_game_changes(self):
        dest = port_setup.save(self.tmp / "title" / "work" / "app", settings(self.game))
        port = settings(self.game)
        path, make = port_setup.game_zip(dest, port, self.game)
        self.assertEqual((path, make), (self.tmp / "title" / "zips" / "ProbeOne-files.zip", True))
        path.write_bytes(b"zip")
        (dest / "zip.json").write_text(json.dumps({"zip": str(path), "game": port_setup.fingerprint(self.game)}))
        self.assertEqual(port_setup.game_zip(dest, port, self.game), (path, False))
        (self.game / "new.txt").write_text("x")
        path, make = port_setup.game_zip(dest, port, self.game)
        self.assertEqual((path.name, make), ("ProbeOne-files-2.zip", True))

    def test_ipa_numbers_go_up(self):
        dest = self.tmp / "title" / "work" / "app"
        (self.tmp / "title" / "ipas").mkdir(parents=True)
        (self.tmp / "title" / "ipas" / "ProbeOne-7.ipa").touch()
        self.assertEqual(port_setup.next_ipa(dest, settings(self.game))[1], 8)

    def test_explains_a_failure(self):
        said = port_setup.explain(["LIFT FAILED x", "Needed module failed to lift/compile: libcef.dll", "warning: later"])
        self.assertTrue(said.startswith("Could not translate libcef.dll. Switch it off"))


class SteamOptionTest(Case):
    def test_choice(self):
        listed = ["a.dll", "Steam_API.dll", "b.dll"]
        self.assertEqual(build_ios.steam_choice("game", listed, True)[0], ["a.dll", "b.dll", "Steam_API.dll"])
        self.assertEqual(build_ios.steam_choice("game", ["a.dll"], True)[0], ["a.dll", "steam_api.dll"])
        for choice in ("none", "account"):
            modules, said = build_ios.steam_choice(choice, listed, True)
            self.assertEqual(modules, ["a.dll", "b.dll"])
            self.assertIn("own steam_api.dll is not translated", said)
        with self.assertRaisesRegex(SystemExit, "no steam_api.dll"):
            build_ios.steam_choice("game", ["a.dll"], False)

    def test_conflicts(self):
        def run(game, exe, *more):
            r = subprocess.run([sys.executable, "-B", build_ios.__file__, str(game), str(self.tmp / "out"), exe, *more],
                               capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            return r.stderr
        self.assertIn("does not use a Steam account", run(self.game, "loader-test.exe", "--steam", "none", "--provision-steam"))
        self.assertIn("does not use a Steam account", run(self.game, "loader-test.exe", "--steam", "game", "--steam-appid", "480"))
        self.assertIn("not 0", run(self.game, "loader-test.exe", "--steam", "account", "--steam-appid", "0"))
        self.assertIn("supports PE32 only", run(PROBE64.parent, PROBE64.name, "--steam", "game"))


if __name__ == "__main__":
    unittest.main()
