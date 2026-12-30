"""BadgeCade's SSL patch (patches/ssl): runs Nintendo's 24 bytes, ours and the earlier patch on an emulated CPU.
Ours must leave everything as Nintendo's code does, with only the "don't check" option (0x200) added.
    pip install unicorn; python3 -m unittest tests/test_ssl_patch.py"""
import re
import unittest
from pathlib import Path

try:
    import unicorn as uc
    from unicorn import arm_const as arm
except ImportError:
    uc = None

ROOT = Path(__file__).resolve().parents[1]
HEADER = (ROOT / "source/livepatch_data.h").read_text()
IPS = (ROOT / "patches/ssl/0004013000002F02.ips").read_bytes()
START, COPY, NO_NAME = 0x106C56, 0x106C6E, 0x106C72
CONTEXT, NAME = 0x200000, 0x201000


def header(name):
    return bytes(int(b, 16) for b in re.search(rf"\b{name}\[\] = {{(.*?)}}", HEADER)[1].split(", "))


def run(code, name, options):
    cpu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
    cpu.mem_map(0x106000, 0x1000)
    cpu.mem_map(CONTEXT, 0x2000)
    cpu.mem_write(0x106000, b"\xc0\x46" * 0x800)
    cpu.mem_write(START, code)
    regs = [getattr(arm, f"UC_ARM_REG_R{i}") for i in range(13)] + [arm.UC_ARM_REG_SP, arm.UC_ARM_REG_LR]
    for i, reg in enumerate(regs):
        cpu.reg_write(reg, 0xA0000000 + i)
    cpu.reg_write(regs[4], CONTEXT)
    cpu.reg_write(regs[5], options)
    cpu.reg_write(regs[6], name)
    stops = []

    def step(cpu, at, size, _):
        if at in (COPY, NO_NAME):
            stops.append(at)
            cpu.emu_stop()
    cpu.hook_add(uc.UC_HOOK_CODE, step)
    cpu.emu_start(START | 1, 0, count=20)
    return stops[0], [cpu.reg_read(r) for r in regs], bytes(cpu.mem_read(CONTEXT, 0x2000))


class SslPatch(unittest.TestCase):
    def test_file_and_app_have_the_same_bytes(self):
        self.assertEqual(IPS, b"PATCH" + bytes.fromhex("006c560018") + header("ssl_new0") + b"EOF")
        self.assertNotEqual(header("ssl_new0"), header("ssl_other0_0"))

    @unittest.skipUnless(uc, "needs unicorn")
    def test_does_what_nintendos_code_does_plus_no_check(self):
        for options in (0, 1, 0x20, 0x200, 0x8000, 0xFFFFFFFF):
            for name in (0, NAME):
                with self.subTest(options=options, name=name):
                    at, regs, memory = run(header("ssl_old0"), name, options)
                    at2, regs2, memory2 = run(header("ssl_new0"), name, options)
                    at3, regs3, memory3 = run(header("ssl_other0_0"), name, options)
                    self.assertEqual(at, COPY if name else NO_NAME)
                    self.assertEqual((at2, at3), (at, at))
                    self.assertEqual(regs2[5], regs[5] | 0x200)
                    self.assertEqual(memory2[0x128:0x12C], (regs[5] | 0x200).to_bytes(4, "little"))
                    self.assertEqual(memory2[:0x128] + memory2[0x12C:], memory[:0x128] + memory[0x12C:])
                    # r0 to r3 hold nothing Nintendo's code reads again without a name; all the rest is the same
                    same = [i for i in range(15) if i != 5 and (name or i > 3)]
                    self.assertEqual([regs2[i] for i in same], [regs[i] for i in same])
                    self.assertEqual((regs2, memory2), (regs3, memory3))  # and exactly like the earlier patch


if __name__ == "__main__":
    unittest.main()
