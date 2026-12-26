#!/usr/bin/env bash
set -euo pipefail

# Single-cable flasher for GuitarSynth (Waveshare ESP32-P4-WIFI6-DEV-KIT).
# Flashes ESP32-P4 + stages the full ESP32-C6 firmware bundle at 0xE00000 over
# the P4's single USB-C UART port. On boot, the P4 flashes the C6 over 4-bit
# SDIO when you briefly bridge P2 Pin 3 (GND) + Pin 4 (C6_IO9).
#
# Usage:
#   ./tools/flash_all_via_p4.sh [PORT] [--skip-build]

PORT="${1:-/dev/ttyACM1}"
SKIP_BUILD=0
for arg in "$@"; do
  case "${arg}" in
    --skip-build) SKIP_BUILD=1 ;;
    *) PORT="${arg}" ;;
  esac
done

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
C6_DIR="${ROOT_DIR}/c6_firmware"
STAGE_BIN="${ROOT_DIR}/build/c6_stage.bin"
STAGE_ADDR="0xE00000"

if ! command -v idf.py >/dev/null 2>&1; then
  ACTIVATE="$(ls -1 "${HOME}/.espressif/tools"/activate_idf_v*.sh 2>/dev/null | sort -V | tail -n 1 || true)"
  if [[ -n "${ACTIVATE}" && -f "${ACTIVATE}" ]]; then
    set +u
    # shellcheck disable=SC1090
    source "${ACTIVATE}"
    set -u
  fi
fi

if [[ "${SKIP_BUILD}" -eq 0 ]]; then
  echo "==> [1/3] Building ESP32-C6 firmware"
  (cd "${C6_DIR}" && idf.py build)
  echo "==> [2/3] Building ESP32-P4 firmware"
  (cd "${ROOT_DIR}" && idf.py build)
fi

echo "==> [3/3] Packing ESP32-C6 staging bundle -> ${STAGE_BIN}"
python3 - "${C6_DIR}/build" "${STAGE_BIN}" <<'PY'
import os, struct, sys

c6_build, out_path = sys.argv[1], sys.argv[2]
segments = [
    (0x0,     os.path.join(c6_build, "bootloader", "bootloader.bin")),
    (0x8000,  os.path.join(c6_build, "partition_table", "partition-table.bin")),
    (0x19000, os.path.join(c6_build, "ota_data_initial.bin")),
    (0x20000, os.path.join(c6_build, "guitarsynth_c6.bin")),
]

def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc

MAGIC = 0x36435347  # "GSC6" LE
VERSION = 1
MAX_SEGS = 4
HDR_SIZE = 4 + 2 + 2 + MAX_SEGS * 16 + 2 + 2  # 76 bytes

payloads = []
cur_off = HDR_SIZE
seg_entries = []
for addr, path in segments:
    if not os.path.isfile(path):
        sys.exit(f"ERROR: Missing C6 binary: {path}")
    raw = open(path, "rb").read()
    pad = (-len(raw)) & 3
    if pad:
        raw += b"\xFF" * pad
    seg_entries.append((addr, cur_off, len(raw), crc16_ccitt(raw)))
    payloads.append(raw)
    cur_off += len(raw)

while len(seg_entries) < MAX_SEGS:
    seg_entries.append((0, 0, 0, 0))

hdr_body = struct.pack("<IHH", MAGIC, VERSION, len(segments))
for e in seg_entries:
    hdr_body += struct.pack("<IIII", *e)
hdr_crc = crc16_ccitt(hdr_body)
hdr = hdr_body + struct.pack("<HH", hdr_crc, 0)
assert len(hdr) == HDR_SIZE

with open(out_path, "wb") as f:
    f.write(hdr)
    for p in payloads:
        f.write(p)

print(f"    Packed {len(segments)} segments ({cur_off} bytes, CRC=0x{hdr_crc:04X})")
PY

echo "==> Flashing ESP32-P4 + staged ESP32-C6 bundle on ${PORT}..."
(
  cd "${ROOT_DIR}/build"
  # shellcheck disable=SC2046
  python -m esptool --chip esp32p4 -p "${PORT}" -b 460800 \
    --before default-reset --after hard-reset \
    write-flash $(cat flash_args) "${STAGE_ADDR}" "${STAGE_BIN}"
)
echo "Done! Bridge P2 Pin 3 (GND) + Pin 4 (C6_IO9) now to flash C6 over SDIO."
