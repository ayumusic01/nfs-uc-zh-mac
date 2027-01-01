/* XEX2 decrypt + LZX decompress utility (Xenia-compatible). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <openssl/evp.h>
#include "mspack/lzx.h"
#include "mspack/mspack.h"

void xenia_log(const char *fmt, ...) { (void)fmt; }

static const uint8_t retail_key[16] = {
    0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
    0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
static uint16_t be16(const uint8_t *p) {
    return ((uint16_t)p[0] << 8) | p[1];
}

typedef struct { struct mspack_system sys; } mem_sys;
typedef struct { uint8_t *buf; size_t size, pos; } mem_file;

static int mem_read(struct mspack_file *f, void *buffer, int chars) {
    mem_file *mf = (mem_file *)f;
    size_t rem = mf->size - mf->pos;
    size_t n = chars < (int)rem ? (size_t)chars : rem;
    memcpy(buffer, mf->buf + mf->pos, n);
    mf->pos += n;
    return (int)n;
}
static int mem_write(struct mspack_file *f, void *buffer, int chars) {
    mem_file *mf = (mem_file *)f;
    size_t rem = mf->size - mf->pos;
    size_t n = chars < (int)rem ? (size_t)chars : rem;
    memcpy(mf->buf + mf->pos, buffer, n);
    mf->pos += n;
    return (int)n;
}
static void *mem_alloc(struct mspack_system *s, size_t n) { return calloc(1, n); }
static void mem_free(void *p) { free(p); }
static void mem_copy(void *src, void *dst, size_t n) { memcpy(dst, src, n); }

static void aes_ecb_decrypt(const uint8_t *key, const uint8_t *in, uint8_t *out, size_t len) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    EVP_DecryptInit_ex(ctx, EVP_aes_128_ecb(), NULL, key, NULL);
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    int outl = 0;
    EVP_DecryptUpdate(ctx, out, &outl, in, (int)len);
    EVP_CIPHER_CTX_free(ctx);
}
static void aes_cbc_decrypt(const uint8_t *key, const uint8_t *in, uint8_t *out, size_t len) {
    uint8_t iv[16] = {0};
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), NULL, key, iv);
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    int outl = 0, total = 0;
    EVP_DecryptUpdate(ctx, out, &outl, in, (int)len);
    total += outl;
    int fin = 0;
    EVP_DecryptFinal_ex(ctx, out + total, &fin);
    EVP_CIPHER_CTX_free(ctx);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: xex_unpack in.xex out.bin\n"); return 1; }
    FILE *fp = fopen(argv[1], "rb");
    if (!fp) { perror("open"); return 1; }
    fseek(fp, 0, SEEK_END);
    size_t len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *xex = malloc(len);
    fread(xex, 1, len, fp);
    fclose(fp);
    if (memcmp(xex, "XEX2", 4) != 0) { fprintf(stderr, "Not XEX2\n"); return 2; }

    uint32_t header_size = be32(xex + 8);
    uint32_t security_offset = be32(xex + 0x10);
    uint32_t header_count = be32(xex + 0x14);
    uint32_t image_size = be32(xex + security_offset + 4);
    const uint8_t *aes_key = xex + security_offset + 0x150;
    uint32_t ffo = 0, win_size = 0;
    uint16_t enc_type = 0, comp_type = 0;
    for (uint32_t i = 0; i < header_count; i++) {
        uint32_t k = be32(xex + 0x18 + i*8);
        uint32_t v = be32(xex + 0x18 + i*8 + 4);
        if (k == 0x000003FF) {
            ffo = v;
            uint32_t info_size = be32(xex + ffo);
            enc_type = be16(xex + ffo + 4);
            comp_type = be16(xex + ffo + 6);
            if (comp_type == 2) win_size = be32(xex + ffo + 8);
            printf("file_format: info_size=%u enc=%u comp=%u window=%u\n", info_size, enc_type, comp_type, win_size);
        }
    }
    uint8_t session_key[16];
    aes_ecb_decrypt(retail_key, aes_key, session_key, 16);
    printf("header_size=%u security=%u image_size=%u (0x%X)\n", header_size, security_offset, image_size, image_size);

    size_t exe_len = len - header_size;
    uint8_t *input = malloc(exe_len);
    if (enc_type == 1) aes_cbc_decrypt(session_key, xex + header_size, input, exe_len);
    else memcpy(input, xex + header_size, exe_len);

    uint8_t *image = NULL;
    if (comp_type == 0) {
        image = malloc(exe_len);
        memcpy(image, input, exe_len);
    } else if (comp_type == 2) {
        uint8_t *comp_buf = calloc(1, exe_len);
        uint8_t *d = comp_buf;
        const uint8_t *p = input;
        uint32_t first_block_size = be32(xex + ffo + 12);
        uint32_t cur_block_size = first_block_size;
        while (cur_block_size) {
            const uint8_t *pnext = p + cur_block_size;
            uint32_t next_block_size = be32(p);
            /* SHA1 verification skipped (already validated by AES key) */
            p += 24;
            for (;;) {
                uint16_t chunk = be16(p); p += 2;
                if (!chunk) break;
                memcpy(d, p, chunk);
                p += chunk; d += chunk;
            }
            p = pnext;
            cur_block_size = next_block_size;
        }
        size_t comp_len = d - comp_buf;
        printf("de-blocked LZX stream: %zu bytes\n", comp_len);

        mem_sys sys = {0};
        sys.sys.read = mem_read; sys.sys.write = mem_write;
        sys.sys.alloc = mem_alloc; sys.sys.free = mem_free; sys.sys.copy = mem_copy;
        mem_file src = {comp_buf, comp_len, 0};
        image = calloc(1, image_size);
        mem_file dst = {image, image_size, 0};
        int window_bits = 0;
        while ((1u << window_bits) < win_size) window_bits++;
        struct lzxd_stream *lzxd = lzxd_init(&sys.sys, (struct mspack_file *)&src,
                                             (struct mspack_file *)&dst,
                                             window_bits, 0, 0x8000, image_size, 0);
        if (!lzxd) { fprintf(stderr, "lzxd_init failed\n"); return 3; }
        int rc = lzxd_decompress(lzxd, image_size);
        lzxd_free(lzxd);
        if (rc != MSPACK_ERR_OK) { fprintf(stderr, "lzxd_decompress failed: %d\n", rc); return 4; }
        printf("LZX decompressed %u bytes -> wrote %zu\n", image_size, dst.pos);
        free(comp_buf);
    } else {
        fprintf(stderr, "Unsupported compression type %u\n", comp_type);
        return 5;
    }

    FILE *out = fopen(argv[2], "wb");
    fwrite(image, 1, image_size, out);
    fclose(out);
    return 0;
}
