#!/bin/sh
# Build and package the plugin (from WSL/Linux).
set -e
cd "$(dirname "$0")"
id=com.dreadchroma.dreadnought
rm -rf dist
mkdir -p "dist/$id.sdPlugin"
GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath \
    -ldflags "-s -w -H windowsgui" -o "dist/$id.sdPlugin/dreaddeck.exe" .
cp -r manifest.json imgs "dist/$id.sdPlugin/"
cd dist
zip -qrX "$id.streamDeckPlugin" "$id.sdPlugin"
