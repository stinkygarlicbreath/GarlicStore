#!/usr/bin/env python3
"""Build the store: zip each app's package folder and write store.json.

Usage:
  python3 tools/build_store.py --pkg PocketChange=/path/to/package/PocketChange [--pkg ...]
                               [--download-base URL] [--store-url URL]

For each app in apps/<id>/app.json whose package folder is given with --pkg, this writes
downloads/<Folder>-<version>.zip (the folder at the top of the zip, plus a .shelf_version file)
and fills in its size and sha256. Apps without --pkg keep the size/sha256 already in store.json.
Each zip is downloaded from its GitHub release (so GitHub counts the downloads); publish the releases with
tools/publish_releases.py. --download-base overrides the URL, e.g. for testing.
"""
import argparse, hashlib, json, os, sys, zipfile

REPO = "stinkygarlicbreath/GarlicStore"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP = {"log.txt", ".DS_Store", "Thumbs.db"}
SKIP_DIRS = {"cache", "__pycache__", ".git"}


def make_zip(pkg_dir, folder, version, out):
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for base, dirs, files in os.walk(pkg_dir):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
            for f in sorted(files):
                if f in SKIP or f.endswith(".cfg") or f == ".shelf_version":
                    continue
                full = os.path.join(base, f)
                rel = os.path.relpath(full, pkg_dir)
                zi = zipfile.ZipInfo(f"{folder}/{rel}", date_time=(2026, 1, 1, 0, 0, 0))
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = (0o755 if (f.endswith(".sh") or os.access(full, os.X_OK)) else 0o644) << 16
                with open(full, "rb") as fh:
                    z.writestr(zi, fh.read())
        zi = zipfile.ZipInfo(f"{folder}/.shelf_version", date_time=(2026, 1, 1, 0, 0, 0))
        z.writestr(zi, version + "\n")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", action="append", default=[], help="ID=path to the app's package folder")
    ap.add_argument("--download-base", help="use this instead of GitHub release URLs (for testing)")
    ap.add_argument("--out", default=os.path.join(ROOT, "store.json"))
    args = ap.parse_args()
    pkgs = dict(p.split("=", 1) for p in args.pkg)

    old = {}
    if os.path.exists(args.out):
        with open(args.out) as f:
            old = {a["id"]: a for a in json.load(f).get("apps", [])}
    with open(os.path.join(ROOT, "apps", "order.json")) as f:
        order = json.load(f)

    os.makedirs(os.path.join(ROOT, "downloads"), exist_ok=True)
    apps = []
    for app_id in order:
        with open(os.path.join(ROOT, "apps", app_id, "app.json")) as f:
            meta = json.load(f)
        meta["id"] = app_id
        folder, ver = meta["folder"], meta["version"]
        zip_name = f"{folder}-{ver}.zip"
        if app_id in pkgs:
            out = os.path.join(ROOT, "downloads", zip_name)
            make_zip(pkgs[app_id], folder, ver, out)
            meta["size"], meta["sha256"] = os.path.getsize(out), sha256(out)
            print(f"{app_id} {ver}: {zip_name} {meta['size']} bytes")
        elif app_id in old and old[app_id].get("version") == ver:
            meta["size"], meta["sha256"] = old[app_id]["size"], old[app_id]["sha256"]
        else:
            sys.exit(f"{app_id} {ver}: no package given and no earlier build of this version")
        if args.download_base:
            meta["download"] = args.download_base.rstrip("/") + "/" + zip_name
        else:
            owner, name = REPO.split("/")
            meta["download"] = f"https://github.com/{owner}/{name}/releases/download/{folder}-v{ver}/{zip_name}"
        base = f"apps/{app_id}/"
        meta["icon"] = base + "icon.png"
        shots = sorted(f for f in os.listdir(os.path.join(ROOT, "apps", app_id)) if f.startswith("screenshot") and f.endswith(".png"))
        meta["screenshots"] = [base + s for s in shots]
        for h in meta.get("history", []):   # the app's story: pictures are files in its apps/<id>/ folder
            if h.get("image"):
                h["image"] = base + h["image"]
        apps.append(meta)

    store = {
        "name": "Garlic Store",
        "format": 1,
        "homepage": f"https://{REPO.split('/')[0]}.github.io/{REPO.split('/')[1]}/",
        "apps": apps,
    }
    with open(args.out, "w") as f:
        json.dump(store, f, indent=2)
        f.write("\n")
    print("wrote", args.out)


if __name__ == "__main__":
    main()
