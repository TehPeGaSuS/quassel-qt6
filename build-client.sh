#!/usr/bin/env bash
# Build and install the Quassel client (Qt 6) from this checkout.
#   ./build-client.sh [install-prefix]     default: ~/.local
# Uses sudo for the install step only when the prefix isn't writable.
set -euo pipefail
cd "$(dirname "$0")"
. tools/common.sh

prefix="$(resolve_prefix "${1:-}")"
sudo_cmd="$(need_sudo "$prefix")"

configure_and_build client-build "$prefix" \
    -DWANT_QTCLIENT=ON -DWANT_CORE=OFF -DWITH_KDE=OFF
$sudo_cmd cmake --install client-build

if [ -d build-client ]; then
    echo "Note: the old build folder build-client/ is no longer used and can be deleted (rm -rf build-client)."
fi

# Menu entry: the stock one says Exec=quasselclient, which may start a distro
# (Qt 5) client from /usr/bin instead, and menus don't look in custom prefixes.
if [ "$prefix" != /usr ]; then
    apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
    mkdir -p "$apps"
    icon=quassel
    for i in scalable/apps/quassel.svg 256x256/apps/quassel.png 128x128/apps/quassel.png 48x48/apps/quassel.png; do
        [ -e "$prefix/share/icons/hicolor/$i" ] && { icon="$prefix/share/icons/hicolor/$i"; break; }
    done
    sed -e "s|^Exec=quasselclient|Exec=$prefix/bin/quasselclient|" \
        -e "s|^Icon=.*|Icon=$icon|" \
        -e "s|^Name=.*|Name=Quassel IRC (Qt 6)|" \
        "$prefix/share/applications/quasselclient.desktop" > "$apps/quassel-qt6.desktop"
    echo "Menu entry: $apps/quassel-qt6.desktop"
fi

echo
echo "Installed: $prefix/bin/quasselclient"
echo "Themes:    $prefix/share/quassel/stylesheets/quassel-*.qss"
echo "           (Settings > Interface > Set stylesheet; use the Fusion widget style)"
