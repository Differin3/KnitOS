// Minimal TLS 1.3 server transport for KnitOS httpd.
// Cipher suite: TLS_CHACHA20_POLY1305_SHA256, key exchange X25519,
// certificate signature Ed25519 (self-signed cert in tls_cert.h).
#ifndef KNITOS_TLS_H
#define KNITOS_TLS_H

int tls_handshake(int fd);
long tls_read(int fd, void* buf, unsigned long cap);
int tls_write(int fd, const void* data, unsigned long n);
void tls_close(int fd);

#endif
