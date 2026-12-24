#!/usr/bin/env bash
set -euo pipefail

project="${1:?Expected Gradle project directory}"
engine="${2:?Expected JavaScript engine}"
destination="${3:?Expected artifact directory}"
component="${4:-JsRuntimeHost}"

bash "$(dirname "$0")/install-android-sdk-packages.sh" "ndk;27.3.13750724"
bash "$project/gradlew" -p "$project" -PabiFilters=x86_64 -PndkVersion=27.3.13750724 \
    "-PjsEngine=$engine" "-PtestComponent=$component" assembleDebug assembleDebugAndroidTest

mkdir -p "$destination"
cp "$project/app/build/outputs/apk/debug/app-debug.apk" "$destination/app.apk"
cp "$project/app/build/outputs/apk/androidTest/debug/app-debug-androidTest.apk" "$destination/tests.apk"
