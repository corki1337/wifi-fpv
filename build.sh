#!/usr/bin/env bash
# Builds the wifi-fpv program (not the driver: install.sh does both)
set -euo pipefail
cd "$(dirname "$0")"
g++ -std=c++17 -O3 -march=native -ffast-math -Wall -DVERSION="\"$(cat VERSION)\"" -o wifi-fpv src/main.cpp $(pkg-config --cflags --libs sdl2) -ljpeg -lpthread
