#!/bin/sh
# Usage: build.sh <build dir> <version>
# Creates <build dir>/aiote (program) and <build dir>/sdcard (files of the SD card)
set -e
APP=$(cd "$(dirname "$0")" && pwd)
BUILD=$1
VERSION=$2
# Commit of https://github.com/jomjol/AI-on-the-edge-device in upstream/
REVISION=8ce759f0

mkdir -p "$BUILD"
rm -rf "$BUILD/src" "$BUILD/sdcard"
cp -r "$APP/upstream" "$BUILD/src"

# Parts which only make sense on an ESP32, replaced by port/
cd "$BUILD/src/code/components"
rm -f jomjol_wlan/connect_wlan.cpp jomjol_controlGPIO/Rmt* jomjol_controlGPIO/SmartLeds.* jomjol_controlGPIO/Color.* \
    ../main/softAP.cpp

cd "$BUILD/src"
for p in "$APP"/port/patches/*.patch; do
    [ -f "$p" ] || continue
    echo "Applying $(basename "$p")"
    patch -p1 -s < "$p"
done

cmake -S "$APP" -B "$BUILD/cmake" -DSRC="$BUILD/src" -DTFLM="${TFLM:-$APP/third_party/tflite-micro}" -DVERSION="$VERSION" -DREVISION=$REVISION
cmake --build "$BUILD/cmake" -j "${JOBS:-$(nproc)}"
cp "$BUILD/cmake/aiote" "$BUILD/aiote"

# Web interface, same steps as in .github/workflows/build.yaml of the original
cd "$BUILD/src/tools/parameter-tooltip-generator"
mkdir -p ../../html
cp -r ../../sd-card/html/* ../../html/
mkdir -p ../../html/param-tooltips
python3 generate-param-doc-tooltips.py > /dev/null
cd ../..
cp -r sd-card/html/* html/
rm -f html/edit_config_template.html
find html -type f \( -name '*.html' -o -name '*.js' -o -name '*.css' \) -exec sed -i "s/\$COMMIT_HASH/$REVISION/g" {} +
printf '%s\n%s\n' "Release: $VERSION (Commit: $REVISION)" "$REVISION" > html/version.txt
rm -rf sd-card/html
mv html sd-card/html
mv sd-card "$BUILD/sdcard"
