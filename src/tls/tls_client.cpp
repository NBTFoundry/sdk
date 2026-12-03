// SPDX-License-Identifier: MPL-2.0
// nbt::app::TlsClient on mbedTLS (include/nbt/app/tls.hpp).
#include "nbt/app/tls.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

namespace nbt {
namespace app {

namespace {

/* A growing byte queue: appended at the end, taken from the front. */
struct Bytes {
  uint8_t* data;
  size_t head, tail, cap;
  Bytes() : data(NULL), head(0), tail(0), cap(0) {}
  ~Bytes() { free(data); }
  size_t size() const { return tail - head; }
  bool put(const uint8_t* p, size_t n) {
    if (n == 0) return true;
    if (head > 0 && tail + n > cap) {  // reuse the taken front first
      memmove(data, data + head, tail - head);
      tail -= head;
      head = 0;
    }
    if (tail + n > cap) {
      size_t want = cap ? cap : 4096;
      while (want < tail + n) want *= 2;
      uint8_t* grown = static_cast<uint8_t*>(realloc(data, want));
      if (!grown) return false;
      data = grown;
      cap = want;
    }
    memcpy(data + tail, p, n);
    tail += n;
    return true;
  }
  size_t get(uint8_t* out, size_t n) {
    if (n > size()) n = size();
    if (n) memcpy(out, data + head, n);
    head += n;
    if (head == tail) head = tail = 0;
    return n;
  }
  void clear() { head = tail = 0; }
};

/* The kernel's random numbers, the only entropy source (no platform one). */
int urandom(void*, unsigned char* out, size_t len, size_t* olen) {
  *olen = 0;
  const int fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  size_t got = 0;
  while (got < len) {
    const ssize_t n = ::read(fd, out + got, len - got);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  close(fd);
  if (got != len) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
  *olen = got;
  return 0;
}

}  // namespace

struct TlsClient::State {
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  Bytes in, out, plain;
  bool started, connected, failed;
  char error[160];

  State() : started(false), connected(false), failed(false) {
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);
    error[0] = 0;
  }
  ~State() {
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_x509_crt_free(&cert);
    mbedtls_pk_free(&key);
  }

  bool fail(const char* what, int code) {
    char text[100];
    mbedtls_strerror(code, text, sizeof(text));
    snprintf(error, sizeof(error), "%s: %s (-0x%04x)", what, text, static_cast<unsigned>(-code));
    failed = true;
    return false;
  }

  static int send_cb(void* self, const unsigned char* buf, size_t len) {
    State* s = static_cast<State*>(self);
    if (!s->out.put(buf, len)) return MBEDTLS_ERR_SSL_ALLOC_FAILED;
    return static_cast<int>(len);
  }
  static int recv_cb(void* self, unsigned char* buf, size_t len) {
    State* s = static_cast<State*>(self);
    if (s->in.size() == 0) return MBEDTLS_ERR_SSL_WANT_READ;
    return static_cast<int>(s->in.get(buf, len));
  }

  /* Runs the handshake until it needs more from the peer. */
  bool step() {
    const int rc = mbedtls_ssl_handshake(&ssl);
    if (rc == 0) {
      connected = true;
      return drain();  // records that came with the last flight
    }
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) return true;
    return fail("handshake", rc);
  }

  /* Decrypts every whole record waiting. */
  bool drain() {
    unsigned char buf[4096];
    for (;;) {
      const int n = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
      if (n > 0) {
        if (!plain.put(buf, static_cast<size_t>(n))) return fail("read", MBEDTLS_ERR_SSL_ALLOC_FAILED);
        continue;
      }
      if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) return true;
      if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return fail("read", MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY);
      return fail("read", n);
    }
  }
};

TlsClient::TlsClient() : s_(NULL) {}

TlsClient::~TlsClient() { stop(); }

bool TlsClient::start(const char* cert_pem, const char* key_pem) {
  stop();
  s_ = new State();
  State& s = *s_;
  int rc = mbedtls_entropy_add_source(&s.entropy, &urandom, NULL, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
  if (rc) return s.fail("entropy", rc);
  static const unsigned char kPersonal[] = "nbt-tls-client";
  rc = mbedtls_ctr_drbg_seed(&s.drbg, mbedtls_entropy_func, &s.entropy, kPersonal, sizeof(kPersonal) - 1);
  if (rc) return s.fail("random numbers", rc);
  rc = mbedtls_ssl_config_defaults(&s.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                   MBEDTLS_SSL_PRESET_DEFAULT);
  if (rc) return s.fail("configuration", rc);
  mbedtls_ssl_conf_authmode(&s.conf, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_rng(&s.conf, mbedtls_ctr_drbg_random, &s.drbg);
  mbedtls_ssl_conf_min_tls_version(&s.conf, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&s.conf, MBEDTLS_SSL_VERSION_TLS1_2);
  if (cert_pem || key_pem) {
    if (!cert_pem || !key_pem) return s.fail("certificate", MBEDTLS_ERR_SSL_BAD_INPUT_DATA);
    rc = mbedtls_x509_crt_parse(&s.cert, reinterpret_cast<const unsigned char*>(cert_pem), strlen(cert_pem) + 1);
    if (rc) return s.fail("certificate", rc);
    rc = mbedtls_pk_parse_key(&s.key, reinterpret_cast<const unsigned char*>(key_pem), strlen(key_pem) + 1, NULL,
                              0, mbedtls_ctr_drbg_random, &s.drbg);
    if (rc) return s.fail("private key", rc);
    rc = mbedtls_ssl_conf_own_cert(&s.conf, &s.cert, &s.key);
    if (rc) return s.fail("certificate", rc);
  }
  rc = mbedtls_ssl_setup(&s.ssl, &s.conf);
  if (rc) return s.fail("setup", rc);
  mbedtls_ssl_set_bio(&s.ssl, &s, &State::send_cb, &State::recv_cb, NULL);
  s.started = true;
  return s.step();  // the ClientHello
}

bool TlsClient::feed(const uint8_t* data, size_t size) {
  if (!s_ || !s_->started) return false;
  State& s = *s_;
  if (s.failed) return false;
  if (!s.in.put(data, size)) return s.fail("feed", MBEDTLS_ERR_SSL_ALLOC_FAILED);
  return s.connected ? s.drain() : s.step();
}

bool TlsClient::write(const uint8_t* data, size_t size) {
  if (!s_ || !s_->connected || s_->failed) return false;
  State& s = *s_;
  size_t done = 0;
  while (done < size) {
    const int n = mbedtls_ssl_write(&s.ssl, data + done, size - done);
    if (n > 0) {
      done += static_cast<size_t>(n);
      continue;
    }
    if (n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;  // our send never blocks
    return s.fail("write", n);
  }
  return true;
}

size_t TlsClient::read(uint8_t* out, size_t size) { return s_ ? s_->plain.get(out, size) : 0; }

size_t TlsClient::readable() const { return s_ ? s_->plain.size() : 0; }

size_t TlsClient::take(uint8_t* out, size_t size) { return s_ ? s_->out.get(out, size) : 0; }

size_t TlsClient::pending() const { return s_ ? s_->out.size() : 0; }

bool TlsClient::connected() const { return s_ && s_->connected && !s_->failed; }

const char* TlsClient::cipher() const {
  if (!s_ || !s_->connected) return "";
  const char* name = mbedtls_ssl_get_ciphersuite(&s_->ssl);
  return name ? name : "";
}

const char* TlsClient::error() const { return s_ ? s_->error : ""; }

void TlsClient::stop() {
  delete s_;
  s_ = NULL;
}

}  // namespace app
}  // namespace nbt
