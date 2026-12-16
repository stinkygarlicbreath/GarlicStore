#!/bin/sh
# Garlic Store launcher for OnionOS / RedOnion (App/GarlicStore/launch.sh)
APPDIR="$(cd "$(dirname "$0")" && pwd)"
cd "$APPDIR" || exit 1
rm -f garlicstore.old

# Bundled SDL2 first; its EGL/GLES and MI_* dependencies come from the system folders.
export LD_LIBRARY_PATH="$APPDIR/lib:/config/lib:/mnt/SDCARD/miyoo/lib:/mnt/SDCARD/.tmp_update/lib:/mnt/SDCARD/.tmp_update/lib/parasyte:/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER=mmiyoo
export SDL_AUDIODRIVER=mmiyoo
export HOME="$APPDIR"

# Pause the main menu while the app owns the screen and buttons, and resume it afterwards.
MAINUI_PID="$(pidof MainUI)"
[ -n "$MAINUI_PID" ] && kill -STOP $MAINUI_PID

# Exit code 42 means Garlic Store updated itself: start the new version.
while :; do
    ./garlicstore
    RC=$?
    rm -f garlicstore.old
    [ $RC -eq 42 ] || break
done

[ -n "$MAINUI_PID" ] && kill -CONT $MAINUI_PID
exit $RC
