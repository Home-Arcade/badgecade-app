#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
DUMP="$TMP/crash_dump_99999999.dmp"
python3 - "$DUMP" <<'PY'
import struct, sys
path=sys.argv[1]
registers=[0]*22
registers[13]=0x08000000
registers[15]=0x00100004
registers[16]=0x60000010
header=(0xDEADC0DE,0xDEADCAFE,0x00010002,11,0,0,88,4,16,0)
with open(path,'wb') as f:
    f.write(struct.pack('<10I',*header))
    f.write(struct.pack('<22I',*registers))
    f.write(bytes.fromhex('00 00 A0 E1'))
    f.write(bytes(range(16)))
PY
"$ROOT/tools/parse_luma_dump.sh" "$DUMP" > "$TMP/output.txt"
grep -q 'Processor: Arm11 (core 0)' "$TMP/output.txt"
grep -q 'Exception type: FIQ' "$TMP/output.txt"
grep -q 'Register dump:' "$TMP/output.txt"
grep -q 'Code dump:' "$TMP/output.txt"
grep -q 'Stack dump:' "$TMP/output.txt"
if "$ROOT/tools/parse_luma_dump.sh" "$DUMP.invalid" >/dev/null 2>&1; then
  echo 'invalid filename unexpectedly accepted' >&2
  exit 1
fi
REPORT="$TMP/report.txt"
"$ROOT/tools/make_luma_report.sh" "$DUMP" "$REPORT" >/dev/null
grep -q 'BadgeCade Luma exception report' "$REPORT"
grep -q 'PRIVACY:' "$REPORT"
grep -q 'Processor: Arm11 (core 0)' "$REPORT"
if "$ROOT/tools/make_luma_report.sh" "$DUMP" "$REPORT" >/dev/null 2>&1; then
  echo 'report wrapper unexpectedly overwrote an existing report' >&2
  exit 1
fi
echo 'Luma parser smoke test: PASS'
