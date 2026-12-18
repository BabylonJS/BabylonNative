#!/usr/bin/env bash
# Makes sure Android SDK packages (for example "ndk;29.0.14206865") are installed. CI pins versions
# that the GitHub runner image already includes, so this normally downloads nothing. If an image
# update drops a pinned package, the script downloads it and retries failed downloads: sdkmanager
# doesn't retry, and Google's servers sometimes return a truncated archive, which fails the job with
# "Archive is not a ZIP archive" or "Error on ZipFile unknown archive".
set -euo pipefail

if [[ $# -eq 0 ]]; then
    echo "Usage: $0 <package>..." >&2
    exit 2
fi

missing_packages() {
    for package in "$@"; do
        # Package "a;b;c" installs to $ANDROID_HOME/a/b/c, which contains source.properties.
        if [[ ! -f "$ANDROID_HOME/${package//;//}/source.properties" ]]; then
            echo "$package"
        fi
    done
}

mapfile -t packages < <(missing_packages "$@")
if [[ ${#packages[@]} -eq 0 ]]; then
    echo "Already installed: $*"
    exit 0
fi
echo "::notice::Downloading Android SDK packages that the runner image doesn't include: ${packages[*]}"

sdkmanager="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
attempts=3

for attempt in $(seq 1 "$attempts"); do
    if echo "y" | "$sdkmanager" --install "${packages[@]}"; then
        mapfile -t missing < <(missing_packages "${packages[@]}")
        if [[ ${#missing[@]} -eq 0 ]]; then
            exit 0
        fi
        echo "::warning::sdkmanager succeeded but didn't install: ${missing[*]}"
    fi

    if [[ "$attempt" -lt "$attempts" ]]; then
        delay=$((attempt * 15))
        echo "::warning::Android SDK package install failed (attempt $attempt of $attempts); retrying in ${delay}s."
        sleep "$delay"
    fi
done

echo "::error::Couldn't install Android SDK packages after $attempts attempts: ${packages[*]}"
exit 1
