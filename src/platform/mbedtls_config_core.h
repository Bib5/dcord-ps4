// mbedTLS overrides shared by the console and host builds (MBEDTLS_USER_CONFIG_FILE).
#pragma once
// TLS runs on many threads at once (gateway, request threads, voice, Go Live). TLS 1.3
// goes through PSA, whose key slots and RNG are locked only with threading on.
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
// The self-tests are never run, and their operation counters are shared, unlocked statics.
#undef MBEDTLS_SELF_TEST
// A trusted root is looked for by name when a certificate needs it (tls.c), not read with all the others.
#define MBEDTLS_X509_TRUSTED_CERTIFICATE_CALLBACK
