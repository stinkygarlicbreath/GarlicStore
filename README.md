# Garlic Store

A small app store for the **Miyoo Mini / Mini Plus** running **OnionOS**.

- **Website:** https://stinkygarlicbreath.github.io/GarlicStore/ (screenshots and download buttons)
- **On the Miyoo:** the *Garlic Store* app lists every app here and installs, updates and removes them over Wi-Fi.

## Install Garlic Store

1. Download `GarlicStore-x.y.z.zip` from the website (or the `downloads` folder here).
2. Unzip it into the `App` folder on the SD card (you get `App/GarlicStore`).
3. Turn on Wi-Fi and open **Apps → Garlic Store**.

Every other app's zip can be installed by hand the same way.

## How the store works

- `store.json` is the list of apps. Garlic Store and the website both read it from GitHub Pages.
- Each app's zip is a GitHub release file (the copy in `downloads/` is what gets uploaded). The zip holds one folder (`<Folder>/launch.sh`, `config.json`, ...) plus a `.shelf_version` file.
- Garlic Store checks the zip's SHA-256 before unpacking it, then copies it over `App/<Folder>`. Files an app made itself (settings, saves) stay when it updates.

## Leonida Map and its data

Leonida Map's zip holds only the app. Its map, pins and photos come from
[GTAVIMap by jeanropke](https://jeanropke.github.io/GTAVIMap/) and are downloaded on the Miyoo itself the first
time the app starts (`tools/setup_data.sh`), for personal use. They are not in this repository. Leonida Map is
unofficial and not affiliated with Rockstar Games or Take-Two Interactive.

## Captain Claw and the game files

Captain Claw's zip holds only the app: a converter that turns a person's own `CLAW.EXE` (version 1.4.4.4) into Miyoo
code on the Miyoo itself, and our screen, sound, music and movie code. No part of the game is in it or in this
repository. It is an unofficial fan project, not affiliated with Monolith Productions or any other owner of the game.
Its music is played with a reduced copy of the FluidR3 GM sound set (MIT) through TinySoundFont (MIT).

## Adding or updating an app

1. Add `apps/<id>/app.json` (name, folder, version, category, summary, description, changes), `icon.png` and `screenshot-N.png` (640×480), and list the id in `apps/order.json`.
2. Build the zip and the index: `python3 tools/build_store.py --pkg <id>=/path/to/package/<Folder>`
3. Publish the release: `python3 tools/publish_releases.py` (needs `gh auth login` as the repo owner). It attaches the zip to a GitHub release and points `store.json` at it, so GitHub counts the downloads.
4. Commit and push `store.json` (and the zip in `downloads/`).

## Download stats

`python3 tools/download_stats.py` prints how many times each app's zip has been downloaded. Only downloads from the
release files count, which is why `store.json` links to them. The website shows the same numbers in a Downloads
section and on each app's card (live from GitHub; hidden until the first release exists).

## Building Garlic Store

Source is in `garlicstore/` (C, SDL2, software drawing at 640×480). `garlicstore/build.sh` cross-compiles with the
`aemiii91/miyoomini-toolchain` Docker image and needs the SDL2 2.0 headers in `garlicstore/third_party/SDL2-include`.
The release zip also bundles `libSDL2-2.0.so.0` (SDL 2.0.18 with the mmiyoo driver, zlib licence) and Mozilla's
CA bundle (`cacert.pem`, MPL 2.0, via certifi). PNG decoding uses [stb_image](https://github.com/nothings/stb)
(public domain / MIT).
