import ctypes
from pathlib import Path
import random
import struct
import subprocess as sp
from tempfile import TemporaryDirectory
import unittest


class IQ4XS(unittest.TestCase):
    def test_neon(self):
        with TemporaryDirectory() as tmp:
            root = Path(__file__).resolve().parent
            source = root / 'aarch64/iq4xs.inc'
            sp.run(['aarch64-elf-as', source, '-o', 'block.o'], cwd=tmp, check=True)
            sp.run(['aarch64-elf-objcopy', '-O', 'binary', 'block.o', 'block.raw'], cwd=tmp, check=True)
            table = sp.check_output(['aarch64-elf-nm', 'block.o'], cwd=tmp, text=True)
            entry = next(int(line.split()[0], 16) for line in table.splitlines() if line.endswith(' T gg_d_iq4xs'))
            wrapper = f'.text\n.balign 16\nbase:\n.incbin "block.raw"\n.globl _decode\n_decode:\nb base+{entry}\n'
            sp.run(['clang', '-x', 'assembler', '-', '-dynamiclib', '-o', 'block.dylib'],
                   input=wrapper, text=True, cwd=tmp, check=True)
            decode = ctypes.CDLL(str(Path(tmp) / 'block.dylib')).decode
            decode.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_float)]
            decode.restype = None
            out = (ctypes.c_float * 256)()
            codes = [-127, -104, -83, -65, -49, -35, -22, -10, 1, 13, 25, 38, 53, 69, 89, 113]
            rng = random.Random(73)
            for index in range(256):
                scales = [(index + 11 * i) % 64 for i in range(8)]
                high = sum((v >> 4) << (2 * i) for i, v in enumerate(scales))
                low = sum((v & 15) << (4 * i) for i, v in enumerate(scales))
                factor = (index - 128) / 4096
                nibbles = [rng.randrange(16) for _ in range(256)]
                packed = bytes(nibbles[i] | (nibbles[i + 16] << 4) for i in range(256) if i % 32 < 16)
                decode(struct.pack('<eHI', factor, high, low) + packed, out)
                expected = [factor * (scales[i // 32] - 32) * codes[v] for i, v in enumerate(nibbles)]
                self.assertEqual(list(out), expected)


if __name__ == '__main__':
    unittest.main()
