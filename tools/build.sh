#!/usr/bin/env bash
# Usage: build.sh <config.json> <out.apk>   Builds the uploader for Android 2.3 (API 10).
set -euo pipefail
config=$(realpath "$1"); out=$(realpath -m "$2")
app=$(cd "$(dirname "$0")/../app" && pwd)
sdk=${ANDROID_HOME:-$HOME/Android/Sdk}; bt=$sdk/build-tools/35.0.1; jar=$sdk/platforms/android-10/android.jar
key=$app/../.keys/photosync.jks
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
umask 077
mkdir -p "$work/assets" "$work/classes" "$work/dex" "$(dirname "$key")" "$(dirname "$out")"
cp "$config" "$work/assets/config.json"
"$bt/aapt2" compile --dir "$app/res" -o "$work/res.zip"
"$bt/aapt2" link -I "$jar" --manifest "$app/AndroidManifest.xml" -A "$work/assets" -o "$work/app.apk" "$work/res.zip"
javac -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$jar" -d "$work/classes" $(find "$app/src" -name '*.java')
"$bt/d8" --release --min-api 10 --lib "$jar" --output "$work/dex" $(find "$work/classes" -name '*.class')
(cd "$work/dex" && zip -q "$work/app.apk" classes.dex)
"$bt/zipalign" -f 4 "$work/app.apk" "$work/aligned.apk"
[ -f "$key" ] || keytool -genkeypair -keystore "$key" -storepass photosync -alias photosync -keyalg RSA -keysize 2048 -validity 10000 -dname CN=photosync 2>/dev/null
"$bt/apksigner" sign --ks "$key" --ks-pass pass:photosync --min-sdk-version 10 --v1-signing-enabled true --v2-signing-enabled false --v3-signing-enabled false --out "$out" "$work/aligned.apk"
"$bt/apksigner" verify --min-sdk-version 10 "$out" && echo "built $out"
