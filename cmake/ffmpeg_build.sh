#!/usr/bin/env bash
# Construit FFmpeg en bibliothèques statiques et l'installe dans un préfixe.
# Appelé par cmake/ffmpeg.cmake, à la configuration, quand le préfixe ne
# porte pas encore la construction voulue.
#
#   ffmpeg_build.sh SOURCES TRAVAIL PRÉFIXE TÂCHES SYSTÈME ARCHS CIBLE_MACOS CC -- OPTIONS...
#
# SYSTÈME : linux, macos ou windows. ARCHS : architectures macOS séparées
# par des « ; » (une passe chacune, réunies par lipo), ignoré ailleurs.
# CIBLE_MACOS : version minimale de macOS. CC : compilateur C (Linux et
# macOS ; sous Windows, cl, pris dans l'environnement de Visual Studio).
# OPTIONS : passées telles quelles à configure.

set -euo pipefail

if [ $# -lt 9 ] || [ "$9" != "--" ]; then
    echo "usage : $0 SOURCES TRAVAIL PRÉFIXE TÂCHES SYSTÈME ARCHS CIBLE_MACOS CC -- OPTIONS..." >&2
    exit 2
fi
src=$1 work=$2 prefix=$3 jobs=$4 system=$5 archs=$6 macos_target=$7 cc=$8
shift 9

# Sous MSYS2, les chemins arrivent de CMake à la manière de Windows.
if command -v cygpath > /dev/null; then
    src=$(cygpath -u "$src")
    work=$(cygpath -u "$work")
    prefix=$(cygpath -u "$prefix")
fi

libs="libavformat libavcodec libswscale libavutil"
# Bibliothèques statiques en libavcodec.a, sauf sous Windows : avcodec.lib.
libpref=lib libsuf=.a
if [ "$system" = windows ]; then
    libpref= libsuf=.lib
fi

# Une passe : configure, make, make install, dans son propre dossier.
build_one() {
    local build_dir=$1 install_dir=$2
    shift 2
    rm -rf "$build_dir" "$install_dir"
    mkdir -p "$build_dir"
    (
        cd "$build_dir"
        if ! "$src/configure" --prefix="$install_dir" "$@"; then
            # Le détail de l'échec n'est que dans ffbuild/config.log.
            tail -n 40 ffbuild/config.log >&2 || true
            exit 1
        fi
        make -j"$jobs"
        make install
    )
}

case "$system" in
linux)
    build_one "$work/build" "$prefix" --cc="$cc" --enable-pic "$@"
    ;;
macos)
    IFS=';' read -r -a arch_list <<< "$archs"
    if [ ${#arch_list[@]} -eq 1 ]; then
        build_one "$work/build" "$prefix" --cc="$cc" --arch="${arch_list[0]}" \
            --extra-cflags="-arch ${arch_list[0]} -mmacosx-version-min=$macos_target" \
            --extra-ldflags="-arch ${arch_list[0]} -mmacosx-version-min=$macos_target" "$@"
    else
        # Une passe par architecture, chacune en compilation croisée : la
        # machine ne sait pas exécuter ce qu'elle produit pour l'autre.
        for arch in "${arch_list[@]}"; do
            build_one "$work/build-$arch" "$work/install-$arch" --cc="$cc" \
                --enable-cross-compile --target-os=darwin --arch="$arch" \
                --extra-cflags="-arch $arch -mmacosx-version-min=$macos_target" \
                --extra-ldflags="-arch $arch -mmacosx-version-min=$macos_target" "$@"
        done
        rm -rf "$prefix"
        mkdir -p "$prefix/lib"
        # Un seul jeu d'en-têtes pour les deux architectures : diff vérifie
        # qu'ils sont bien identiques (avconfig.h compris), plutôt que de le
        # supposer, et arrête la construction sinon.
        cp -R "$work/install-${arch_list[0]}/include" "$prefix/include"
        for arch in "${arch_list[@]:1}"; do
            diff -r "$work/install-${arch_list[0]}/include" "$work/install-$arch/include"
        done
        for lib in $libs; do
            inputs=()
            for arch in "${arch_list[@]}"; do
                inputs+=("$work/install-$arch/lib/$lib.a")
            done
            lipo -create "${inputs[@]}" -output "$prefix/lib/$lib.a"
        done
        cp -R "$work/install-${arch_list[0]}/lib/pkgconfig" "$prefix/lib/pkgconfig"
    fi
    ;;
windows)
    # /usr/bin/link de MSYS2 masque celui de Visual Studio : le dossier de
    # cl passe devant.
    if ! command -v cl > /dev/null; then
        echo "cl introuvable : lancer CMake depuis l'invite « x64 Native Tools » de Visual Studio" >&2
        exit 1
    fi
    PATH="$(dirname "$(command -v cl)"):$PATH"
    export PATH
    # Runtime C statique, comme le reste du projet.
    build_one "$work/build" "$prefix" --toolchain=msvc --target-os=win64 --arch=x86_64 \
        --extra-cflags=-MT "$@"
    ;;
*)
    echo "système inconnu : $system" >&2
    exit 2
    ;;
esac

for lib in $libs; do
    test -f "$prefix/lib/$libpref${lib#lib}$libsuf"
done
