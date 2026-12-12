# Shared helpers for build-client.sh / build-core.sh (sourced, not run).

die() { echo "error: $*" >&2; exit 1; }

# Resolve the install prefix (default ~/.local) to an absolute path.
resolve_prefix() {
    local p="${1:-$HOME/.local}"
    case "$p" in "~"*) p="$HOME${p#\~}";; esac
    realpath -m -- "$p"
}

# Print "sudo" if the prefix (or its nearest existing parent) isn't writable.
need_sudo() {
    local d="$1"
    while [ ! -e "$d" ]; do d="$(dirname "$d")"; done
    if [ -w "$d" ]; then echo ""; else
        command -v sudo >/dev/null || die "$1 is not writable and sudo is not available"
        echo "sudo"
    fi
}

# configure_and_build <build-dir> <prefix> <cmake options...>
configure_and_build() {
    local bdir="$1" prefix="$2"; shift 2
    local gen=()
    command -v ninja >/dev/null && gen=(-G Ninja)
    # Translations live in the po/ submodule.
    if [ -e .git ] && [ ! -e po/CMakeLists.txt ]; then
        git submodule update --init po || echo "warning: could not fetch translations, continuing without them" >&2
    fi
    # Generator can't change on an existing build dir, so only pass it the first time.
    [ -e "$bdir/CMakeCache.txt" ] && gen=()
    cmake -B "$bdir" "${gen[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DWANT_MONO=OFF -DWITH_WEBENGINE=OFF "$@"
    cmake --build "$bdir" -j"$(nproc)"
}
