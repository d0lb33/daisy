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
import zipfile

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build as daisy_build  # noqa: E402
import build_ios  # noqa: E402
import game_data  # noqa: E402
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
            "game_files": "blocks", **changes}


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
            "browser": {"libcef.dll": True}, "tools": {"crashhandler.dll": True}})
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

    def launcher_game(self):
        """launcher.exe names bin/game.exe and need.dll, and own.dll lies beside it. The game has its files in bin."""
        (self.game / "loader-test.exe").unlink()
        (self.game / "bin").mkdir()
        shutil.copy(LOADER32, self.game / "bin" / "game.exe")
        for name in ("bin/engine.dll", "need.dll", "own.dll"):
            tiny(self.game / name)
        (self.game / "launcher.exe").write_bytes(LOADER32.read_bytes() + b"\0need.dll\0" + "bin\\Game.exe".encode("utf-16-le") + b"\0\0")
        shutil.copy(LOADER32, self.game / "me.exe")      # its name is the end of game.exe's, which is not a mention

    def test_launcher(self):
        self.launcher_game()
        before = self.snapshot()
        found = port_setup.scan(self.game, "bin/game.exe")
        rows = {r["exe"]: r for r in found["programs"]}
        self.assertEqual((rows["launcher.exe"]["opens"], rows["launcher.exe"]["launcher"], rows["launcher.exe"]["problem"]), (["bin/game.exe"], True, ""))
        self.assertEqual((rows["bin/game.exe"]["opens"], rows["bin/game.exe"]["launcher"]), ([], False))
        self.assertEqual((found["suggested"]["launcher"], found["launcher"], found["launcher_files"]), ("launcher.exe", "", []))
        found = port_setup.scan(self.game, "bin/game.exe", "launcher.exe")
        self.assertEqual(self.groups(found), {"game": {"engine.dll": True}})
        self.assertEqual({f["name"]: f["on"] for f in found["launcher_files"]}, {"need.dll": True, "own.dll": True})
        self.assertEqual(self.snapshot(), before)
        found = port_setup.scan(self.game, "me.exe", "launcher.exe")     # in one folder: what is the game's too starts off
        self.assertEqual({f["name"]: f["on"] for f in found["launcher_files"]}, {"need.dll": True, "own.dll": False})
        with self.assertRaisesRegex(SystemExit, "same program"):
            port_setup.scan(self.game, "bin/game.exe", "bin/game.exe")

    def test_launcher_that_cannot_run(self):
        shutil.copy(PROBE64, self.game / "Fun Launcher.exe")
        found = port_setup.scan(self.game, "loader-test.exe")
        self.assertEqual(found["suggested"]["launcher"], "")
        self.assertIn("64-bit", " ".join(found["notes"]))
        shutil.copy(LOADER32, self.game / "launcher.exe")
        found = port_setup.scan(self.game, "Fun Launcher.exe")
        self.assertEqual(found["suggested"]["launcher"], "")
        self.assertIn("32-bit games only", " ".join(found["notes"]))

    def test_each_program_has_the_copy_beside_it(self):
        self.launcher_game()
        tiny(self.game / "bin" / "need.dll", "x.dll")
        with open(self.game / "bin" / "game.exe", "ab") as f:
            f.write(b"\0need.dll\0")
        found = port_setup.scan(self.game, "bin/game.exe", "launcher.exe")
        self.assertIn("bin/need.dll", [f["path"] for g in found["groups"] for f in g["files"]])
        self.assertIn("need.dll", [f["path"] for f in found["launcher_files"]])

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

    def test_launcher(self):
        plain = self.files(settings(self.game, launch="-w 1"))
        self.assertEqual((self.tmp / "port" / "port.json").read_text().count("launcher"), 0)
        with_one = dict(exe="bin/Game.exe", launch="-w 1", launcher="Fun Launcher.exe", launcher_files=["need.dll", "steam_api.dll"])
        modules, options = self.files(settings(self.game, **with_one))
        self.assertEqual(modules, ["bin/Game.exe", *plain[0][1:]])      # its folder too: the launcher can have its name
        self.assertEqual(options[options.index("--launcher") + 1], "Fun Launcher.exe")
        self.assertEqual([o for i, o in enumerate(options) if options[i - 1] == "--launcher-dll"], ["need.dll"])
        self.assertFalse([o for o in options if o.startswith("--args")])      # the launcher gives the game its own
        self.assertIn("steam_api.dll", self.files(settings(self.game, steam="game", **with_one))[1])
        modules, options = self.files(settings(self.game, skip_launcher=True, **with_one))
        self.assertEqual((modules[0], options), ("Game.exe", plain[1]))
        self.assertEqual(json.loads((self.tmp / "port" / "port.json").read_text())["launcher"], "Fun Launcher.exe")
        for bad in (dict(launcher="loader-test.exe"), dict(launcher="../x.exe"), dict(launcher="-x.exe"), dict(launcher=1),
                    dict(launcher="x.exe", launcher_files=["../a.dll"]), dict(launcher="x.exe", bits=64), dict(launcher="x.exe", skip_launcher="no")):
            with self.subTest(bad), self.assertRaises(SystemExit):
                self.files(settings(self.game, **bad))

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

    def test_each_kind_of_zip_is_kept(self):
        dest = port_setup.save(self.tmp / "title" / "work" / "app", settings(self.game))
        mark, zips = port_setup.fingerprint(self.game), self.tmp / "title" / "zips"
        zips.mkdir()
        (zips / "a.zip").touch()
        (dest / "zip.json").write_text(json.dumps({"blocks": {"zip": str(zips / "a.zip"), "game": mark}}))
        self.assertEqual(port_setup.game_zip(dest, settings(self.game), self.game), (zips / "a.zip", False))
        self.assertEqual(port_setup.game_zip(dest, settings(self.game, game_files="plain"), self.game), (zips / "ProbeOne-plain-files.zip", True))

    def test_settings_from_before_the_choice_of_zip(self):
        for old, new in ((True, "blocks"), (False, "inside")):
            port = settings(self.game, external_data=old)
            del port["game_files"]
            dest = port_setup.save(self.tmp / "old", port)
            self.assertEqual(json.loads((dest / "port.json").read_text())["game_files"], new)
            self.assertEqual("--external-data" in (dest / "options.args").read_text().split(), old)
        with self.assertRaises(port_setup.Problem):
            port_setup.save(self.tmp / "old", settings(self.game, game_files="rar"))

    def test_plain_zip_opens_anywhere(self):
        (self.game / "big.pak").write_bytes(b"0123456789abcdef" * 100_000)
        plain, small = self.tmp / "plain.zip", self.tmp / "small.zip"
        game_data.write_zip(self.game, plain, blocks=False)
        game_data.write_zip(self.game, small)
        with zipfile.ZipFile(plain) as z:
            self.assertEqual(z.getinfo("big.pak").compress_type, zipfile.ZIP_STORED)   # so the app can play from it
            self.assertEqual({n: z.read(n) for n in z.namelist()}, {p.name: p.read_bytes() for p in self.game.iterdir()})
        with zipfile.ZipFile(small) as z:
            self.assertIn("big.pak" + game_data.BLOCKS, z.namelist())
        self.assertLess(small.stat().st_size, plain.stat().st_size)

    def test_ipa_numbers_go_up(self):
        dest = self.tmp / "title" / "work" / "app"
        (self.tmp / "title" / "ipas").mkdir(parents=True)
        (self.tmp / "title" / "ipas" / "ProbeOne-7.ipa").touch()
        self.assertEqual(port_setup.next_ipa(dest, settings(self.game))[1], 8)

    def test_explains_a_failure(self):
        said = port_setup.explain(["LIFT FAILED x", "Needed module failed to lift/compile: libcef.dll", "warning: later"])
        self.assertTrue(said.startswith("Could not translate libcef.dll. Switch it off"))


@unittest.skipUnless(capstone, "needs capstone")
class ExportTest(Case):
    def setUp(self):
        super().setUp()
        self.dest = port_setup.save(self.tmp / "title" / "work" / "app", settings(self.game, files=[]))
        self.out = self.tmp / "report.zip"

    def read(self):
        with zipfile.ZipFile(self.out) as z:
            return {n.split("/", 1)[1]: z.read(n).decode() for n in z.namelist()}

    def test_has_settings_and_logs_but_no_game_and_no_names(self):
        home = str(Path.home())
        log = f"$ build {home}/Games/x\n/Users/somebody/y\nme.too+1@example.com 76561198000000001 [U:1:22]\nerror: no room\n"
        (self.dest / "mac.log").write_text(log)
        (self.dest / "mac" / "helper").mkdir(parents=True)
        (self.dest / "mac" / "helper" / "SteamProfile.plist").write_text("sign-in")
        before, stored = self.snapshot(), {p: p.read_bytes() for p in self.dest.rglob("*") if p.is_file()}
        port_setup.export(self.dest, self.out)
        self.assertEqual((self.snapshot(), {p: p.read_bytes() for p in self.dest.rglob("*") if p.is_file()}), (before, stored))
        got = self.read()
        self.assertEqual(set(got), {"SUMMARY.txt", "builds/mac.log", "settings/modules.args", "settings/options.args",
                                    "settings/port.json", "settings/translated-files.txt"})
        self.assertEqual(got["builds/mac.log"], "$ build ~/Games/x\n/Users/USER/y\nEMAIL STEAM-ID [STEAM-ID]\nerror: no room\n")
        self.assertIn("did not finish: no room", got["SUMMARY.txt"])
        self.assertIn("  loader-test.exe\n".strip(), got["settings/translated-files.txt"])
        for text in got.values():
            self.assertNotIn(home, text)

    def test_launcher(self):
        shutil.copy(LOADER32, self.game / "launcher.exe")
        tiny(self.game / "need.dll")
        port = settings(self.game, launcher="launcher.exe", launcher_files=["need.dll"], launch="-w 1")
        port_setup.save(self.dest, port)
        port_setup.export(self.dest, self.out)
        text = {Path(n).name: t for n, t in self.read().items()}
        for line in ("Starts with:        launcher.exe\n", "Then runs:          loader-test.exe\n", "Launch options:     from the launcher\n"):
            self.assertIn(line, text["SUMMARY.txt"])
        self.assertIn("need.dll", text["translated-files.txt"].split("For the launcher")[1])
        self.assertIn('"launcher": "launcher.exe"', text["port.json"])
        self.assertIn("launcher.exe, skipped", "\n".join(port_setup.describe({**port, "skip_launcher": True})))

    def test_says_when_settings_changed_after_the_build(self):
        (self.dest / "iphone.log").write_text("Steam: x\nBuilt a.app\n")
        used = settings(self.game, files=[], launch="-old")
        (self.dest / "built-iphone.json").write_text(json.dumps({"started": "then", "result": "finished", "transplant": "abc", "settings": used}))
        port_setup.export(self.dest, self.out)
        said = self.read()["SUMMARY.txt"]
        self.assertIn("iPhone and iPad build, then: finished", said)
        self.assertIn("-old", said)
        self.assertIn("changed after this build", said)

    def test_where_it_may_go(self):
        for place in (self.game / "report.zip", self.tmp / "report.txt"):
            with self.assertRaises(port_setup.Problem):
                port_setup.export(self.dest, place)
        self.out.write_text("mine")
        with self.assertRaisesRegex(port_setup.Problem, "already exists"):
            port_setup.export(self.dest, self.out)
        port_setup.export(self.dest, self.out, replace=True)
        self.assertIn("SUMMARY.txt", self.read())

    def test_a_long_log_keeps_its_end(self):
        (self.dest / "mac.log").write_text("start\n" + "x" * port_setup.LOG_LIMIT + "\nlast words\n")
        port_setup.export(self.dest, self.out)
        text = self.read()["builds/mac.log"]
        self.assertTrue(text.startswith("(the first ") and text.endswith("last words\n"))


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
