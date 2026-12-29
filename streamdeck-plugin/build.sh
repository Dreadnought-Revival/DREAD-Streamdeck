#!/bin/sh
# Build and package the plugin (from WSL/Linux).
# Usage: ./build.sh [version]   e.g. 0.1.0; without it manifest.json decides.
set -e
cd "$(dirname "$0")"
id=com.dreadchroma.dreadnought
version=${1:-}
if [ -n "$version" ] && ! echo "$version" | grep -Eqx '[0-9]+\.[0-9]+\.[0-9]+'; then
    echo "version must look like 0.1.0, got: $version" >&2
    exit 1
fi
rm -rf dist
mkdir -p "dist/$id.sdPlugin"
GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath \
    -ldflags "-s -w -H windowsgui" -o "dist/$id.sdPlugin/dreaddeck.exe" .
cp -r manifest.json imgs "dist/$id.sdPlugin/"
if [ -n "$version" ]; then # Stream Deck wants four numbers
    sed -i "s/^  \"Version\": \".*\"/  \"Version\": \"$version.0\"/" "dist/$id.sdPlugin/manifest.json"
    grep -q "\"Version\": \"$version.0\"" "dist/$id.sdPlugin/manifest.json"
fi
cd dist
zip -qrX "$id.streamDeckPlugin" "$id.sdPlugin"
