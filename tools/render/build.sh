#!/bin/sh
# Builds the offline render harness next to its source.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
sdk="$here/../../vendor/mpc-plugin-builder-sdk"
clang++ -std=c++17 -O2 -Wall -Wextra -I"$sdk/framework" "$here/render.cpp" -o "$here/render"
echo "built $here/render"
