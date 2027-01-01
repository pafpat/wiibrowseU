#!/bin/sh
# Compile le banc d'essai (MSYS2) : sh tests/pagerun/make.sh
cd "$(dirname "$0")/../.." || exit 1
L=build/_deps/litehtml-src
q=build/_deps/quickjs-src
o=/tmp/pagerun-obj
mkdir -p $o
I="-I$L/include -I$L/include/litehtml -I$L/src -I$L/src/gumbo/src -I$q"
for f in $L/src/*.cpp; do
    n=$o/l_$(basename $f .cpp).o
    [ -f $n ] && [ $n -nt $f ] || { g++ -std=c++17 -O1 -w $I -c -o $n $f || exit 1; } &
    while [ $(jobs -r | wc -l) -ge 6 ]; do sleep 0.2; done
done
for f in $L/src/gumbo/src/*.c; do
    n=$o/g_$(basename $f .c).o
    [ -f $n ] || { gcc -O1 -w $I -c -o $n $f || exit 1; } &
    while [ $(jobs -r | wc -l) -ge 6 ]; do sleep 0.2; done
done
for f in quickjs libregexp libunicode dtoa; do
    n=$o/q_$f.o
    [ -f $n ] || { gcc -O2 -w -D_GNU_SOURCE -c -o $n $q/$f.c || exit 1; } &
done
wait
g++ -std=c++17 -O1 -w $I -Itests/pagerun -o /tmp/pagerun tests/pagerun/pagerun.cpp $o/*.o -lcurl -lm -pthread
