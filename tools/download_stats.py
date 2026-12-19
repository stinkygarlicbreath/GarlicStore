#!/usr/bin/env python3
"""Show how many times each app has been downloaded (GitHub counts release-file downloads).

Usage: python3 tools/download_stats.py     (public data, no sign-in needed)
"""
import json, urllib.request

REPO = "stinkygarlicbreath/GarlicStore"


def main():
    releases, page = [], 1
    while True:
        url = f"https://api.github.com/repos/{REPO}/releases?per_page=100&page={page}"
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "garlic-stats"})) as r:
            batch = json.load(r)
        releases += batch
        if len(batch) < 100:
            break
        page += 1
    totals, grand = {}, 0
    for rel in releases:
        for a in rel["assets"]:
            if not a["name"].endswith(".zip"):
                continue
            app = a["name"].rsplit("-", 1)[0]
            totals[app] = totals.get(app, 0) + a["download_count"]
            grand += a["download_count"]
            print(f"{a['name']:<28}{a['download_count']:>6}")
    if not releases:
        print("No releases yet. Run tools/publish_releases.py first.")
        return
    print("-" * 34)
    for app, n in sorted(totals.items()):
        print(f"{app:<28}{n:>6}")
    print(f"{'All apps':<28}{grand:>6}")


if __name__ == "__main__":
    main()
