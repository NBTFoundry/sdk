// SPDX-License-Identifier: MPL-2.0
// nbt::app::TlsClient against an mbedTLS server in the same process: records
// move through memory, split anyhow, as an application's transport would.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "nbt/app/tls.hpp"

namespace {

int g_failures = 0;
#define CHECK(cond)                                                \
  do {                                                             \
    if (!(cond)) {                                                 \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++g_failures;                                                \
    }                                                              \
  } while (0)

std::string load(const char* name) {
  const char* dir = getenv("NBT_TLS_TEST_DATA");
  std::string path = std::string(dir ? dir : "tests/data/tls") + "/" + name;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) {
    fprintf(stderr, "cannot read %s\n", path.c_str());
    exit(2);
  }
  std::string text;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return text;
}

/* The configuration has no platform entropy: the test server reads the kernel's, as the client does. */
int urandom(void*, unsigned char* out, size_t len, size_t* olen) {
  FILE* f = fopen("/dev/urandom", "rb");
  *olen = f ? fread(out, 1, len, f) : 0;
  if (f) fclose(f);
  return *olen == len ? 0 : MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
}

/* The peer: an mbedTLS TLS 1.2 server asking for the client's certificate. */
struct Server {
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  std::vector<uint8_t> in, out;
  size_t in_at;

  Server(const std::string& cert_pem, const std::string& key_pem, bool want_client_cert) : in_at(0) {
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);
    CHECK(mbedtls_entropy_add_source(&entropy, &urandom, NULL, 32, MBEDTLS_ENTROPY_SOURCE_STRONG) == 0);
    CHECK(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, NULL, 0) == 0);
    CHECK(mbedtls_x509_crt_parse(&cert, reinterpret_cast<const unsigned char*>(cert_pem.c_str()),
                                 cert_pem.size() + 1) == 0);
    CHECK(mbedtls_pk_parse_key(&key, reinterpret_cast<const unsigned char*>(key_pem.c_str()), key_pem.size() + 1,
                               NULL, 0, mbedtls_ctr_drbg_random, &drbg) == 0);
    CHECK(mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT) == 0);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_authmode(&conf, want_client_cert ? MBEDTLS_SSL_VERIFY_OPTIONAL : MBEDTLS_SSL_VERIFY_NONE);
    CHECK(mbedtls_ssl_conf_own_cert(&conf, &cert, &key) == 0);
    CHECK(mbedtls_ssl_setup(&ssl, &conf) == 0);
    mbedtls_ssl_set_bio(&ssl, this, &Server::send_cb, &Server::recv_cb, NULL);
  }
  ~Server() {
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_x509_crt_free(&cert);
    mbedtls_pk_free(&key);
  }
  static int send_cb(void* self, const unsigned char* b, size_t n) {
    static_cast<Server*>(self)->out.insert(static_cast<Server*>(self)->out.end(), b, b + n);
    return static_cast<int>(n);
  }
  static int recv_cb(void* self, unsigned char* b, size_t n) {
    Server* s = static_cast<Server*>(self);
    const size_t left = s->in.size() - s->in_at;
    if (!left) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n > left) n = left;
    memcpy(b, &s->in[s->in_at], n);
    s->in_at += n;
    return static_cast<int>(n);
  }
  int handshake() { return mbedtls_ssl_handshake(&ssl); }
  std::string read_all() {
    std::string got;
    unsigned char b[2048];
    int n;
    while ((n = mbedtls_ssl_read(&ssl, b, sizeof(b))) > 0) got.append(reinterpret_cast<char*>(b), n);
    return got;
  }
};

std::vector<uint8_t> take_all(nbt::app::TlsClient& c) {
  std::vector<uint8_t> v(c.pending());
  if (!v.empty()) CHECK(c.take(&v[0], v.size()) == v.size());
  CHECK(c.pending() == 0);
  return v;
}

/* Feeds `data` to the client in pieces of `piece` bytes. */
bool feed_split(nbt::app::TlsClient& c, const std::vector<uint8_t>& data, size_t piece) {
  for (size_t at = 0; at < data.size(); at += piece) {
    const size_t n = data.size() - at < piece ? data.size() - at : piece;
    if (!c.feed(&data[at], n)) return false;
  }
  return true;
}

/* A whole session: handshake, both directions, a large write. */
void session(const char* server_cert, const char* server_key, bool client_cert, size_t piece) {
  const std::string cert = load(server_cert), key = load(server_key);
  const std::string ccert = load("client.pem"), ckey = load("client.key");
  Server server(cert, key, client_cert);
  nbt::app::TlsClient client;
  CHECK(!client.connected());
  CHECK(strcmp(client.cipher(), "") == 0);
  CHECK(client.start(client_cert ? ccert.c_str() : NULL, client_cert ? ckey.c_str() : NULL));
  CHECK(client.pending() > 0);  // the ClientHello
  CHECK(!client.write(reinterpret_cast<const uint8_t*>("x"), 1));  // not before the handshake

  int rounds = 0;
  int rc = MBEDTLS_ERR_SSL_WANT_READ;
  while (!(rc == 0 && client.connected()) && rounds++ < 20) {
    std::vector<uint8_t> hello = take_all(client);
    server.in.insert(server.in.end(), hello.begin(), hello.end());
    rc = server.handshake();
    CHECK(rc == 0 || rc == MBEDTLS_ERR_SSL_WANT_READ);
    std::vector<uint8_t> answer;
    answer.swap(server.out);
    if (!answer.empty()) CHECK(feed_split(client, answer, piece));
  }
  CHECK(client.connected());
  CHECK(rc == 0);
  CHECK(strncmp(client.cipher(), "TLS-", 4) == 0);
  if (client_cert) {
    const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&server.ssl);
    CHECK(peer != NULL);
    if (peer) CHECK(peer->raw.len > 0);
  }

  // Client to server: a large message, records cut by the client.
  std::string big(70000, '\0');
  for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<char>('a' + i % 26);
  CHECK(client.write(reinterpret_cast<const uint8_t*>(big.data()), big.size()));
  std::vector<uint8_t> records = take_all(client);
  CHECK(records.size() > big.size());
  server.in.insert(server.in.end(), records.begin(), records.end());
  CHECK(server.read_all() == big);

  // Server to client, fed a byte at a time across record boundaries.
  const char* reply = "hello from the peer";
  int written = 0;
  for (int i = 0; i < 3; ++i) written += mbedtls_ssl_write(&server.ssl, reinterpret_cast<const unsigned char*>(reply),
                                                          strlen(reply));
  CHECK(written == 3 * static_cast<int>(strlen(reply)));
  std::vector<uint8_t> back;
  back.swap(server.out);
  CHECK(feed_split(client, back, 1));
  CHECK(client.readable() == 3 * strlen(reply));
  char got[128] = {0};
  CHECK(client.read(reinterpret_cast<uint8_t*>(got), 5) == 5);
  CHECK(memcmp(got, "hello", 5) == 0);
  size_t rest = client.read(reinterpret_cast<uint8_t*>(got), sizeof(got));
  CHECK(rest == 3 * strlen(reply) - 5);
  CHECK(client.read(reinterpret_cast<uint8_t*>(got), sizeof(got)) == 0);

  // Garbage from the peer ends the session, with a reason.
  const uint8_t junk[] = {0x17, 0x03, 0x03, 0x00, 0x20, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                          17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
  CHECK(!client.feed(junk, sizeof(junk)));
  CHECK(strlen(client.error()) > 0);
  CHECK(!client.write(reinterpret_cast<const uint8_t*>("x"), 1));
  CHECK(!client.connected());
  client.stop();
  CHECK(!client.feed(junk, 1));
}

void bad_inputs() {
  nbt::app::TlsClient client;
  CHECK(!client.feed(reinterpret_cast<const uint8_t*>("x"), 1));  // not started
  CHECK(!client.start("not a certificate", "not a key"));
  CHECK(strstr(client.error(), "certificate") != NULL);
  const std::string cert = load("client.pem");
  CHECK(!client.start(cert.c_str(), NULL));
  CHECK(client.start(NULL, NULL));  // no client certificate
  CHECK(client.pending() > 0);
}

}  // namespace

int main() {
  session("server-rsa.pem", "server-rsa.key", true, 7);
  session("server-rsa.pem", "server-rsa.key", false, 100000);
  session("server-ec.pem", "server-ec.key", true, 1);
  bad_inputs();
  if (g_failures) {
    fprintf(stderr, "tls tests: %d failures\n", g_failures);
    return 1;
  }
  printf("tls tests passed\n");
  return 0;
}
