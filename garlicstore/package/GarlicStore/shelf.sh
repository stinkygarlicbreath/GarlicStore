#!/bin/sh
# Garlic Store helper: downloads and file work for the store app (garlicstore runs it in the background).
#   shelf.sh fetch URL OUT                     download one file
#   shelf.sh getlist LISTFILE                  download "URL OUT" lines (icons, screenshots)
#   shelf.sh install URL SHA256 FOLDER VERSION download an app zip, check it, unpack it into App/FOLDER,
#                                              then run its on_install.sh if it has one
#   shelf.sh remove FOLDER                     run its on_remove.sh if it has one, delete App/FOLDER
#   shelf.sh sizes                             write the size of every App folder to cache/sizes.txt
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

# A Miyoo whose clock is wrong (say, never set, so it thinks it's 2019) fails every secure download with
# "certificate is not yet valid". Set the clock from the internet, then the download can be retried.
fix_clock() {
    echo "shelf: clock is $(date), setting it"
    NTP=/mnt/SDCARD/.tmp_update/bin/ntpdate
    if [ -x "$NTP" ] && $NTP -u -b pool.ntp.org >/dev/null 2>&1; then :; else
        # No NTP: read the time from a web server's Date header (only the time is used from this answer).
        d=$($CURL -sSkI --connect-timeout 10 -m 20 https://raw.githubusercontent.com/ | tr -d '\r' | sed -n 's/^[Dd]ate: [A-Za-z]*, //p' | head -1)
        [ -n "$d" ] || return 1
        date -u -D '%d %b %Y %H:%M:%S' -s "${d% GMT}" >/dev/null || return 1
    fi
    echo "shelf: clock now $(date)"
}
# curl with a retry after fixing the clock when the certificate check fails (curl exit 60)
fetch() { # CURL-ARGS...
    $CURL "$@"; rc=$?
    if [ $rc -eq 60 ] && fix_clock; then $CURL "$@"; rc=$?; fi
    return $rc
}
get() { # URL OUT TIMEOUT
    mkdir -p "$(dirname "$2")"
    fetch -sSfL $CA --connect-timeout 10 -m "${3:-60}" --retry 2 -o "$2.part" "$1" && mv -f "$2.part" "$2"
    rc=$?; rm -f "$2.part"; return $rc
}
check_folder() {
    case "$1" in ""|.*|*/*|*" "*) status "Wah! Bad folder name in the list"; exit 2;; esac
}

case "$1" in
fetch)
    get "$2" "$3" 25 || { status "No Wi-Fi, genius!"; exit 1; } ;;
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
    fetch -sSfL $CA --connect-timeout 15 -m 1800 -o cache/dl.zip "$url" || { rm -f cache/dl.zip; status "WAH! Download flopped. Check Wi-Fi, retry!"; exit 1; }
    status "Checking for cheaters"
    got=$(sha256sum cache/dl.zip | cut -d' ' -f1)
    [ "$got" = "$sum" ] || { rm -f cache/dl.zip; status "Download came busted! Try again."; exit 3; }
    status "Unpacking my loot"
    mkdir -p cache/stage
    unzip -o -q cache/dl.zip -d cache/stage || { rm -rf cache/stage cache/dl.zip; status "Can't unpack! SD card stuffed full?"; exit 4; }
    rm -f cache/dl.zip
    [ -f "cache/stage/$folder/launch.sh" ] || { rm -rf cache/stage; status "No launch.sh! This is not a Miyoo app!"; exit 5; }
    status "Copying, wait-a"
    dest="$APPS/$folder"
    mkdir -p "$dest" || { status "Couldn't create App/$folder"; exit 6; }
    # Updating Garlic Store itself: move the running program aside instead of writing over it.
    if [ "$(cd "$dest" && pwd)" = "$(pwd)" ] && [ -f garlicstore ]; then mv -f garlicstore garlicstore.old; fi
    # Copy over the old version; files the app made itself (settings, saves) stay.
    cp -rf "cache/stage/$folder/." "$dest/" || { rm -rf cache/stage; status "Copy flopped! SD card stuffed full?"; exit 6; }
    echo "$ver" > "$dest/.shelf_version"
    rm -rf cache/stage
    # An app can bring a script that finishes its installation (a game puts itself in the Ports menu, say).
    if [ -f "$dest/on_install.sh" ]; then (cd "$dest" && sh ./on_install.sh) || echo "shelf: on_install.sh of $folder failed"; fi
    sync
    status "Done! Wahaha!" ;;
remove)
    check_folder "$2"
    [ "$(cd "$APPS/$2" 2>/dev/null && pwd)" = "$(pwd)" ] && { status "Garlic Store can't remove itself"; exit 2; }
    [ -d "$APPS/$2" ] || exit 0
    # What on_install.sh put elsewhere is taken away again.
    if [ -f "$APPS/$2/on_remove.sh" ]; then (cd "$APPS/$2" && sh ./on_remove.sh) || echo "shelf: on_remove.sh of $2 failed"; fi
    rm -rf "$APPS/$2" || { status "Couldn't remove App/$2"; exit 1; }
    sync ;;
sizes)
    du -sk "$APPS"/*/ > cache/sizes.part 2>/dev/null
    mv -f cache/sizes.part cache/sizes.txt ;;
*)
    echo "usage: shelf.sh fetch|getlist|install|remove|sizes ..."; exit 2 ;;
esac
