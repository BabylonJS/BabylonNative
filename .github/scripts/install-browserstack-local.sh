#!/usr/bin/env bash
# Installs BrowserStack Local into the given directory and prints the binary's path.
# The binary receives the BrowserStack access key, so it runs only after BrowserStack's
# GPG-signed checksum file verifies against the pinned key and the archive matches it.
# Key and procedure: https://www.browserstack.com/docs/local-testing/verify-local-binary
set -euo pipefail

destination="$1"
fingerprint="2F33AD14CAECB66DC20CF5F40B2DE38DBDE36F90"
base="https://local-downloads.browserstack.com"
archive="BrowserStackLocal-linux-x64.zip"

mkdir -p "$destination"
cd "$destination"
for file in "$archive" BrowserStackLocal-SHA256SUMS BrowserStackLocal-SHA256SUMS.asc browserstack-public-key.asc; do
    curl --fail --silent --show-error --location "$base/$file" -o "$file"
done

export GNUPGHOME="$destination/gnupg"
mkdir -p -m 700 "$GNUPGHOME"
gpg --batch --quiet --import browserstack-public-key.asc
gpg --batch --status-fd 1 --verify BrowserStackLocal-SHA256SUMS.asc BrowserStackLocal-SHA256SUMS > gpg-status
grep -Eq "^\[GNUPG:\] VALIDSIG .* ${fingerprint}\$" gpg-status ||
    { echo "BrowserStack Local checksums are not signed by key $fingerprint" >&2; exit 1; }
grep " ${archive}\$" BrowserStackLocal-SHA256SUMS | sha256sum --check --strict --quiet

unzip -q -o "$archive"
chmod +x BrowserStackLocal
echo "$destination/BrowserStackLocal"
