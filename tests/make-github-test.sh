#!/bin/sh
# Test PC de github.h (g++ et zlib de MSYS2). Arguments facultatifs : reponse de l'API, zip, dossier de sortie
cd "$(dirname "$0")/.." && g++ -std=c++17 -O1 -Wall -o /tmp/github-test tests/github-test.cpp -lz && /tmp/github-test "$@"
