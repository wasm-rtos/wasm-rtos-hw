#!/bin/sh
# Builds ping.wasm.h from ping.wat (committed, so the test builds without wat2wasm).
set -e
cd "$(dirname "$0")"
wat2wasm ping.wat -o ping.wasm
xxd -i ping.wasm | sed 's/^unsigned char ping_wasm\[\] = {/static const unsigned char ping_wasm[] = {/; s/^unsigned int /static const unsigned int /' > ping.wasm.h
rm ping.wasm
