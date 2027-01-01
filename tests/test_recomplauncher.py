"""recomplauncher.json against the launcher's own settings (s_opt in port/launcher.cpp) and the title's patches."""
import json
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# In Ascension-R's own launcher only: its window, texts to type in (the file's format has none), and switches for tests.
OWN_LAUNCHER = {
    "launcher/style", "launcher/effects", "launcher/language", "launcher/optimise", "launcher/show",
    "launcher/update_check", "graphics/async_shaders", "graphics/render_thread", "graphics/pipeline_wait",
    "mods/dump_textures", "online/name", "online/chat", "online/chat_private", "online/chat_game", "online/chat_size", "online/chat_stay",
    "online/server", "online/nodes",
    "online/community", "online/community_name", "online/relay", "online/upnp",
    "online/relay_others", "system/raw_audio", "system/precompile_music",
}


def read(*path):
    with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
        return f.read()


class RecompLauncher(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.file = json.loads(read("recomplauncher.json"))
        src = read("port", "launcher.cpp")
        table = src[src.index("static Opt s_opt[] = {"):]
        table = table[:table.index("\n};")]
        row = r'\{\s*T_\w+,\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]*)",\s*"(?:[^"\\]|\\.)*",\s*[01],\s*(LIST\((\w+)|SW|k_async|NULL)'
        cls.opts = {}
        for sec, key, default, kind, name in re.findall(row, table):
            values = None
            if name:
                m = re.search(r"const char\* const %s\[\] = \{(.*?)\};" % name, src, re.S)
                values = re.findall(r'"([^"]*)"', m.group(1))
            elif kind == "SW":
                values = ["off", "on"]
            cls.opts[sec + "/" + key] = (default, values)

    def test_the_table_is_read(self):
        self.assertGreater(len(self.opts), 75)
        self.assertEqual(self.opts["display/vsync"], ("on", ["off", "on"]))
        self.assertIn("dlss", self.opts["graphics/scaling"][1])

    def test_each_setting_is_one_of_the_programs(self):
        for s in self.file["settings"]:
            for key, value in s.get("defaults", {}).items():
                if key.startswith("patches/"):
                    continue
                self.assertIn(key, self.opts, s["id"])
                self.assertEqual(value, self.opts[key][0], s["id"] + ": the default of " + key)
            for c in s["choices"]:
                for key, value in c.get("set", {}).items():
                    self.assertIn(key, s["defaults"], s["id"])
                    if not key.startswith("patches/"):
                        self.assertIn(value, self.opts[key][1], s["id"] + ": " + key)

    def test_a_switch_says_so(self):
        # SW has no names for its values: shown as a list, the launcher reads none and ends.
        src = read("port", "launcher.cpp")
        self.assertEqual(re.findall(r'"([^"]+)", 0, SW\b', src), [])
        self.assertGreater(len(re.findall(r'", 1, SW\b', src)), 20)

    def test_no_setting_is_forgotten(self):
        there = {k for s in self.file["settings"] for c in s["choices"] for k in c.get("set", {})}
        self.assertEqual(set(self.opts) - there, OWN_LAUNCHER)

    def test_every_place_is_in_the_data_folder(self):
        f = self.file
        places = list(f["saves"]) + [p["path"] for v in f["folders"].values() for p in v]
        places += [p["path"] for c in f["config"] for p in c["file"]]
        for p in places:
            self.assertTrue(p.startswith("{data}/") and ".." not in p, p)

    def test_the_saves_keep_their_number_and_order(self):
        """RecompLauncher puts a copy made before 0.6.2 back by position: the second was %LOCALAPPDATA%'s."""
        self.assertEqual(len(self.file["saves"]), 2)
        self.assertEqual(self.file["saves"][1], self.file["folders"]["saves"][0]["path"])

    def test_the_set_up_is_asked_as_the_program_takes_it(self):
        """prepare's arguments are ones main.cpp reads, each file in the one argument that goes when it is not given."""
        f, main = self.file, read("port", "main.cpp")
        ids = [i["id"] for i in f["inputs"]]
        args = list(f["prepare"]["args"])
        self.assertEqual(sorted(re.findall(r"\{input:(\w+)\}", " ".join(args))), sorted(ids))
        for a in args + [a for o in f["prepare"]["options"] for a in o["args"]]:
            if "{input:" in a:
                flag = re.fullmatch(r"(--\w+=)\{input:\w+\}", a).group(1)
                self.assertIn('!strncmp(argv[i], "%s", %d)' % (flag, len(flag)), main, a)
            else:
                self.assertIn('!strcmp(argv[i], "%s")' % a, main, a)
        self.assertNotIn("keeps_copy", f["prepare"])   # the game plays from the player's folder: it must stay
        for p in f["prepare"]["done"]:
            self.assertTrue(p.startswith("{data}/game-code/"), p)

    def test_what_the_set_up_refuses_is_an_input(self):
        said = set(re.findall(r'setup_fail\("(\w+)"', read("port", "launcher_setup.inc")))
        self.assertTrue(said)
        self.assertLessEqual(said, {i["id"] for i in self.file["inputs"]})

    def test_the_copies_are_the_titles_the_program_takes(self):
        table = read("port", "game_title.h")
        titles = re.findall(r'\{ "(\w{9})", L"[^"]*", GAME_KIND_\w+, [^,]+, 1,', table)
        game = next(i for i in self.file["inputs"] if i["id"] == "game")
        self.assertEqual(sorted(game["check"]["ids"]), sorted(titles))
        for t in titles:
            self.assertIn(t, game["label"])


if __name__ == "__main__":
    unittest.main()
