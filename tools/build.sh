#!/bin/sh
set -eu
case "${1:-}" in
    native) target='' ;;
    wasm) target='--target=wasm32' ;;
    *) echo "expected native or wasm" >&2; exit 2 ;;
esac
kind=$1
dir="out/obj/$kind"
mkdir -p "$dir"
for unit in record crest spectrum camera main; do
    with build $target -O2 --emit-obj "src/$unit.with" -o "$dir/$unit.o"
done
set -- "$dir/record.o" "$dir/crest.o" "$dir/spectrum.o" "$dir/camera.o" "$dir/main.o"
if [ "$kind" = native ]; then
    ld -r -arch arm64 -o out/engine.o "$@"
    sh native/link.sh
else
    site=out/site
    mkdir -p "$site/shaders" "$site/resources"
    wasm-ld --no-entry --export=__heap_base --export=wave_init --export=wave_step \
        --export=wave_size --export=wave_columns_offset --export=wave_lip_offset --export=wave_spray_offset \
        --allow-undefined-file=tools/wasm-imports.txt -z stack-size=1048576 \
        --strip-all -o "$site/waves.wasm" "$@"
    cp web/index.html web/*.js "$site/"
    cp shaders/* "$site/shaders/"
    cp data/columns.bin resources/[ad][0-9][0-9].webp resources/*.bin "$site/resources/"
fi
