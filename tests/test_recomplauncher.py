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
    "mods/dump_textures", "online/name", "online/server", "online/nodes", "online/relay", "online/upnp",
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


if __name__ == "__main__":
    unittest.main()
