#!/bin/sh
# Fetches the inMusic MPC Plugin SDK at the commit these plugins were built against and
# Steinberg's VST3 SDK (MIT; VSTGUI is BSD-3) at the tag the desktop build uses, then builds
# the render harness. Safe to rerun.
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
sdk="$root/vendor/mpc-plugin-builder-sdk"
commit=c2a720c87dd68cec2d95fe0382099f9b279c3707
if [ ! -d "$sdk/.git" ]; then
  mkdir -p "$root/vendor"
  git clone https://github.com/inmusic-software/mpc-plugin-builder-sdk.git "$sdk"
fi
git -C "$sdk" fetch -q origin "$commit" 2>/dev/null || true
git -C "$sdk" checkout -q "$commit"
vst3="$root/vendor/vst3sdk"
vst3tag=v3.8.1_build_84
if [ ! -d "$vst3/.git" ]; then
  git clone -q --depth 1 --branch "$vst3tag" https://github.com/steinbergmedia/vst3sdk.git "$vst3"
fi
git -C "$vst3" fetch -q --depth 1 origin tag "$vst3tag" 2>/dev/null || true
git -C "$vst3" checkout -q "$vst3tag"
git -C "$vst3" submodule update -q --init --depth 1 base cmake pluginterfaces public.sdk vstgui4
python3 -m venv "$root/.venv" 2>/dev/null || true
"$root/.venv/bin/pip" install -q numpy scipy pillow fonttools
sh "$root/tools/render/build.sh"
echo "MPC SDK at $commit, VST3 SDK at $vst3tag, venv and render harness ready."
