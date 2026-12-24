#!/usr/bin/env bash
# Download the external sources, with pinned versions and checksums.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
mkdir -p .deps/src

get() { # url sha256 file
    if [[ ! -f .deps/$3 ]]; then
        curl -fsSL -o ".deps/$3.part" "$1"
        echo "$2  .deps/$3.part" | shasum -a 256 -c - >/dev/null
        mv ".deps/$3.part" ".deps/$3"
    fi
}

get https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.4/mbedtls-3.6.4.tar.bz2 \
    ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110 mbedtls-3.6.4.tar.bz2 &
get https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz \
    bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16 zlib-1.3.2.tar.gz &
get https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.18.tar.gz \
    3aa806844a03442c00769b83e99970be70fbef03735ff898f4811dd03b9f5ee5 cJSON-1.7.18.tar.gz &
get https://github.com/nayuki/QR-Code-generator/archive/refs/tags/v1.8.0.tar.gz \
    2ec0a4d33d6f521c942eeaf473d42d5fe139abcfa57d2beffe10c5cf7d34ae60 qrcodegen-1.8.0.tar.gz &
get https://curl.se/ca/cacert-2026-10-20.pem \
    796f1389bfea13c0ed78f663b765baaff54a508e5483786bd6ece73c5e3e3cbe cacert-2026-10-20.pem &
get https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.4.0.tar.gz \
    61f873ec69e3be1b99535634340d5bde750b2e4447caa1db9f61be3fd49ab1e5 libwebp-1.4.0.tar.gz &
get https://github.com/harfbuzz/harfbuzz/releases/download/11.2.1/harfbuzz-11.2.1.tar.xz \
    093714c8548a285094685f0bdc999e202d666b59eeb3df2ff921ab68b8336a49 harfbuzz-11.2.1.tar.xz &
get https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp \
    9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6 json.hpp &
get https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz \
    6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1 opus-1.6.1.tar.gz &
get https://github.com/knik0/faad2/archive/refs/tags/2.11.4.tar.gz \
    ee479ccbae4a8387ab696e6f21a481bd83fe3881471cafa81b4ae59d7d3aed43 faad2-2.11.4.tar.gz &
for job in $(jobs -p); do wait "$job"; done
for a in .deps/*.tar.*; do tar -xf "$a" -C .deps/src; done
mkdir -p .deps/src/nlohmann && cp .deps/json.hpp .deps/src/nlohmann/
echo "done: .deps"
