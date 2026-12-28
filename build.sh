#!/bin/sh
# Lancer dans MSYS2 :  sh build.sh   (depuis n'importe quel dossier)
cd "$(dirname "$0")" || exit 1
export DEVKITPRO=/opt/devkitpro
pacman -S --needed --noconfirm wiiu-dev wiiu-curl wiiu-sdl2 wiiu-sdl2_ttf wiiu-sdl2_image ppc-brotli cmake make || exit 1
mkdir -p content
[ -f content/cacert.pem ] || curl -fL https://curl.se/ca/cacert.pem -o content/cacert.pem || exit 1
/opt/devkitpro/portlibs/wiiu/bin/powerpc-eabi-cmake -Wno-dev -B build || exit 1
cmake --build build && echo "OK : build/wwwiiu.wuhb"
