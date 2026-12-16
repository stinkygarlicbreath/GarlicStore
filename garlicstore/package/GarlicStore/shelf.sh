#!/bin/sh
# Garlic Store helper: downloads and file work for the store app (garlicstore runs it in the background).
#   shelf.sh fetch URL OUT                     download one file
#   shelf.sh getlist LISTFILE                  download "URL OUT" lines (icons, screenshots)
#   shelf.sh install URL SHA256 FOLDER VERSION download an app zip, check it, unpack it into App/FOLDER
#   shelf.sh remove FOLDER                     delete App/FOLDER
# Progress for the screen goes into cache/status.txt.
cd "$(dirname "$0")" || exit 1
APPS="${SHELF_APPS_DIR:-/mnt/SDCARD/App}"
export LD_LIBRARY_PATH="/mnt/SDCARD/miyoo/lib:/config/lib:/mnt/SDCARD/.tmp_update/lib:/mnt/SDCARD/.tmp_update/lib/parasyte:/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
CURL=/mnt/SDCARD/.tmp_update/bin/curl
[ -x "$CURL" ] || CURL=curl
CA=""
[ -f cacert.pem ] && CA="--cacert cacert.pem"
mkdir -p cache

status() { echo "$*" > cache/status.txt; }
get() { # URL OUT TIMEOUT
    mkdir -p "$(dirname "$2")"
    $CURL -sSfL $CA --connect-timeout 10 -m "${3:-60}" --retry 2 -o "$2.part" "$1" && mv -f "$2.part" "$2"
    rc=$?; rm -f "$2.part"; return $rc
}
check_folder() {
    case "$1" in ""|.*|*/*|*" "*) status "Bad folder name in the store list"; exit 2;; esac
}

case "$1" in
fetch)
    get "$2" "$3" 25 || { status "No connection"; exit 1; } ;;
getlist)
    while read -r url out; do
        [ -n "$url" ] && [ -n "$out" ] || continue
        get "$url" "$out" 30 || echo "shelf: could not get $url"
    done < "$2" ;;
install)
    url=$2 sum=$3 folder=$4 ver=$5
    check_folder "$folder"
    rm -rf cache/stage cache/dl.zip
    status "Downloading"
    $CURL -sSfL $CA --connect-timeout 15 -m 1800 -o cache/dl.zip "$url" || { rm -f cache/dl.zip; status "Download failed. Check your Wi-Fi and try again."; exit 1; }
    status "Checking"
    got=$(sha256sum cache/dl.zip | cut -d' ' -f1)
    [ "$got" = "$sum" ] || { rm -f cache/dl.zip; status "The download was damaged. Please try again."; exit 3; }
    status "Unpacking"
    mkdir -p cache/stage
    unzip -o -q cache/dl.zip -d cache/stage || { rm -rf cache/stage cache/dl.zip; status "Couldn't unpack the app. Is the SD card full?"; exit 4; }
    rm -f cache/dl.zip
    [ -f "cache/stage/$folder/launch.sh" ] || { rm -rf cache/stage; status "This download isn't a Miyoo app (no launch.sh)."; exit 5; }
    status "Copying"
    dest="$APPS/$folder"
    mkdir -p "$dest" || { status "Couldn't create App/$folder"; exit 6; }
    # Updating Garlic Store itself: move the running program aside instead of writing over it.
    if [ "$(cd "$dest" && pwd)" = "$(pwd)" ] && [ -f garlicstore ]; then mv -f garlicstore garlicstore.old; fi
    # Copy over the old version; files the app made itself (settings, saves) stay.
    cp -rf "cache/stage/$folder/." "$dest/" || { rm -rf cache/stage; status "Copying failed. Is the SD card full?"; exit 6; }
    echo "$ver" > "$dest/.shelf_version"
    rm -rf cache/stage
    sync
    status "Done" ;;
remove)
    check_folder "$2"
    [ "$(cd "$APPS/$2" 2>/dev/null && pwd)" = "$(pwd)" ] && { status "Garlic Store can't remove itself"; exit 2; }
    [ -d "$APPS/$2" ] || exit 0
    rm -rf "$APPS/$2" || { status "Couldn't remove App/$2"; exit 1; }
    sync ;;
*)
    echo "usage: shelf.sh fetch|getlist|install|remove ..."; exit 2 ;;
esac
