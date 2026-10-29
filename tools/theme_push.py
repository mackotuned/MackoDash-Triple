"""Copy an SD theme onto the P4's SD card over Wi-Fi.

Join the MackoDash Wi-Fi network, then:

    python tools/generate_theme_assets.py civic_ek   # (re)build every trim
    python tools/theme_push.py civic_ek              # push every trim

The side displays fetch the files they need from the P4 the first time the
theme is selected and keep a copy on their own cards.
"""
import argparse
import http.client
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]


def push(host: str, theme: str) -> int:
    folder = ROOT / "sd_themes" / theme
    files = sorted(p for p in folder.iterdir() if p.is_file()) if folder.is_dir() else []
    if not files:
        print(f"No files in {folder}; run tools/generate_theme_assets.py {theme} first")
        return 1
    for path in files:
        data = path.read_bytes()
        connection = http.client.HTTPConnection(host, 80, timeout=60)
        connection.request("POST", f"/api/theme/file?theme={theme}&name={path.name}", body=data,
                           headers={"Content-Type": "application/octet-stream"})
        response = connection.getresponse()
        body = response.read().decode(errors="replace")
        connection.close()
        if response.status != 200:
            print(f"{path.name}: failed ({response.status}) {body}")
            return 1
        stored = json.loads(body).get("size")
        print(f"{path.name}: {stored} bytes stored")
    print(f"{theme} is on the P4's SD card. Pick it in the phone settings (Display > Theme).")
    return 0


def push_all(host: str, theme: str) -> int:
    """civic_ek pushes every civic_ek_<trim> folder."""
    folders = sorted(p.name for p in (ROOT / "sd_themes").glob(f"{theme}_*") if p.is_dir())
    if not folders:
        return push(host, theme)
    for folder in folders:
        if push(host, folder):
            return 1
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("theme", help="folder under sd_themes/, e.g. civic_ek_si, or civic_ek for every trim")
    parser.add_argument("--host", default="192.168.4.1", help="P4 address")
    args = parser.parse_args()
    if (ROOT / "sd_themes" / args.theme).is_dir():
        return push(args.host, args.theme)
    return push_all(args.host, args.theme)


if __name__ == "__main__":
    sys.exit(main())
