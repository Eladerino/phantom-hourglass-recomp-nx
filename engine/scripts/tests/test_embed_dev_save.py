# The developer save embedder (engine/tools/embed_dev_save.py): packing round-trips, wrappers are stripped, a save
# that is not the expected one is refused. No ROM or real save needed.
import hashlib
import importlib.util
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
TOOL = Path(__file__).resolve().parents[2] / 'tools' / 'embed_dev_save.py'
spec = importlib.util.spec_from_file_location('embed_dev_save', TOOL)
eds = importlib.util.module_from_spec(spec)
spec.loader.exec_module(eds)


def image(size=4096):
    """A save-chip-like image: erased (0xFF) with a few blocks of data and zeros."""
    data = bytearray(b'\xFF' * size)
    data[0:64] = bytes(range(64))
    data[512:1024] = b'\x00' * 512
    data[1024:1030] = b'\x00\x00\x01\xFF\xFF\x02'  # (short runs: stay literal)
    data[2000:2100] = bytes((i * 7) & 0xFF for i in range(100))
    return bytes(data)


class PackTests(unittest.TestCase):
    def test_round_trip(self):
        for data in (image(), b'\xFF' * 1024, b'\x00' * 1024, bytes(range(256)) * 4, b'\x01' + b'\xFF' * 1023):
            packed = eds.pack(data)
            self.assertEqual(eds.unpack(packed), data)

    def test_runs_are_packed(self):
        self.assertLess(len(eds.pack(image(1 << 19))), 1024)
        self.assertEqual(eds.pack(b'\xFF' * 1024), bytes([eds.RUN_FF, 0, 4, 0, 0]))

    def test_cut_short_is_refused(self):
        packed = eds.pack(image())
        with self.assertRaises(eds.SaveError):
            eds.unpack(packed[:-3])
        with self.assertRaises(eds.SaveError):
            eds.unpack(bytes([9, 1, 0, 0, 0]))


class ImageTests(unittest.TestCase):
    def test_raw_is_kept(self):
        self.assertEqual(eds.raw_image(image()), image())

    def test_desmume_footer_is_stripped(self):
        footer = eds.DESMUME_FOOTER_MARK + b'\x00' * 24 + eds.DESMUME_FOOTER_END
        self.assertEqual(eds.raw_image(image() + footer), image())

    def test_duc_header_is_stripped(self):
        header = eds.DUC_MAGIC + b'\x00' * (eds.DUC_HEADER - len(eds.DUC_MAGIC))
        self.assertEqual(eds.raw_image(header + image()), image())

    def test_odd_sizes_are_refused(self):
        for data in (b'', b'\xFF' * 100, image() + b'\x00'):
            with self.assertRaises(eds.SaveError):
                eds.raw_image(data)


class CliTests(unittest.TestCase):
    def run_tool(self, data, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            save, out = Path(tmp) / 'in.sav', Path(tmp) / 'gen' / 'dev_save_xx.cpp'
            save.write_bytes(data)
            code = eds.main([str(save), '--name', 'xx', '--out', str(out), *extra])
            return code, out.read_text(encoding='utf-8') if out.is_file() else None

    def test_source_holds_the_packed_image(self):
        data = image()
        code, text = self.run_tool(data)
        self.assertEqual(code, 0)
        self.assertIn(f'ntr_dev_save_raw_size = {len(data)};', text)
        self.assertIn(hashlib.sha1(data).hexdigest(), text)
        body = text.split('] = {', 1)[1].split('};', 1)[0]
        packed = bytes(int(n) for n in re.findall(r'\d+', body))
        self.assertIn(f'ntr_dev_save_packed_size = {len(packed)};', text)
        self.assertEqual(eds.unpack(packed), data)

    def test_expected_hash_and_size(self):
        data = image()
        good = hashlib.sha1(data).hexdigest()
        self.assertEqual(self.run_tool(data, '--sha1', good.upper(), '--size', str(len(data)))[0], 0)
        code, text = self.run_tool(data, '--sha1', '0' * 40)
        self.assertEqual((code, text), (1, None))
        code, text = self.run_tool(data, '--size', '8192')
        self.assertEqual((code, text), (1, None))


if __name__ == '__main__':
    unittest.main()
