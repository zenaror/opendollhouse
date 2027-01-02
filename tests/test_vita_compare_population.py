# SPDX-License-Identifier: MPL-2.0
import tempfile
import unittest
from pathlib import Path

from vita_compare_population import compare, motion_admission, read_window, residential_start


class PopulationTest(unittest.TestCase):
    def test_motion_seed_matches_first_display(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "active.json").write_text('{"pid":"0xab"}')
            (root / "vita-native-residential-motion.csv").write_text("time_us,tick\n1000,725\n")
            start = ("10.01 [TTYP0 0xab] [odh-residential-motion] start_us=1000 tick=725 "
                     "seed_tick=725 seed=123456 sim_seed=123456 lead=720")
            other = start.replace("0xab", "0xcd")
            path = root / "tty.log"
            path.write_text(other + "\n" + start + "\n")
            self.assertTrue(motion_admission(root, 725)["admitted"])
            with self.assertRaises(ValueError):
                motion_admission(root, 726)
            for bad in (other, start + "\n" + start, start.split(" seed_tick")[0],
                        start.replace("1000", "1001"), start.replace("tick=725", "tick=724", 1),
                        start.replace("seed_tick=725", "seed_tick=723"),
                        start.replace("seed=123456", "seed=1", 1),
                        start.replace("sim_seed=123456", "sim_seed=1"), start.replace("720", "719")):
                path.write_text(bad)
                with self.assertRaises(ValueError, msg=bad):
                    motion_admission(root, 725)

    def test_seed_alignment_and_duplicates(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "capture.csv"
            for engine, start, count in (("odh", 300, "on_lot"), ("marco", 0, "people")):
                data = (f"batch,tick,{count},active_guids\n"
                        f"1,{start},2,00000001 00000001\n1,-1,-1,\n"
                        f"2,{start+1},0,\n2,-1,-1,\n"
                        "# batches=2 overflow=0 input_ready_us=5\n")
                path.write_text(data)
                result = read_window(path, engine, start, start+1)
                self.assertEqual(result, [["00000001", "00000001"], []])
                self.assertEqual(read_window(path, engine, start, start), result[:1])
                with self.assertRaises(ValueError):
                    read_window(path, engine, start, start+2)
                for bad in ("overflow=0", "active_guids", "2,-1,-1,\n", "00000001 ",
                            f"2,{start+1},0", "1,-1,-1,\n"):
                    path.write_text(data.replace(bad, ""))
                    with self.assertRaises(ValueError, msg=bad):
                        read_window(path, engine, start, start+1)

    def test_residential_measurement_boundary(self):
        def receipt(tick, ready):
            return dict(seed=123456, warmup_ticks=720, marco_ready_tick=ready,
                        seed_tick=tick, first_measured_tick=tick, admitted=True,
                        ticks_between_reseed_and_first_presentation=0)

        o, m = receipt(227964, None), receipt(723, 3)
        self.assertEqual(residential_start(o, m, 227964, 723), 3)
        for key in m:
            with self.assertRaises(ValueError, msg=key):
                residential_start(o, dict(m, **{key: None}), 227964, 723)
        with self.assertRaises(ValueError):
            residential_start(dict(o, seed=0), m, 227964, 723)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batches.csv"
            rows = [f"1,{i},1,{i:08x}\n" for i in range(3, 725)]
            def capture():
                path.write_text("batch,tick,people,active_guids\n" + "".join(rows)
                                + "1,-1,-1,\n# batches=1 overflow=0 input_ready_us=5\n")
                return read_window(path, "marco", 723, 724, recording_start=3)
            self.assertEqual(capture(), [["000002d3"], ["000002d4"]])
            with self.assertRaises(ValueError):
                read_window(path, "marco", 723, 724)
            del rows[100]
            with self.assertRaises(ValueError):
                capture()

    def test_count_is_not_identity(self):
        result = compare([["a", "a"], []], [["a", "b"], [], []])
        self.assertEqual((result["same_count"], result["same_guids"]), (2, 1))
        self.assertEqual(result["marco_extra"], 1)
        self.assertEqual(result["first_difference"],
                         dict(offset=0, odh_only=["a"], marco_only=["b"]))


if __name__ == "__main__":
    unittest.main()
