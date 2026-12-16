# Garlic Store

A small app store for the **Miyoo Mini / Mini Plus** running **OnionOS**.

- **Website:** https://stinkygarlicbreath.github.io/GarlicStore/ (screenshots and download buttons)
- **On the Miyoo:** the *Garlic Store* app lists every app here and installs, updates and removes them over Wi-Fi.

## Install Garlic Store

1. Download `GarlicStore-x.y.z.zip` from the website or the [Releases](https://github.com/stinkygarlicbreath/GarlicStore/releases) page.
2. Unzip it into the `App` folder on the SD card (you get `App/GarlicStore`).
3. Turn on Wi-Fi and open **Apps → Garlic Store**.

Every other app's zip can be installed by hand the same way.

## How the store works

- `store.json` is the list of apps. Garlic Store and the website both read it from GitHub Pages.
- Each app's zip is attached to a GitHub release named `<id>-v<version>`. The zip holds one folder (`<Folder>/launch.sh`, `config.json`, ...) plus a `.shelf_version` file.
- Garlic Store checks the zip's SHA-256 before unpacking it, then copies it over `App/<Folder>`. Files an app made itself (settings, saves) stay when it updates.

## Adding or updating an app

1. Add `apps/<id>/app.json` (name, folder, version, category, summary, description, changes), `icon.png` and `screenshot-N.png` (640×480), and list the id in `apps/order.json`.
2. Build the zip and the index: `python3 tools/build_store.py --pkg <id>=/path/to/package/<Folder>`
3. Create the release `<id>-v<version>` with `dist/<Folder>-<version>.zip` attached, then commit `store.json`.

## Building Garlic Store

Source is in `garlicstore/` (C, SDL2, software drawing at 640×480). `garlicstore/build.sh` cross-compiles with the
`aemiii91/miyoomini-toolchain` Docker image and needs the SDL2 2.0 headers in `garlicstore/third_party/SDL2-include`.
The release zip also bundles `libSDL2-2.0.so.0` (SDL 2.0.18 with the mmiyoo driver, zlib licence) and Mozilla's
CA bundle (`cacert.pem`, MPL 2.0, via certifi). PNG decoding uses [stb_image](https://github.com/nothings/stb)
(public domain / MIT).
