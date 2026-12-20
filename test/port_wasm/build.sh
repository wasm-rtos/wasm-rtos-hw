#!/usr/bin/env bash
# Remakes ports.wasm.h from the .wat files.
set -e
cd "$(dirname "$0")"
: > ports.wasm.h
for name in port missing mismatch uart display pulse spi; do
    wat2wasm $name.wat -o $name.wasm
    xxd -i $name.wasm | sed "s/^unsigned char /static const unsigned char /; s/^unsigned int /static const unsigned int /" >> ports.wasm.h
    rm $name.wasm
done
