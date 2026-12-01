#!/bin/sh
# setup-musl.sh — install the musl toolchain (musl-gcc).
#
# Installs musl-tools (Debian/Ubuntu), needed for the static build.
#     ./setup-musl.sh && make
set -e

if command -v musl-gcc >/dev/null 2>&1; then
    echo "musl-gcc already present: $(musl-gcc --version 2>&1 | head -1)"
    exit 0
fi

echo "installing musl-tools ..."
sudo apt-get update -qq
sudo apt-get install -y musl-tools
echo "done: $(musl-gcc --version 2>&1 | head -1)"
