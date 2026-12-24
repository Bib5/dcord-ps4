// The OpenOrbis headers (musl) have the Linux values for these; the console is FreeBSD.
#pragma once
#include <sys/socket.h>
#undef MSG_DONTWAIT
#define MSG_DONTWAIT 0x80
#undef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0x20000
