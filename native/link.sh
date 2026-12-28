#!/bin/sh
set -eu
mkdir -p out/bin
# Use the same include and library search roots for SDL2 and Homebrew libwebp.
clang -arch arm64 -std=c11 -O2 -Wall -Wextra -Wpedantic \
    $(sdl2-config --cflags) -I"$(sdl2-config --prefix)/include" \
    native/host.c out/engine.o -o out/bin/waves \
    $(sdl2-config --libs) -lwebp -framework OpenGL \
    -framework CoreGraphics -framework ImageIO -framework CoreFoundation
