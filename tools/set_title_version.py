"""Set (and check) a CIA's TMD title version: set_title_version.py VERSION FILE..."""
import struct
import sys

expected = int(sys.argv[1])

def tmd_title_version(path):
    data = open(path, "rb").read()
    header_size, = struct.unpack_from("<I", data, 0)
    cert_size, ticket_size, tmd_size = struct.unpack_from("<III", data, 8)
    align = lambda n: (n + 0x3f) & ~0x3f
    tmd = align(header_size) + align(cert_size) + align(ticket_size)
    sig_type, = struct.unpack_from(">I", data, tmd)
    sig_sizes = {0x00010000: 0x240, 0x00010001: 0x140,
                 0x00010002: 0x80, 0x00010003: 0x240,
                 0x00010004: 0x140, 0x00010005: 0x80}
    if sig_type not in sig_sizes or tmd_size < sig_sizes[sig_type] + 0x9e:
        raise SystemExit(f"Invalid TMD in {path}")
    return struct.unpack_from(">H", data, tmd + sig_sizes[sig_type] + 0x9c)[0]

for path in sys.argv[2:]:
    data = bytearray(open(path, "rb").read())
    header_size, = struct.unpack_from("<I", data, 0)
    cert_size, ticket_size, tmd_size = struct.unpack_from("<III", data, 8)
    align = lambda n: (n + 0x3f) & ~0x3f
    tmd = align(header_size) + align(cert_size) + align(ticket_size)
    sig_type, = struct.unpack_from(">I", data, tmd)
    sig_sizes = {0x00010000: 0x240, 0x00010001: 0x140,
                 0x00010002: 0x80, 0x00010003: 0x240,
                 0x00010004: 0x140, 0x00010005: 0x80}
    if sig_type not in sig_sizes or tmd_size < sig_sizes[sig_type] + 0x9e:
        raise SystemExit(f"Invalid TMD in {path}")
    struct.pack_into(">H", data, tmd + sig_sizes[sig_type] + 0x9c, expected)
    with open(path, "wb") as out:
        out.write(data)
    actual = tmd_title_version(path)
    if actual != expected:
        raise SystemExit(f"{path}: expected title version {expected:#06x}, got {actual:#06x}")
    print(f"{path}: title version {actual:#06x} verified")
