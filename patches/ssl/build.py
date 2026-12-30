#!/usr/bin/env python3
"""Builds 0004013000002F02.ips from ssl.s. No file of Nintendo's is needed, only arm-none-eabi binutils
(devkitARM has them; on Ubuntu: apt install binutils-arm-none-eabi).
    python3 patches/ssl/build.py"""
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
AT = 0x6C56  # the same as in ssl.s

with tempfile.TemporaryDirectory() as folder:
    obj, linked, raw = (f"{folder}/ssl.{kind}" for kind in ("o", "elf", "bin"))
    subprocess.run(["arm-none-eabi-as", "-o", obj, HERE / "ssl.s"], check=True)
    # linked at its real address, so the branch out of the patch gets its distance
    subprocess.run(["arm-none-eabi-ld", f"-Ttext={0x100000 + AT:#x}", "-e", "0", "-o", linked, obj], check=True)
    subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", "-j", ".text", linked, raw], check=True)
    code = Path(raw).read_bytes()
assert len(code) == 24, len(code)
out = HERE / "0004013000002F02.ips"
out.write_bytes(b"PATCH" + AT.to_bytes(3, "big") + len(code).to_bytes(2, "big") + code + b"EOF")
print(out.name, code.hex())
