#!/usr/bin/env bash
# x264, for sharing the screen with the picture taken from the game (ps4/prx/share.c): the processor compresses it.
# From VideoLAN's own repository, at the commit of its stable branch that Homebrew pins too.
#
#   ps4/x264.sh mac       for the tests on the Mac    -> .deps/x264/install/mac
#   ps4/x264.sh payload   for the background program  -> .deps/x264/install/payload (needs nasm)
#
# Its configure does not cope with spaces in paths: the work happens in X264_WORK, linked from .deps/x264.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
OUT=${X264_WORK:-$HOME/.local/ps4-x264}
COMMIT=b35605ace3ddf7c1a5d67a2eb553f034aef41d55 # r3222; a commit's name is the checksum of all it holds
SDK=${PS4_PAYLOAD_SDK:-$HOME/.local/ps4-payload-sdk}

mkdir -p "$OUT"/{build,install} .deps
[[ -e .deps/x264 ]] || ln -s "$OUT" .deps/x264
if [[ ! -d $OUT/src/.git ]]; then
    git init -q "$OUT/src"
    git -C "$OUT/src" fetch -q --depth 1 https://code.videolan.org/videolan/x264.git "$COMMIT"
    git -C "$OUT/src" -c advice.detachedHead=false checkout -q FETCH_HEAD
fi
[[ $(git -C "$OUT/src" rev-parse HEAD) == "$COMMIT" ]] || { echo "x264: not the pinned commit"; exit 1; }

what=${1:?mac or payload}
rm -rf "$OUT/build/$what"
mkdir -p "$OUT/build/$what"
cd "$OUT/build/$what"
plain=(--enable-static --disable-cli --disable-opencl --disable-interlaced --bit-depth=8 --chroma-format=420 --enable-pic --prefix="$OUT/install/$what")
if [[ $what == mac ]]; then
    ../../src/configure "${plain[@]}" >configure.txt
else
    # The compiler is the SDK's; ar and ranlib too. Its processor is found out at run time.
    export PS4_PAYLOAD_SDK=$SDK LLVM_CONFIG=${LLVM_CONFIG:-/opt/homebrew/opt/llvm@18/bin/llvm-config}
    # What x264 asks for by name is in the SDK's libc.
    for lib in m pthread; do "$SDK/bin/orbis-ar" rc "lib$lib.a"; done
    CC=$SDK/bin/orbis-clang AR=$SDK/bin/orbis-ar RANLIB=$SDK/bin/orbis-ranlib STRIP=$SDK/bin/orbis-strip AS=nasm \
        ../../src/configure --host=x86_64-pc-freebsd "${plain[@]}" --extra-ldflags="-L$PWD" >configure.txt || { tail -30 config.log; exit 1; }
fi
make -j"${JOBS:-4}" lib-static >make.txt 2>&1 || { tail -30 make.txt; exit 1; }
make install-lib-static >/dev/null
echo "done: .deps/x264/install/$what"
