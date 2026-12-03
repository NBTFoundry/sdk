// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_TLS_HPP
#define NBT_APP_TLS_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* A TLS 1.2 client over memory (libnbt-tls, built on mbedTLS): the
 * application carries the records over its own transport (a socket, a USB
 * accessory link, frames of its own protocol) and this does the rest. No car
 * library: the same code runs on the desktop, in the runner and on the head
 * unit. The peer's certificate is not checked (as with the Android Auto head
 * unit protocol, where the phone checks ours); the client presents its own
 * when given one.
 *
 *   start(cert, key)  -> take() the ClientHello, send it
 *   feed(records)     -> take() what to answer, until connected()
 *   write(plain)      -> take() the records to send
 *   feed(records)     -> read() the plaintext
 *
 * Not thread-safe: one thread at a time. */
class TlsClient {
 public:
  TlsClient();
  ~TlsClient();
  /* Starts a session: `cert_pem` and `key_pem` (PEM text, NUL-terminated;
   * both NULL for no client certificate) are the certificate the client
   * presents and its private key. The ClientHello is then ready for take().
   * False: see error(). */
  bool start(const char* cert_pem, const char* key_pem);
  /* Records from the peer, split anyhow. Before connected(): drives the
   * handshake (answers wait in take()). After: decrypts, the plaintext waits
   * in read(). False: the session failed (error()), or start() was not
   * called. */
  bool feed(const uint8_t* data, size_t size);
  /* Encrypts `size` bytes for the peer; the records wait in take(). False
   * before connected() or when the session failed. */
  bool write(const uint8_t* data, size_t size);
  /* Plaintext received, up to `size` bytes; 0 when there is none. */
  size_t read(uint8_t* out, size_t size);
  size_t readable() const;
  /* Records for the peer (handshake messages, encrypted data, alerts), up to
   * `size` bytes; 0 when there are none. */
  size_t take(uint8_t* out, size_t size);
  size_t pending() const;
  bool connected() const;
  /* The suite the peer chose ("TLS-ECDHE-RSA-WITH-AES-128-GCM-SHA256"), or
   * "" before connected(). */
  const char* cipher() const;
  /* Why the last call failed ("" when none did): mbedTLS's text and code. */
  const char* error() const;
  /* Ends the session (no close_notify; the transport's end says it). */
  void stop();

 private:
  TlsClient(const TlsClient&);
  TlsClient& operator=(const TlsClient&);
  struct State;
  State* s_;
};

}  // namespace app
}  // namespace nbt

#endif
