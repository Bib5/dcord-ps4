#!/usr/bin/env bash
# DAVE, the end-to-end encryption of Discord calls: OpenSSL, mlspp and libdave as static
# libraries, with pinned versions and checksums. Discord refuses every call without it.
#
#   ps4/dave.sh sources   download the sources
#   ps4/dave.sh mac       for the tests on the Mac    -> .deps/dave/install/mac
#   ps4/dave.sh app       for the PS4 app             -> .deps/dave/install/app
#   ps4/dave.sh payload   for the background program  -> .deps/dave/install/payload
#
# CMake and OpenSSL do not cope with spaces in paths, so all the work happens in a folder
# without spaces (DAVE_WORK), linked from .deps/dave. A finished step is not repeated.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
PORT=$PWD/ps4
OUT=${DAVE_WORK:-$HOME/.local/ps4-dave}
JOBS=${JOBS:-4}

OSSL=openssl-3.6.5
OSSL_SHA=a2157c2830efdec3788939b00c9b0638306d3f0bbb76dc4832ee503bb397df98
JSON_SHA=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
MLSPP_COMMIT=1cc50a124a3bc4e143a787ec934280dc70c1034d
DAVE_COMMIT=8de72b1f8a2ac3c5a5270755bb8091a62e3c6169 # v1.2.1/cpp

mkdir -p "$OUT"/{dl,src,build,install} .deps
[[ -e .deps/dave ]] || ln -s "$OUT" .deps/dave

get() { # url sha file
    [[ -f $OUT/dl/$3 ]] && return
    curl -fsSL -o "$OUT/dl/$3.part" "$1"
    echo "$2  $OUT/dl/$3.part" | shasum -a 256 -c - >/dev/null
    mv "$OUT/dl/$3.part" "$OUT/dl/$3"
}
clone() { # repo commit folder
    local dir=$OUT/src/$3
    if [[ ! -d $dir/.git ]]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "$1"
        git -C "$dir" fetch -q --depth 1 origin "$2"
        git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD
    fi
    [[ $(git -C "$dir" rev-parse HEAD) == "$2" ]]
}
sources() {
    get "https://github.com/openssl/openssl/releases/download/$OSSL/$OSSL.tar.gz" $OSSL_SHA $OSSL.tar.gz
    get https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz $JSON_SHA json.tar.xz
    [[ -d $OUT/src/json ]] || tar -xJf "$OUT/dl/json.tar.xz" -C "$OUT/src"
    clone https://github.com/cisco/mlspp.git $MLSPP_COMMIT mlspp
    clone https://github.com/discord/libdave.git $DAVE_COMMIT libdave
}

build() { # mac|app|payload
    local t=$1 inst=$OUT/install/$1 bld=$OUT/build/$1-5 cmake=()
    mkdir -p "$bld" "$inst"
    if [[ $t == app ]]; then
        export OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN:-$HOME/.local/openorbis}
        export PS4_LLVM=${PS4_LLVM:-/opt/homebrew/opt/llvm@18/bin}
        export CC=$PS4_LLVM/clang AR=$PS4_LLVM/llvm-ar RANLIB=$PS4_LLVM/llvm-ranlib
        export CFLAGS=-ffunction-sections CXXFLAGS=-ffunction-sections
        cmake=(-DCMAKE_TOOLCHAIN_FILE="$PORT_LINK/openorbis.cmake")
    elif [[ $t == payload ]]; then
        local sdk=${PS4_PAYLOAD_SDK:-$HOME/.local/ps4-payload-sdk}
        export PS4_PAYLOAD_SDK=$sdk LLVM_CONFIG=${LLVM_CONFIG:-/opt/homebrew/opt/llvm@18/bin/llvm-config}
        export CC=$sdk/bin/orbis-clang AR=$sdk/bin/orbis-ar RANLIB=$sdk/bin/orbis-ranlib
        cmake=(-DCMAKE_TOOLCHAIN_FILE="$sdk/toolchain/orbis.cmake" "-DCMAKE_C_FLAGS=-march=btver2 -ffunction-sections" "-DCMAKE_CXX_FLAGS=-march=btver2 -ffunction-sections")
    fi
    if [[ ! -f $bld/openssl-2.done ]]; then
        mkdir -p "$bld/2"
        [[ -d $bld/2/$OSSL ]] || tar -xzf "$OUT/dl/$OSSL.tar.gz" -C "$bld/2"
        cd "$bld/2/$OSSL"
        # Drop the AVX-512 code (half a MB): the PS4's processor only has AVX.
        perl -pi -e 's/^(\s*)\$avx512vaes = .*;/$1\$avx512vaes = 0;/; s/^(\s*)\$avx512ifma = .*;/$1\$avx512ifma = 0;/' \
            crypto/modes/asm/aes-gcm-avx512.pl crypto/bn/asm/rsaz-*k-avx512.pl
        # What stays is what mlspp and libdave ask for: the curves, RSA, X.509, SHA-2, AES, ChaCha20 (and scrypt).
        local common=(no-shared no-tests no-apps no-docs no-ui-console no-dso no-module no-legacy no-engine
                      no-sock no-async no-secure-memory no-aria no-bf no-blake2 no-camellia no-cast no-cmp no-cms no-comp
                      no-ct no-des no-dh no-dsa no-dtls no-ec2m no-gost no-http no-idea no-md4 no-mdc2 no-ml-dsa no-ml-kem
                      no-ocb no-ocsp no-psk no-quic no-rc2 no-rc4 no-rfc3779 no-rmd160 no-seed no-siphash no-siv
                      no-slh-dsa no-sm2 no-sm3 no-sm4 no-srp no-srtp no-ts no-whirlpool no-argon2 no-autoload-config
                      --prefix=/usr/local --openssldir=/usr/local/ssl --libdir=lib) # these paths end up in the binary
        if [[ $t == app ]]; then
            # Random numbers come from getentropy(), which the app defines (ui/system.cpp).
            ./Configure BSD-x86_64 "${common[@]}" --with-rand-seed=getrandom \
                --no-default-config --target=x86_64-pc-freebsd12-elf \
                -fPIC -ffunction-sections -march=btver2 -isysroot "$OO_PS4_TOOLCHAIN" -isystem "$OO_PS4_TOOLCHAIN/include" -I"$PORT_LINK/shim-openssl"
        elif [[ $t == payload ]]; then
            ./Configure BSD-x86_64 "${common[@]}" --with-rand-seed=getrandom -fPIC -ffunction-sections -march=btver2
        else
            ./Configure darwin64-arm64-cc "${common[@]}"
        fi
        make -k -j"$JOBS" build_libs
        make install_dev DESTDIR="$bld/2/out"
        cp -R "$bld/2/out/usr/local/." "$inst/"
        touch "$bld/openssl-2.done"
        cd - >/dev/null
    fi
    step() { # name source options...
        local name=$1 src=$2
        shift 2
        [[ -f $bld/$name.done ]] && return
        cmake -S "$src" -B "$bld/$name" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_LIBDIR=lib \
            -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_INSTALL_PREFIX="$inst" \
            -DCMAKE_PREFIX_PATH="$inst" -DCMAKE_FIND_ROOT_PATH="$inst" -DOPENSSL_ROOT_DIR="$inst" \
            -DOPENSSL_USE_STATIC_LIBS=TRUE ${cmake[@]+"${cmake[@]}"} "$@"
        cmake --build "$bld/$name" -j"$JOBS"
        cmake --install "$bld/$name"
        touch "$bld/$name.done"
    }
    step json "$OUT/src/json" -DJSON_BuildTests=OFF -DJSON_Install=ON
    step mlspp "$OUT/src/mlspp" -DDISABLE_GREASE=ON -DMLS_CXX_NAMESPACE=mlspp -DTESTING=OFF
    # Keep the paths of the build machine (and the user name in them) out of the binary.
    step libdave-2 "$OUT/src/libdave/cpp" -DTESTING=OFF "-DCMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG -ffile-prefix-map=$OUT/src/="
    echo "done: $inst"
}

# The path of this repository may have spaces; CMake gets a link without them.
PORT_LINK=$OUT/port
[[ -e $PORT_LINK ]] || ln -s "$PORT" "$PORT_LINK"
case ${1:-} in
    sources) sources ;;
    mac | app | payload) sources; build "$1" ;;
    *) echo "usage: ps4/dave.sh sources|mac|app|payload" >&2; exit 2 ;;
esac
