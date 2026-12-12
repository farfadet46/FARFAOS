/* crypto.h - primitives pour TLS 1.3 */
#ifndef CRYPTO_H
#define CRYPTO_H
struct sha256 { u32 h[8]; u8 buf[64]; u32 n; u64 len; };
void sha256_init(struct sha256 *s);
void sha256_update(struct sha256 *s, const void *d, u32 len);
void sha256_final(struct sha256 *s, u8 *out);
void sha256(const void *d, u32 len, u8 *out);
void hmac_sha256(const u8 *key, u32 klen, const void *d, u32 len, u8 *out);
void hkdf_extract(const u8 *salt, u32 slen, const u8 *ikm, u32 ilen, u8 *prk);
void hkdf_expand_label(const u8 *secret, const char *label, const u8 *ctx, int clen, u8 *out, int olen);
void x25519(u8 *q, const u8 *n, const u8 *p);
void x25519_base(u8 *q, const u8 *n);
struct aes128 { u8 rk[176]; };
void aes128_init(struct aes128 *a, const u8 *key);
void aes128_encrypt(const struct aes128 *a, const u8 *in, u8 *out);
void gcm_encrypt(const struct aes128 *a, const u8 *iv, const u8 *aad, u32 alen, const u8 *p, u32 len, u8 *c, u8 *tag);
int gcm_decrypt(const struct aes128 *a, const u8 *iv, const u8 *aad, u32 alen, const u8 *c, u32 len, const u8 *tag, u8 *p);
#endif
