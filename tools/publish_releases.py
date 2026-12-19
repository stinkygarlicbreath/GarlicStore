#!/usr/bin/env python3
"""Publish each app's current zip as a GitHub release, so GitHub counts its downloads.

Usage (needs the GitHub CLI, signed in as the repo owner: `gh auth login`):
  python3 tools/publish_releases.py            # create the missing releases
  python3 tools/publish_releases.py --dry-run  # only show what it would do

For every app in store.json it makes a release tagged <Folder>-v<version> (for example GarlicStore-v1.2.3)
with downloads/<Folder>-<version>.zip attached, unless that release already exists. Then it points each
app's "download" in store.json at the release file. Commit and push store.json afterwards.
Run it before pushing store.json: Garlic Store reads that file from GitHub, so the release has to exist first.
"""
import json, os, subprocess, sys

REPO = "stinkygarlicbreath/GarlicStore"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STORE = os.path.join(ROOT, "store.json")


def gh(*args, check=True):
    return subprocess.run(["gh", *args], capture_output=True, text=True, check=check)


def main():
    dry = "--dry-run" in sys.argv
    with open(STORE) as f:
        store = json.load(f)
    for app in store["apps"]:
        folder, ver = app["folder"], app["version"]
        tag, zip_name = f"{folder}-v{ver}", f"{folder}-{ver}.zip"
        path = os.path.join(ROOT, "downloads", zip_name)
        if not os.path.exists(path):
            sys.exit(f"missing {path}: build it first with tools/build_store.py")
        exists = gh("release", "view", tag, "--repo", REPO, check=False).returncode == 0
        if exists:
            print(f"{tag}: release already there")
        elif dry:
            print(f"{tag}: would create the release with {zip_name}")
        else:
            gh("release", "create", tag, path, "--repo", REPO, "--target", "main",
               "--title", f"{app['name']} {ver}",
               "--notes", f"{app['name']} {ver} for the Miyoo Mini (OnionOS). Install it from Garlic Store, "
                          f"or unzip it into the SD card's App folder.")
            print(f"{tag}: release created")
        app["download"] = f"https://github.com/{REPO}/releases/download/{tag}/{zip_name}"
    if dry:
        print("dry run: store.json not changed")
        return
    with open(STORE, "w") as f:
        json.dump(store, f, indent=2)
        f.write("\n")
    print("store.json now points at the releases. Commit and push it.")


if __name__ == "__main__":
    main()
