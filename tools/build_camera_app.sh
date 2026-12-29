#!/usr/bin/env bash
# Build the camera app (mainline/android/app) into the files for the system image: build_camera_app.sh OUT.apk
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); app=$p/mainline/android/app; out=$(realpath -m "$1"); key=$p/.keys/camera.jks
sdk=${ANDROID_HOME:-$HOME/Android/Sdk}; bt=$sdk/build-tools/35.0.1; jar=$sdk/platforms/android-34/android.jar
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
umask 077; mkdir -p "$work"/{classes,dex} "$p/.keys"
"$bt/aapt2" compile --dir "$app/res" -o "$work/res.zip"
"$bt/aapt2" link -I "$jar" --manifest "$app/AndroidManifest.xml" -o "$work/app.apk" "$work/res.zip"
javac -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$jar:$bt/core-lambda-stubs.jar" -d "$work/classes" $(find "$app/src" -name '*.java')
"$bt/d8" --release --min-api 33 --lib "$jar" --output "$work/dex" $(find "$work/classes" -name '*.class')
(cd "$work/dex" && zip -q "$work/app.apk" classes.dex)
"$bt/zipalign" -f 4 "$work/app.apk" "$work/aligned.apk"
[ -f "$key" ] || keytool -genkeypair -keystore "$key" -storepass a5100camera -alias camera -keyalg RSA -keysize 2048 -validity 10000 -dname CN=a5100camera 2>/dev/null
"$bt/apksigner" sign --ks "$key" --ks-pass pass:a5100camera --min-sdk-version 33 --out "$work/signed.apk" "$work/aligned.apk"
mkdir -p "$(dirname "$out")"; install -m 644 "$work/signed.apk" "$out"
