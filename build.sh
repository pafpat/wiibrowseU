#!/bin/sh
# Lancer dans MSYS2 :  sh build.sh   (depuis n'importe quel dossier)
cd "$(dirname "$0")" || exit 1
export DEVKITPRO=/opt/devkitpro
pacman -S --needed --noconfirm wiiu-dev wiiu-curl wiiu-sdl2 wiiu-sdl2_ttf wiiu-sdl2_image ppc-brotli cmake make || exit 1
mkdir -p content
[ -f content/cacert.pem ] || curl -fL https://curl.se/ca/cacert.pem -o content/cacert.pem || exit 1
/opt/devkitpro/portlibs/wiiu/bin/powerpc-eabi-cmake -Wno-dev -B build || exit 1
cmake --build build || exit 1
# dossier a publier : releases/<version>/ avec wwwiiu.wuhb, name.txt ("numero nom") et version.txt
v=$(sed -n 's/^#define APP_VERSION "\([^"]*\)".*/\1/p' main.cpp)
n=$(sed -n 's/^#define APP_BUILD \([0-9]*\).*/\1/p' main.cpp)
[ -n "$v" ] && [ -n "$n" ] || exit 1
mkdir -p "releases/$v" && cp build/wwwiiu.wuhb "releases/$v/wwwiiu.wuhb" && printf '%s\n' "$n" > "releases/$v/version.txt" && printf '%s %s\n' "$n" "$v" > "releases/$v/name.txt" || exit 1
echo "OK : build/wwwiiu.wuhb et releases/$v/"
