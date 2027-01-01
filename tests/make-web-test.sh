#!/bin/sh
# Test PC des regles entre sites et des cookies (g++ et libcurl-devel de MSYS2)
cd "$(dirname "$0")/.." && g++ -std=c++17 -O1 -Wall -o /tmp/web-test tests/web-test.cpp -lcurl && /tmp/web-test
