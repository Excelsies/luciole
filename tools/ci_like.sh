#!/usr/bin/env bash
# Runs the unit suite the way the CI container does, without a container: a scratch build whose prefix holds no
# installed copy, media off, the superuser (a user namespace that maps you to root and your sub-ids to the rest),
# no GPU (Mesa's software renderer), and fonts as the image installs them: the Noto and Adwaita directories, no emoji
# font. Extra arguments go to `meson test`, e.g. `tools/ci_like.sh font-preview`. The tool tests (pure Python, no
# build) run first.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
state=${CI_LIKE_DIR:-$root/.tmp/ci}
build=$state/build
fonts=${CI_LIKE_FONTS:-/usr/share/fonts/noto:/usr/share/fonts/Adwaita} # colon separated

for dir in ${fonts//:/ }; do
  [[ -d $dir ]] || echo "warning: font directory $dir does not exist; set CI_LIKE_FONTS" >&2
done
python -m unittest discover -s "$root/tools/tests" -p 'test_*.py'
mkdir -p "$state/home" "$state/font-cache"
if [[ ! -f $build/build.ninja ]]; then
  meson setup "$build" --buildtype=debug --prefix /nonexistent/luciole -Dmedia=disabled -Dtests=enabled -Dwerror=true
fi
ninja -C "$build"

cat > "$state/fonts.conf" <<CONF
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "fonts.dtd">
<fontconfig>
$(for dir in ${fonts//:/ }; do echo "  <dir>$dir</dir>"; done)
  <include ignore_missing="yes">/etc/fonts/conf.d</include>
  <selectfont><rejectfont><glob>*/NotoColorEmoji.ttf</glob></rejectfont></selectfont>
  <cachedir>$state/font-cache</cachedir>
</fontconfig>
CONF

# A private mount view hides removable disks: the places sidebar lists them, a CI container has none.
exec unshare --map-root-user --map-auto --mount \
  sh -c 'if [ -d /run/media ]; then mount -t tmpfs -o mode=755 none /run/media || exit 1; fi; exec "$@"' sh \
  env HOME="$state/home" FONTCONFIG_FILE="$state/fonts.conf" \
  __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json LIBGL_ALWAYS_SOFTWARE=1 \
  GALLIUM_DRIVER=llvmpipe \
  meson test -C "$build" --no-rebuild --print-errorlogs "$@"
