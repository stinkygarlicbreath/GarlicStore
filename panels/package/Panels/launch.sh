#!/bin/sh
# Panels launcher for OnionOS / RedOnion (App/Panels/launch.sh)
APPDIR="$(cd "$(dirname "$0")" && pwd)"
cd "$APPDIR" || exit 1

# Bundled SDL2 first; its EGL/GLES and MI_* dependencies come from the system folders.
export LD_LIBRARY_PATH="$APPDIR/lib:/config/lib:/mnt/SDCARD/miyoo/lib:/mnt/SDCARD/.tmp_update/lib:/mnt/SDCARD/.tmp_update/lib/parasyte:/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER=mmiyoo
export SDL_AUDIODRIVER=mmiyoo
export HOME="$APPDIR"

# First start: make the Comics folder and put the sample comics in it.
if [ ! -d /mnt/SDCARD/Comics ] && [ -d "$APPDIR/samples" ]; then
    mkdir -p "/mnt/SDCARD/Comics/Samples/Manga"
    cp "$APPDIR/samples/"*.cbz "/mnt/SDCARD/Comics/Samples/" 2>/dev/null
    cp "$APPDIR/samples/"*.cbr "/mnt/SDCARD/Comics/Samples/Manga/" 2>/dev/null
fi

# Pause the main menu while the app owns the screen and buttons, and resume it afterwards.
MAINUI_PID="$(pidof MainUI)"
[ -n "$MAINUI_PID" ] && kill -STOP $MAINUI_PID

./panels
RC=$?

[ -n "$MAINUI_PID" ] && kill -CONT $MAINUI_PID
exit $RC
