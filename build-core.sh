#!/usr/bin/env bash
# Build and install the Quassel core (Qt 6) from this checkout.
#   ./build-core.sh [install-prefix]       default: ~/.local
# Uses sudo for the install step only when the prefix isn't writable.
set -euo pipefail
cd "$(dirname "$0")"
. tools/common.sh

prefix="$(resolve_prefix "${1:-}")"
sudo_cmd="$(need_sudo "$prefix")"

configure_and_build core-build "$prefix" \
    -DWANT_CORE=ON -DWANT_QTCLIENT=OFF
$sudo_cmd cmake --install core-build

if [ -d build-core ]; then
    echo "Note: the old build folder build-core/ is no longer used and can be deleted (rm -rf build-core)."
fi

cat <<MSG

Installed: $prefix/bin/quasselcore
Run it:    $prefix/bin/quasselcore --configdir ~/.config/quassel-irc.org --port 4242
systemd:   ExecStart=$prefix/bin/quasselcore --configdir %h/.config/quassel-irc.org --port 4242
Restart a running core after every install to load the new binary.
MSG
