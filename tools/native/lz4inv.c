/* lz4inv.c - 终末地内层两个热函数:C 版,ctypes 直调。
 *   pet_vfs_decrypt_block  与 AnimeStudio VFSUtils.DecryptBlock 逐字节等价
 *   pet_lz4_decompress     与 AnimeStudio LZ4/LZ4Inv.Decompress 逐字节等价
 * 常量由 tools/vfs_aes_const.py 生成,勿手改。
 * 算法来源: EIHRTeam/EndfieldStudio AnimeStudio/Crypto/VFSUtils.cs
 */
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

static const uint8_t SBOX[256] = {
    0xE4, 0xB9, 0x45, 0x07, 0x92, 0x82, 0x2F, 0x43, 0xF5, 0xC9, 0x22, 0x25, 0xA9, 0x4F, 0x46, 0x6D,
    0x4A, 0x71, 0x8B, 0x6C, 0x8C, 0xEB, 0xB2, 0xAC, 0xCF, 0x0C, 0x9E, 0x01, 0x38, 0x32, 0xD3, 0x93,
    0x98, 0x63, 0xDA, 0x96, 0xE5, 0xC4, 0xC3, 0x6B, 0x7F, 0x26, 0x72, 0xD7, 0x97, 0xD5, 0x80, 0xBC,
    0x5D, 0xBB, 0x55, 0x67, 0x10, 0x73, 0xB3, 0x8D, 0xE2, 0x35, 0x29, 0x47, 0xA8, 0x60, 0x3F, 0xC5,
    0xEF, 0x68, 0xEC, 0xBE, 0xAB, 0xC6, 0xB8, 0x5C, 0xD8, 0x15, 0x09, 0x54, 0xF3, 0x7A, 0x40, 0xA2,
    0x30, 0x0A, 0xDC, 0x53, 0xFA, 0xDB, 0xF1, 0x78, 0xDE, 0xAD, 0xF0, 0xB5, 0xC1, 0x81, 0x9F, 0x3E,
    0x83, 0x90, 0x31, 0xF2, 0xFB, 0x21, 0x28, 0x85, 0x06, 0xCA, 0xCD, 0x1E, 0xD4, 0x3C, 0xA0, 0xC8,
    0x23, 0x16, 0x6E, 0x89, 0x1D, 0xE7, 0xEE, 0x5E, 0x42, 0xBD, 0xCB, 0x13, 0x50, 0xA6, 0x4E, 0x49,
    0x58, 0xDF, 0x2C, 0x84, 0x87, 0xB6, 0x91, 0x52, 0xDD, 0x19, 0xF9, 0x2B, 0x4D, 0x77, 0xBA, 0x04,
    0xA5, 0x41, 0xCE, 0x94, 0x3D, 0x5F, 0xFC, 0x9B, 0x79, 0x9A, 0x7E, 0x65, 0x5A, 0xB1, 0x66, 0x34,
    0x56, 0xA7, 0x1A, 0xBF, 0xEA, 0x7D, 0x27, 0x0B, 0x59, 0x2E, 0xAE, 0x14, 0x33, 0xC0, 0x51, 0x39,
    0xC7, 0x3A, 0x2A, 0x9D, 0xF4, 0x7C, 0xCC, 0xD1, 0xD6, 0x70, 0x37, 0x0E, 0x75, 0x02, 0x1B, 0xE3,
    0xE9, 0x48, 0x0D, 0x24, 0x2D, 0xF7, 0xD2, 0xB7, 0xAF, 0xA3, 0xA1, 0x64, 0x7B, 0xED, 0xF8, 0x05,
    0x95, 0x3B, 0x74, 0xFD, 0x62, 0xD0, 0x0F, 0xFF, 0x4B, 0xAA, 0x88, 0x5B, 0x03, 0xB4, 0xE8, 0x9C,
    0xB0, 0x17, 0x1C, 0x76, 0x57, 0xE0, 0xA4, 0x44, 0x20, 0xD9, 0x8E, 0x11, 0x86, 0x69, 0x36, 0xFE,
    0x4C, 0x6F, 0x61, 0x6A, 0x8F, 0xE1, 0x18, 0x8A, 0x12, 0x99, 0xE6, 0x1F, 0x00, 0x08, 0xF6, 0xC2,
};
static const uint8_t KEYV[16] = {
    0x3A, 0xF1, 0x8C, 0x47, 0xB2, 0x09, 0x6D, 0xEE, 0x51, 0x24, 0x90, 0x7C, 0x18, 0xD3, 0xA4, 0x62,
};
static const uint8_t IVV[16] = {
    0xC7, 0x12, 0x5E, 0xA9, 0x04, 0xDB, 0x33, 0x88, 0xF2, 0x0E, 0x77, 0x49, 0x65, 0xBA, 0x1C, 0x93,
};

static const uint64_t XOR_KEY = 0xF19AB7752CDD0196ULL;
static const uint8_t RCON[32] = {

    0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36, 0x6C, 0xD8, 0xAB, 0x4D, 0x9A, 0x2F,
    0x5E, 0xBC, 0x63, 0xC6, 0x97, 0x35, 0x6A, 0xD4, 0xB3, 0x7D, 0xFA, 0xEF, 0xC5, 0x91, 0x39
};

static uint8_t RK[11][4][4];
static int rk_ready = 0;

static uint8_t xtime(uint8_t a) { return (uint8_t)((a & 0x80) ? ((a << 1) ^ 0x1B) : (a << 1)); }

static void expand_key(void)
{
    uint8_t cols[44][4];
    for (int i = 0; i < 4; i++) memcpy(cols[i], KEYV + i * 4, 4);
    for (int i = 4; i < 44; i++) {
        uint8_t w[4];
        memcpy(w, cols[i - 1], 4);
        if (i % 4 == 0) {
            uint8_t t = w[0];
            w[0] = w[1]; w[1] = w[2]; w[2] = w[3]; w[3] = t;
            for (int k = 0; k < 4; k++) w[k] = SBOX[w[k]];
            w[0] ^= RCON[i / 4 - 1];
        }
        for (int k = 0; k < 4; k++) cols[i][k] = (uint8_t)(w[k] ^ cols[i - 4][k]);
    }
    for (int x = 0; x < 11; x++)
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++)
                RK[x][c][r] = cols[x * 4 + c][r];
    rk_ready = 1;
}

static void shift_rows(uint8_t s[4][4])
{
    for (int col = 1; col < 4; col++) {
        uint8_t t0 = s[col][col];
        uint8_t t1 = s[(col + 1) % 4][col];
        uint8_t t2 = s[(col + 2) % 4][col];
        uint8_t t3 = s[(col + 3) % 4][col];
        s[0][col] = t0; s[1][col] = t1; s[2][col] = t2; s[3][col] = t3;
    }
}

static void mix_column(uint8_t a[4])
{
    uint8_t t = (uint8_t)(a[0] ^ a[1] ^ a[2] ^ a[3]);
    uint8_t u = a[0];
    a[0] ^= (uint8_t)(t ^ xtime((uint8_t)(a[0] ^ a[1])));
    a[1] ^= (uint8_t)(t ^ xtime((uint8_t)(a[1] ^ a[2])));
    a[2] ^= (uint8_t)(t ^ xtime((uint8_t)(a[2] ^ a[3])));
    a[3] ^= (uint8_t)(t ^ xtime((uint8_t)(a[3] ^ u)));
}

static void encrypt_block(const uint8_t *pt, uint8_t *out)
{
    uint8_t s[4][4];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            s[i][j] = (uint8_t)(pt[i * 4 + j] ^ RK[0][i][j]);

    for (int r = 1; r < 10; r++) {
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) s[i][j] = SBOX[s[i][j]];
        shift_rows(s);
        for (int i = 0; i < 4; i++) mix_column(s[i]);
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) s[i][j] ^= RK[r][i][j];
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) s[i][j] = SBOX[s[i][j]];
    shift_rows(s);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) s[i][j] ^= RK[10][i][j];

    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) out[i * 4 + j] = s[i][j];
}

static void next_iv(const uint8_t *block, uint8_t *out)
{
    unsigned count = 0;
    for (int i = 0; i < 16; i++) {
        uint8_t shift_src = (uint8_t)((XOR_KEY >> (count & 0x38)) & 0xFF);
        count += 8;
        uint8_t tmp = (uint8_t)(block[i] ^ (uint8_t)(31 * i) ^ shift_src);
        tmp = (uint8_t)((tmp >> 5) | (8 * tmp));
        out[i] = SBOX[tmp];
    }
}

static void decrypt_buf(uint8_t *buf, int n)
{
    uint8_t prev[16];
    memcpy(prev, IVV, 16);
    for (int pos = 0; pos < n; pos += 16) {
        int len = (n - pos < 16) ? (n - pos) : 16;
        uint8_t ks[16];
        encrypt_block(prev, ks);
        for (int i = 0; i < len; i++) buf[pos + i] ^= ks[i];
        next_iv(ks, prev);
    }
}

EXPORT void pet_vfs_decrypt_block(uint8_t *buf, int n)
{
    if (!rk_ready) expand_key();
    if (n <= 256) { decrypt_buf(buf, n); return; }

    int nb = n / 16;
    int step = (nb <= 256) ? (256 / nb) : 1;
    if (step < 1) step = 1;
    int count = (nb < 256) ? nb : 256;

    uint8_t scratch[256];
    for (int i = 0; i < count; i++) memcpy(scratch + i * step, buf + i * 16, step);
    decrypt_buf(scratch, 256);
    for (int i = 0; i < count; i++) memcpy(buf + i * 16, scratch + i * step, step);
}

EXPORT int pet_lz4_decompress(const uint8_t *cmp, int n, uint8_t *dec, int dlen, int inv)
{
    int cp = 0, dp = 0;
    for (;;) {
        if (cp >= n) break;
        uint8_t val = cmp[cp++];
        int enc_count, lit_count;
        if (inv) {
            int lit = val & 0x33, enc = (val & 0xCC) >> 2;
            enc_count = (enc & 3) | (enc >> 2);
            lit_count = (lit & 3) | (lit >> 2);
        } else {
            enc_count = val & 0x0F;
            lit_count = (val >> 4) & 0x0F;
        }
        if (lit_count == 0x0F) {
            int s;
            do {
                if (cp >= n) return -1;
                s = cmp[cp++];
                lit_count += s;
            } while (s == 0xFF);
        }
        if (dp + lit_count > dlen || cp + lit_count > n) return -1;
        memcpy(dec + dp, cmp + cp, (size_t)lit_count);
        cp += lit_count;
        dp += lit_count;
        if (cp >= n) break;

        if (cp + 1 >= n) return -1;
        int back = inv ? ((cmp[cp] << 8) | cmp[cp + 1]) : (cmp[cp] | (cmp[cp + 1] << 8));
        cp += 2;

        if (enc_count == 0x0F) {
            int s;
            do {
                if (cp >= n) return -1;
                s = cmp[cp++];
                enc_count += s;
            } while (s == 0xFF);
        }
        enc_count += 4;

        int enc_pos = dp - back;
        if (enc_pos < 0 || dp + enc_count > dlen) return -1;
        if (enc_count <= back) {
            memcpy(dec + dp, dec + enc_pos, (size_t)enc_count);
            dp += enc_count;
        } else {
            for (int k = 0; k < enc_count; k++) dec[dp++] = dec[enc_pos++];
        }
        if (!(cp < n && dp < dlen)) break;
    }
    return dp;
}
