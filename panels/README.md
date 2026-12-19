# Panels (Miyoo Mini Plus app #18)

Comic, zine and manga reader. SDL2 (bundled), 640x480, RGB565 software drawing, 19px Nunito UI.

- Formats: CBZ/ZIP (own reader, stb_image inflate), CBR/RAR 1.5-5.0 (dmc_unrar), folders of pictures.
  Pictures: JPEG, PNG, GIF, BMP (stb_image), WebP (libwebp decoder). No PDF.
- Comics live in `/mnt/SDCARD/Comics` (folders are browsed; a folder holding pictures is a book).
  On first start launch.sh creates it and copies the original sample comics from `samples/`.
- Manga (right to left) turns on by itself from ComicInfo.xml `<Manga>YesAndRightToLeft</Manga>` or "manga" in the path; Y toggles it per book.
- A worker thread (src/cache.c) decodes the current page, then the next two, the previous one and one more,
  and builds each page's screen-sized view, so page turns are just a copy. Pages are kept at most 1920 px wide / 2.8 MP.
- Saves: `panels.cfg` (settings, last book), `progress.tsv` (page and direction per book), covers in `thumbs/`.
- Build for the device: `./build.sh` (Docker, aemiii91/miyoomini-toolchain). Desktop test: `make host`.
- Host test: `PANELS_ROOT=dir PANELS_SCRIPT=script PANELS_SURFACE=1 SDL_VIDEODRIVER=dummy ./build/panels-host`
  (commands: tap BTN, hold BTN frames, wait N, settle, open PATH, shot file.bmp, quit).
- Samples: `python3 tools/make_samples.py OUT` (original drawings; needs `rar` for the CBR ones). Icon: `tools/make_icon.py`.

Controls (reader): Left/Right turn page (swapped in manga mode; pan first when zoomed), Up/Down scroll,
A next screen then next page, B library, X fit width / whole page, Y manga mode, L1/R1 zoom (with the page bar open: 10 pages),
L2/R2 previous/next book, SELECT page bar, START settings (direction, fit, zoom, turn screen, trim margins, go to page), MENU quit.

License: GPL-2.0-or-later (because of dmc_unrar). See THIRD_PARTY.md.
