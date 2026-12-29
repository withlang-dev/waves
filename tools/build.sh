#!/bin/sh
set -eu

case "${1:-}" in
    native)
        mkdir -p out/bin
        # c_import reads the installed headers. Link the matching libraries
        # directly so the With driver can determine the macOS deployment target.
        prefix=$(sdl2-config --prefix)
        export CPATH="$prefix/include${CPATH:+:$CPATH}"
        exec with build -O2 native/host.with -o out/bin/waves \
            --link-object "$prefix/lib/libSDL2.dylib" \
            --link-object "$prefix/lib/libwebp.dylib"
        ;;
    wasm) ;;
    *) echo "expected native or wasm" >&2; exit 2 ;;
esac

dir=out/obj/wasm
site=out/site
mkdir -p "$dir" "$site/shaders" "$site/resources"
set --
for src in src/record.with src/crest.with src/spectrum.with src/camera.with src/engine.with web/exports.with; do
    unit=${src##*/}
    obj="$dir/${unit%.with}.o"
    with build --target=wasm32 -O2 --emit-obj "$src" -o "$obj"
    set -- "$@" "$obj"
done
wasm-ld --no-entry --export=__heap_base --export=wave_init --export=wave_step \
    --export=wave_size --export=wave_columns_offset --export=wave_spray_offset \
    --allow-undefined-file=tools/wasm-imports.txt -z stack-size=1048576 \
    --strip-all -o "$site/waves.wasm" "$@"
cp web/index.html web/*.js "$site/"
cp shaders/* "$site/shaders/"
cp data/columns.bin resources/[ad][0-9][0-9].webp resources/*.bin "$site/resources/"
