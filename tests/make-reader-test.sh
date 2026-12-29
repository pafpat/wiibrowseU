#!/bin/sh
# Test PC du mode lecture (avec g++ de MSYS2)
cd "$(dirname "$0")/.." && g++ -std=c++17 -O1 -Wall -Wextra -o /tmp/reader-test tests/reader-test.cpp && /tmp/reader-test
