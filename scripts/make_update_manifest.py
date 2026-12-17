"""Creates latest.json for the online firmware update from a firmware.bin.

Usage: python scripts/make_update_manifest.py <firmware.bin> <version> <public address of firmware.bin> [notes] > latest.json
Upload latest.json and firmware.bin to the update server; the address of latest.json goes to include/update_config.h.
"""
import hashlib
import json
import sys


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    path, version, url = sys.argv[1:4]
    notes = sys.argv[4] if len(sys.argv) > 4 else ""
    with open(path, "rb") as f:
        data = f.read()
    manifest = {"version": version, "url": url, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    if notes:
        manifest["notes"] = notes
    print(json.dumps(manifest, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
