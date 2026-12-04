// MeshSonar broker login token (pure functions, no Arduino or MeshCore dependencies, unit-tested natively).
//
// Format (the same as the Observer firmware's JWTHelper.cpp and the broker's checks, meshsonar-infra stack/broker):
//   base64url({"alg":"Ed25519","typ":"JWT"}) "." base64url(payload) "." HEX(Ed25519 signature over the first two parts)
//   payload {"publicKey":KEY,"aud":"mqtt.meshsonar.com","iat":N,"exp":N+85800,"client":"meshsonar-fw/VER"[,"owner":OWNER]}
// The optional "owner" claim is a 64-hex radio key the observer names as its owner (ID step 5): the broker hands it to
// the ingest as an OFFER, and the person who proved that radio by signature accepts it on /me/observers.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSToken {
  static const uint32_t LIFETIME_S = 85800;                        // broker cap is 25 h; the observer firmware uses this
  static const char* const AUD = "mqtt.meshsonar.com";
  static const char* const HEADER_B64 = "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiSldUIn0";   // {"alg":"Ed25519","typ":"JWT"}
  static const size_t TOKEN_MAX = 720;                              // with an owner claim the token is ~560 characters

  void hexUpper(const uint8_t* b, int n, char* out);                 // writes 2n chars + NUL
  int  b64url(const uint8_t* in, int n, char* out);                  // no padding; returns length; out needs 4*ceil(n/3)+1

  // a valid owner is exactly 64 hex digits; out gets it upper-case (65 bytes). Leading/trailing spaces are ignored.
  bool normalizeKey(const char* in, char out[65]);

  // JSON payload; owner may be null or "" (no claim). Returns length, or -1 if it does not fit.
  int  payload(char* out, size_t n, const char* key_hex, uint32_t iat, const char* fw_version, const char* owner_hex);
  // the same for another broker (LetsMesh-style JWT): its own audience (the broker host) and token lifetime
  int  payloadFor(char* out, size_t n, const char* key_hex, uint32_t iat, const char* fw_version, const char* owner_hex,
                  const char* aud, uint32_t lifetime_s);

  // "HEADER_B64.base64url(payload)" into tok; returns its length (the bytes to sign), or -1 if it does not fit
  int  signingInput(char* tok, size_t n, const char* payload, int payload_len);

  // appends "." + HEX(sig) after the signing input; returns the total length, or -1 if it does not fit
  int  finish(char* tok, size_t n, int signing_len, const uint8_t sig[64]);
}
