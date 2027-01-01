#!/bin/sh
# Test PC des Web Workers avec le vrai moteur QuickJS. Terminal MSYS2 : sh tests/make-workers-test.sh
cd "$(dirname "$0")/.." || exit 1
q=build/_deps/quickjs-src
mkdir -p /tmp/qjs-obj
for f in quickjs libregexp libunicode dtoa; do
    [ -f /tmp/qjs-obj/$f.o ] || gcc -O1 -w -D_GNU_SOURCE -c -o /tmp/qjs-obj/$f.o $q/$f.c || exit 1
done
g++ -std=c++17 -O1 -w -I$q -o /tmp/workers-test tests/workers-test.cpp /tmp/qjs-obj/*.o -lm -pthread && timeout 60 /tmp/workers-test
