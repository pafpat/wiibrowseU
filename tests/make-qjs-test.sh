#!/bin/sh
# Execute les deux parties du DOM avec le vrai moteur QuickJS (compile sur PC) et un faux document.
# Terminal MSYS2 : sh tests/make-qjs-test.sh
cd "$(dirname "$0")/.." || exit 1
q=build/_deps/quickjs-src
if [ ! -x /tmp/qjs-host ]; then
    gcc -O1 -w -D_GNU_SOURCE -o /tmp/qjs-host $q/qjs.c $q/quickjs.c $q/quickjs-libc.c $q/libregexp.c $q/libunicode.c \
        $q/dtoa.c $q/gen/repl.c $q/gen/standalone.c -lm -lpthread || exit 1
fi
{
    cat tests/fake-dom.js
    sed -n '/^static const char \*PRELUDE = R"JS(/,/^)JS";/p' js.h | sed '1d;$d'
    sed -n '/R"JS(/,/^)JS";/p' jsweb.js.h | sed '1d;$d'
    sed -n '/R"JS(/,/^)JS";/p' jslive.js.h | sed '1d;$d'
    cat tests/dom-test.js
} > /tmp/dom-all.js
/tmp/qjs-host /tmp/dom-all.js
