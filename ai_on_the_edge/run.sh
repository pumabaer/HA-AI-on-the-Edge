#!/bin/bash
# Prepares the persistent folder (the "SD card") and keeps the application running
SD=/config
APP=/opt/aiote

opt() { jq -r --arg k "$1" '.[$k] // empty' /data/options.json 2>/dev/null; }

export CAMERA_HOST CAMERA_USER CAMERA_PASSWORD CAMERA_STREAM CAMERA_URL
CAMERA_HOST=$(opt camera_host)
CAMERA_USER=$(opt camera_user)
CAMERA_PASSWORD=$(opt camera_password)
CAMERA_STREAM=$(opt camera_stream)
CAMERA_URL=$(opt camera_url)

ln -sfn "$SD" /sdcard

# Web interface belongs to the version of the add-on. Models are added, existing files are never overwritten.
rm -rf "$SD/html"
cp -r "$APP/sdcard/html" "$SD/html"
if [ ! -f "$SD/config/config.ini" ] && [ -f "$SD/config/config.bak" ]; then
    cp "$SD/config/config.bak" "$SD/config/config.ini"
fi
FIRST=$([ -f "$SD/config/config.ini" ] || echo yes)
mkdir -p "$SD/config" "$SD/demo"
for f in "$APP"/sdcard/config/*; do
    name=$(basename "$f")
    # Example pictures of the setup only on a new installation
    if [ -n "$FIRST" ] || [[ $name == *.tflite ]]; then
        [ -e "$SD/config/$name" ] || cp "$f" "$SD/config/$name"
    fi
done
for f in "$APP"/sdcard/demo/*; do
    [ -e "$SD/demo/$(basename "$f")" ] || cp "$f" "$SD/demo/"
done
[ -f "$SD/wlan.ini" ] || cp "$APP/wlan.ini" "$SD/wlan.ini"

stop() {
    trap - TERM INT
    kill "$PID" 2>/dev/null
    wait "$PID" 2>/dev/null
    exit 0
}
trap stop TERM INT

export AIOTE_RESET_REASON=
while true; do
    "$APP/aiote" &
    PID=$!
    wait "$PID"
    code=$?
    if [ "$code" -eq 42 ]; then
        echo "Restarting application ..."
        AIOTE_RESET_REASON=reboot
    else
        echo "Application ended unexpectedly (code $code), restarting in 10 seconds ..."
        AIOTE_RESET_REASON=crash
        sleep 10 &
        wait $!
    fi
done
