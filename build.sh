#!/bin/sh
# Lancer dans MSYS2 :  sh build.sh   (depuis n'importe quel dossier)
cd "$(dirname "$0")" || exit 1
export DEVKITPRO=/opt/devkitpro
pacman -S --needed --noconfirm wiiu-dev wiiu-curl wiiu-sdl2 wiiu-sdl2_ttf wiiu-sdl2_image ppc-brotli cmake make || exit 1
[ -f ffmpeg/out/lib/libswresample.a ] || sh ffmpeg/build-ffmpeg.sh || exit 1
mkdir -p content
[ -f content/cacert.pem ] || curl -fL https://curl.se/ca/cacert.pem -o content/cacert.pem || exit 1
# le nom du compte Windows ne doit pas sortir du PC : masque dans FFmpeg (meme longueur) avant de relier,
# et dans le reste par CMakeLists.txt (-ffile-prefix-map)
u=$(basename "$HOME"); h=$(printf '%s' "$u" | sed 's/./x/g')
hide() { perl -pi -e "s{(Users[/\\\\]|home/)$u(?=[/\\\\])}{\${1}$h}g" "$@"; }
for f in ffmpeg/out/lib/*.a; do grep -qa "$u" "$f" && hide "$f"; done
/opt/devkitpro/portlibs/wiiu/bin/powerpc-eabi-cmake -Wno-dev -B build || exit 1
cmake --build build || exit 1
# dossier a publier : releases/<version>/ avec wwwiiu.wuhb, name.txt ("numero nom") et version.txt
v=$(sed -n 's/^#define APP_VERSION "\([^"]*\)".*/\1/p' main.cpp)
n=$(sed -n 's/^#define APP_BUILD \([0-9]*\).*/\1/p' main.cpp)
[ -n "$v" ] && [ -n "$n" ] || exit 1
mkdir -p "releases/$v" && cp build/wwwiiu.wuhb "releases/$v/wwwiiu.wuhb" && printf '%s\n' "$n" > "releases/$v/version.txt" && printf '%s %s\n' "$n" "$v" > "releases/$v/name.txt" || exit 1
echo "OK : build/wwwiiu.wuhb et releases/$v/"
# LGPL (FFmpeg) : de quoi refaire l'edition de liens, a fournir avec la version sur demande
(cd build && { cmake --build . --target help >/dev/null 2>&1; ninja -t commands wwwiiu.elf | tail -1; }) > build/link.txt
# copie sans informations de debogage ni chemins du PC (elles contiennent le nom du compte Windows)
rm -rf build/lgpl && mkdir -p build/lgpl
tar cf - ffmpeg/build-ffmpeg.sh ffmpeg/ffmpeg-8.1.4.tar.xz content/licenses.txt build/CMakeFiles/wwwiiu.dir/main.o \
    build/CMakeFiles/wwwiiu.dir/qrcodegen/qrcodegen.o build/link.txt build/libqjs.a $(find build/_deps -name '*.a') \
    ffmpeg/out/lib/libavcodec.a ffmpeg/out/lib/libswresample.a ffmpeg/out/lib/libavutil.a | tar xf - -C build/lgpl || exit 1
find build/lgpl -name '*.[oa]' -exec "$DEVKITPRO/devkitPPC/bin/powerpc-eabi-strip" --strip-debug {} + || exit 1
hide build/lgpl/build/link.txt
tar czf "releases/$v/lgpl.tar.gz" -C build/lgpl . || { echo "lgpl.tar.gz non cree"; exit 1; }
