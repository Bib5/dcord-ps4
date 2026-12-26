# What the PS4 package contains besides dcord

Versions and checksums are in `ps4/deps.sh`, `ps4/dave.sh` and `ps4/x264.sh`. The full licence texts are in each source archive.

| Library | Version | Licence |
|---|---|---|
| [Opus](https://opus-codec.org) | 1.6.1 | BSD-3-Clause |
| [libdave](https://github.com/discord/libdave) | 1.2.1 | MIT |
| [MLS++](https://github.com/cisco/mlspp) | commit 1cc50a1 | BSD-2-Clause |
| [OpenSSL](https://www.openssl.org) | 3.6.5 | Apache-2.0 |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | 3.6.4 | Apache-2.0 or GPL-2.0-or-later |
| [libwebp](https://chromium.googlesource.com/webm/libwebp) | 1.4.0 | BSD-3-Clause |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 11.2.1 | Old MIT |
| [zlib](https://zlib.net) | 1.3.2 | zlib |
| [cJSON](https://github.com/DaveGamble/cJSON) | 1.7.18 | MIT |
| [nlohmann/json](https://github.com/nlohmann/json) | 3.11.3 | MIT |
| [QR Code generator](https://github.com/nayuki/QR-Code-generator) | 1.8.0 | MIT |
| [FAAD2](https://github.com/knik0/faad2) | 2.11.4 | GPL-2.0 or later. Code from FAAD2 is copyright (c) Nero AG, www.nero.com |
| [x264](https://www.videolan.org/developers/x264.html) | r3222, commit b35605a | GPL-2.0 or later |
| [stb](https://github.com/nothings/stb) | see `app/src/third_party/stb` | MIT or public domain |
| [OpenOrbis toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) | 0.5.4 | GPL-3.0 |

How a game's picture lies in memory, and which functions a game sends it with (`ps4/prx/shot.h`), was written
after [PS4 Ambilight](https://github.com/mitchshimy/PS4-Ambilight) by mitchshimy, GPL-3.0.

The emoji are [Twemoji 15.1.0](https://github.com/jdecked/twemoji), CC-BY 4.0. The pictures were
packed again, without changes to them. The fonts and sounds are listed in
[`app/THIRD_PARTY_NOTICES.md`](../app/THIRD_PARTY_NOTICES.md).
