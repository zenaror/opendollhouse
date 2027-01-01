# SPDX-License-Identifier: MPL-2.0
import tempfile
import unittest
from pathlib import Path

from vita_compare_population import compare, read_window


class PopulationTest(unittest.TestCase):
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

    def test_count_is_not_identity(self):
        result = compare([["a", "a"], []], [["a", "b"], [], []])
        self.assertEqual((result["same_count"], result["same_guids"]), (2, 1))
        self.assertEqual(result["marco_extra"], 1)
        self.assertEqual(result["first_difference"],
                         dict(offset=0, odh_only=["a"], marco_only=["b"]))


if __name__ == "__main__":
    unittest.main()
