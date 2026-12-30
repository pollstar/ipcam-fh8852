/* mbedTLS for HTTPS (lighttpd): the standard 3.6 config on top of which only this changes. The record buffers
 * stay at the default 16 KB: a browser sends records up to 16 KB, the 4 KB buffer of WebRTC would not take them.
 * TLS 1.3 is off: TLS 1.2 is enough for browsers and the code is smaller. */
#undef MBEDTLS_SSL_PROTO_TLS1_3
/* Part of the cryptography in 3.6 goes through PSA; without this lighttpd crashes loading an EC key. */
#define MBEDTLS_USE_PSA_CRYPTO
