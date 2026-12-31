# Garlic Store

Wahaha! THE greatest little app store for the **Miyoo Mini / Mini Plus** running **OnionOS**.

- **Website:** https://stinkygarlicbreath.github.io/GarlicStore/ (screenshots and download buttons)
- **On the Miyoo:** the *Garlic Store* app lists every app here and installs, updates and removes them over Wi-Fi.

## The apps

<!-- APPS -->
### <img src="apps/GarlicStore/icon.png" width="36" height="36" align="center" alt=""> Garlic Store

THE greatest store! Get, update, trash apps  
*Tools · v1.3.0 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/GarlicStore-1.3.0.zip)

<p>
  <img src="apps/GarlicStore/screenshot-1.png" width="270" alt="Garlic Store screenshot 1">
  <img src="apps/GarlicStore/screenshot-2.png" width="270" alt="Garlic Store screenshot 2">
  <img src="apps/GarlicStore/screenshot-3.png" width="270" alt="Garlic Store screenshot 3">
</p>

### <img src="apps/PocketChange/icon.png" width="36" height="36" align="center" alt=""> Pocket Change

Count your money! Tips, currency and cheap deals  
*Utilities · v1.0.0 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/PocketChange-1.0.0.zip)

<p>
  <img src="apps/PocketChange/screenshot-1.png" width="270" alt="Pocket Change screenshot 1">
  <img src="apps/PocketChange/screenshot-2.png" width="270" alt="Pocket Change screenshot 2">
  <img src="apps/PocketChange/screenshot-3.png" width="270" alt="Pocket Change screenshot 3">
  <img src="apps/PocketChange/screenshot-4.png" width="270" alt="Pocket Change screenshot 4">
</p>

### <img src="apps/LeonidaMap/icon.png" width="36" height="36" align="center" alt=""> Leonida Map

Unofficial GTA VI map. Hunt the pins, tick 'em off!  
*Maps · v1.1.0 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/LeonidaMap-1.1.0.zip)

<p>
  <img src="apps/LeonidaMap/screenshot-1.png" width="270" alt="Leonida Map screenshot 1">
  <img src="apps/LeonidaMap/screenshot-2.png" width="270" alt="Leonida Map screenshot 2">
  <img src="apps/LeonidaMap/screenshot-3.png" width="270" alt="Leonida Map screenshot 3">
</p>

### <img src="apps/Panels/icon.png" width="36" height="36" align="center" alt=""> Panels

Comics and manga, for big-brain readers like me  
*Reading · v1.1.1 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/Panels-1.1.1.zip)

<p>
  <img src="apps/Panels/screenshot-1.png" width="270" alt="Panels screenshot 1">
  <img src="apps/Panels/screenshot-2.png" width="270" alt="Panels screenshot 2">
  <img src="apps/Panels/screenshot-3.png" width="270" alt="Panels screenshot 3">
  <img src="apps/Panels/screenshot-4.png" width="270" alt="Panels screenshot 4">
</p>

### <img src="apps/CaptainClaw/icon.png" width="36" height="36" align="center" alt=""> Captain Claw

Bring your own 1997 pirate cat game, matey-a!  
*Games · v1.0.3 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/CaptainClaw-1.0.3.zip)

<p>
  <img src="apps/CaptainClaw/screenshot-1.png" width="270" alt="Captain Claw screenshot 1">
  <img src="apps/CaptainClaw/screenshot-2.png" width="270" alt="Captain Claw screenshot 2">
  <img src="apps/CaptainClaw/screenshot-3.png" width="270" alt="Captain Claw screenshot 3">
</p>

### <img src="apps/VampireSurvivors/icon.png" width="36" height="36" align="center" alt=""> Vampire Survivors

You need your own PC copy from Steam. No game inside!  
*Games · v0.9.3 · by wariobro* · [Download](https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/downloads/VampireSurvivors-0.9.3.zip)

<p>
  <img src="apps/VampireSurvivors/screenshot-1.png" width="270" alt="Vampire Survivors screenshot 1">
  <img src="apps/VampireSurvivors/screenshot-2.png" width="270" alt="Vampire Survivors screenshot 2">
</p>
<!-- /APPS -->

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
code on the Miyoo itself, and our screen, sound, music and movie code. No part of the game is in the download (one
screenshot here shows it running). It is an unofficial fan project, not affiliated with Monolith Productions or any other owner of the game.
Its music is played with a reduced copy of the FluidR3 GM sound set (MIT) through TinySoundFont (MIT).

## Vampire Survivors and the game files

Vampire Survivors' zip holds only the app: the program, and a converter that turns a person's own copy of the game (Steam's
`old-engine` version) into what the Miyoo needs, on the Miyoo itself. No part of the game is in the download. The program is
based on an open-source rebuild (MIT); its notices are in the app's `licenses` folder. It is an unofficial fan project, not
affiliated with poncle.

## Adding or updating an app

1. Add `apps/<id>/app.json` (name, folder, version, category, summary, description, changes), `icon.png` and `screenshot-N.png` (640×480), and list the id in `apps/order.json`.
2. Build the zip and the index: `python3 tools/build_store.py --pkg <id>=/path/to/package/<Folder>`
3. Refresh the screenshots on the GitHub page: `python3 tools/readme_apps.py`
4. Publish the release: `python3 tools/publish_releases.py` (needs `gh auth login` as the repo owner). It attaches the zip to a GitHub release and points `store.json` at it, so GitHub counts the downloads.
5. Commit and push `store.json`, `README.md` (and the zip in `downloads/`).

### Games in the Ports menu

If a package has an `on_install.sh`, Garlic Store (1.2.4 and later) runs it right after copying the app, inside the app's
folder; `on_remove.sh` runs before the app is deleted. Captain Claw uses them to add its shortcut to OnionOS's Ports menu
and to leave the Apps menu (it renames its `config.json` to `config.hidden.json` and creates a file named `in_ports`).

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
