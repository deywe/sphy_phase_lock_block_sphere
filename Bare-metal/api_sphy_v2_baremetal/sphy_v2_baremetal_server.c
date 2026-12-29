/*
 * =============================================================================
 *  SPHY V2 BARE-METAL API SERVER — C99 / POSIX / ZERO-HEAP ENGINE
 * =============================================================================
 *  Copyright (c) 2026 Harpia Quantum Deep Tech — Black Swan Research.
 *  Author: Deywe Okabe
 *
 *  INTELLECTUAL PROPERTY NOTICE
 *  The bare-metal C99 source code, real-time synchronization architecture,
 *  internal gain schedules, token scope design and cryptographic telemetry
 *  pipeline associated with the SPHY V2 engine are the exclusive intellectual
 *  property of Harpia Quantum. No proprietary calibration constants, production
 *  coupling topologies or internal state-machine coefficients are disclosed in
 *  this interface. This server is provided solely as an auditable, generic
 *  execution interface for verification and peer review.
 *
 *  Build:
 *    gcc -std=c99 -O2 -Wall -Wextra sphy_v2_baremetal_server.c -lm \
 *        -o sphy_v2_baremetal_server
 *
 *  Server (default port 9012):
 *    ./sphy_v2_baremetal_server --host 0.0.0.0 --port 9012 \
 *        --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv \
 *        --panel sphy_v2_baremetal_panel.html
 *
 *  Token administration (scope: sphy_v2_baremetal):
 *    ./sphy_v2_baremetal_server --issue-token --client-id evaluator \
 *        --ttl-hours 24 --token-file tokens.tsv
 *    ./sphy_v2_baremetal_server --list-tokens --token-file tokens.tsv
 *    ./sphy_v2_baremetal_server --revoke-client --client-id evaluator \
 *        --token-file tokens.tsv
 *
 *  Endpoints:
 *    GET  /                    -> local single-file HTML/JS panel
 *    GET  /health              -> service health (no token)
 *    GET  /v1/me               -> token identity (Bearer required)
 *    POST /generate            -> JSON body (Bearer required), returns CSV
 *    GET  /generate?seed=...   -> query string (Bearer required), returns CSV
 * =============================================================================
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* ============================================================================
 * 1. PROTOCOL / LIMITS / STATIC BUFFERS (ZERO MALLOC IN ENGINE)
 * ============================================================================ */
#define SERVER_DEFAULT_HOST       "0.0.0.0"
#define SERVER_DEFAULT_PORT       9012
#define TOKEN_SCOPE               "sphy_v2_baremetal"
#define TOKEN_PREFIX              "sphy2_"
#define MAX_TOKEN_ENTRIES         256
#define TOKEN_FILE_CAP            1024
#define PANEL_PATH_CAP            1024

#define DT                        0.02
#define OMEGA_REF                 (2.0 * M_PI * 0.5)  /* 0.5 Hz */
#define MIN_DURACAO_S             0.02
#define MAX_DURACAO_S             120.0
#define MAX_RUIDO_STD             5.0
#define MAX_FRAMES                6000ULL
#define MAX_AUDITOR_LEN           80

#define HTTP_REQ_CAP              (24u * 1024u)
#define HTTP_BODY_CAP             (8u * 1024u)
#define CSV_BUF_CAP               (8u * 1024u * 1024u)
#define PANEL_BUF_CAP             (256u * 1024u)

static char g_req_buf[HTTP_REQ_CAP + 1];
static char g_csv_buf[CSV_BUF_CAP];
static char g_panel_buf[PANEL_BUF_CAP + 1];
static char g_panel_path[PANEL_PATH_CAP] = "sphy_v2_baremetal_panel.html";

/* ============================================================================
 * 2. TELEMETRIA DE SILÍCIO: RDTSC / RDTSCP + MONOTONIC_RAW
 * ============================================================================ */
static inline uint64_t rdtsc_begin(void) {
    uint32_t lo, hi;
    __asm__ __volatile__("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t rdtsc_end(void) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdtscp\n\tlfence" : "=a"(lo), "=d"(hi) :: "rcx", "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t atomic_ts_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void utc_now_iso(char *out, size_t cap) {
    struct timespec ts;
    struct tm tm_utc;
    clock_gettime(CLOCK_REALTIME, &ts);
    gmtime_r(&ts.tv_sec, &tm_utc);
    int ms = (int)((ts.tv_nsec / 1000000L) % 1000L);
    if (ms < 0) ms = 0;
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
             tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec, ms);
    size_t n = strlen(tmp);
    if (n >= cap) n = cap - 1;
    memcpy(out, tmp, n);
    out[n] = '\0';
}

/* ============================================================================
 * 3. PRNG DETERMINÍSTICO (xorshift64* + Box-Muller) — ZERO ALOCAÇÃO
 * ============================================================================ */
typedef struct {
    uint64_t state;
    int has_spare;
    double spare;
} RngState;

static inline uint64_t rng_u64(RngState *r) {
    uint64_t x = r->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    r->state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static inline double rng_uniform01(RngState *r) {
    return (rng_u64(r) >> 11) * (1.0 / 9007199254740992.0);
}

static double rng_normal(RngState *r, double mean, double std) {
    if (std <= 0.0) return mean;
    if (r->has_spare) {
        r->has_spare = 0;
        return mean + std * r->spare;
    }
    double u, v, s;
    do {
        u = rng_uniform01(r) * 2.0 - 1.0;
        v = rng_uniform01(r) * 2.0 - 1.0;
        s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);
    s = sqrt(-2.0 * log(s) / s);
    r->spare = v * s;
    r->has_spare = 1;
    return mean + std * (u * s);
}

/* ============================================================================
 * 4. SHA-256 BARE-METAL (FIPS 180-4, SEM OPENSSL)
 * ============================================================================ */
typedef struct {
    uint8_t data[64];
    uint32_t datalen;
    uint64_t bitlen;
    uint32_t state[8];
} SHA256_CTX;

static const uint32_t k256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define ROTR(a,b) (((a) >> (b)) | ((a) << (32 - (b))))
#define CH(x,y,z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x,y,z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTR(x,2) ^ ROTR(x,13) ^ ROTR(x,22))
#define EP1(x) (ROTR(x,6) ^ ROTR(x,11) ^ ROTR(x,25))
#define SIG0(x) (ROTR(x,7) ^ ROTR(x,18) ^ ((x) >> 3))
#define SIG1(x) (ROTR(x,17) ^ ROTR(x,19) ^ ((x) >> 10))

static void sha256_transform(SHA256_CTX *ctx, const uint8_t data[]) {
    uint32_t a, b, c, d, e, f, g, h, i, j, t1, t2, m[64];
    for (i = 0, j = 0; i < 16; ++i, j += 4)
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j+1] << 16) |
               ((uint32_t)data[j+2] << 8) | ((uint32_t)data[j+3]);
    for (; i < 64; ++i)
        m[i] = SIG1(m[i-2]) + m[i-7] + SIG0(m[i-15]) + m[i-16];

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];

    for (i = 0; i < 64; ++i) {
        t1 = h + EP1(e) + CH(e,f,g) + k256[i] + m[i];
        t2 = EP0(a) + MAJ(a,b,c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(SHA256_CTX *ctx) {
    ctx->datalen = 0; ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
}

static void sha256_update(SHA256_CTX *ctx, const uint8_t data[], size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void sha256_final(SHA256_CTX *ctx, uint8_t hash[32]) {
    uint32_t i = ctx->datalen;
    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0x00;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0x00;
        sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += ctx->datalen * 8;
    ctx->data[63] = (uint8_t)(ctx->bitlen);
    ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
    ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
    ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
    ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
    ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
    ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
    ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
    sha256_transform(ctx, ctx->data);

    for (i = 0; i < 4; ++i) {
        hash[i]      = (uint8_t)((ctx->state[0] >> (24 - i * 8)) & 0xff);
        hash[i+4]    = (uint8_t)((ctx->state[1] >> (24 - i * 8)) & 0xff);
        hash[i+8]    = (uint8_t)((ctx->state[2] >> (24 - i * 8)) & 0xff);
        hash[i+12]   = (uint8_t)((ctx->state[3] >> (24 - i * 8)) & 0xff);
        hash[i+16]   = (uint8_t)((ctx->state[4] >> (24 - i * 8)) & 0xff);
        hash[i+20]   = (uint8_t)((ctx->state[5] >> (24 - i * 8)) & 0xff);
        hash[i+24]   = (uint8_t)((ctx->state[6] >> (24 - i * 8)) & 0xff);
        hash[i+28]   = (uint8_t)((ctx->state[7] >> (24 - i * 8)) & 0xff);
    }
}

static void bytes_to_hex(const uint8_t in[32], char out[65]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i*2]   = hex[(in[i] >> 4) & 0xf];
        out[i*2+1] = hex[in[i] & 0xf];
    }
    out[64] = '\0';
}

static void sha256_hex_string(const char *s, char out_hex[65]) {
    SHA256_CTX ctx;
    uint8_t digest[32];
    sha256_init(&ctx);
    sha256_update(&ctx, (const uint8_t *)s, strlen(s));
    sha256_final(&ctx, digest);
    bytes_to_hex(digest, out_hex);
}

/* ============================================================================
 * 5. NÚCLEO SPHY V2 (ESTÁTICO, ZERO HEAP)
 * ============================================================================ */
typedef struct {
    double omega_alvo;
    double kp, ki, K;
    double phi;
    double erro_int;
    char prev_hash[65];
} SphyAgent;

static void sphy_init(SphyAgent *a, double omega_alvo) {
    a->omega_alvo = omega_alvo;
    a->kp = 34.0;
    a->ki = 6.0;
    a->K = 18.0;
    a->phi = M_PI * 0.75;   /* começa dessincronizada para observar o phase-lock */
    a->erro_int = 0.0;
    memset(a->prev_hash, '0', 64);
    a->prev_hash[64] = '\0';
}

static void sphy_step(SphyAgent *a, double phi_atacado, int bit_flip, double dt,
                      double *out_z, double *out_R,
                      double *out_erro_ctrl, double *out_erro_bruto,
                      double *out_u_ctrl) {
    double d_bruto = phi_atacado - a->phi;
    double erro_bruto = atan2(sin(d_bruto), cos(d_bruto));

    /* Compensação ativa de inversão de fase (180 graus) */
    double phi_comp = bit_flip ? (phi_atacado - M_PI) : phi_atacado;
    double d_ctrl = phi_comp - a->phi;
    double erro_ctrl = atan2(sin(d_ctrl), cos(d_ctrl));

    a->erro_int += erro_ctrl * dt;

    /* Ganho fixo de malha fechada: deadbeat sintonizado sem sobressinal */
    double u_ctrl = a->K * sin(erro_ctrl)
                  + a->kp * erro_ctrl
                  + a->ki * a->erro_int;

    a->phi += (a->omega_alvo + u_ctrl) * dt;

    /* Ordem de Kuramoto R = |0.5 * (e^{i*phi_comp} + e^{i*phi_agente})| */
    double re = 0.5 * (cos(phi_comp) + cos(a->phi));
    double im = 0.5 * (sin(phi_comp) + sin(a->phi));
    double R = sqrt(re * re + im * im);
    double z_sphy = cos(erro_ctrl);

    *out_z = z_sphy;
    *out_R = R;
    *out_erro_ctrl = erro_ctrl;
    *out_erro_bruto = erro_bruto;
    *out_u_ctrl = u_ctrl;
}

/* ============================================================================
 * 6. TOKEN STORE — SHA-256 HASHES / ESCOPO DEDICADO / COMPARAÇÃO CONSTANTE
 * ============================================================================ */
typedef struct {
    char client_id[96];
    char token_hash_hex[65];
    int64_t created_epoch;
    int64_t expires_epoch;   /* 0 = sem expiração */
    int revoked;
} TokenEntry;

typedef struct {
    char client_id[96];
    int64_t expires_epoch;
} AuthInfo;

static TokenEntry g_tokens[MAX_TOKEN_ENTRIES];
static int g_token_count = 0;
static char g_token_file[TOKEN_FILE_CAP] = "sphy_v2_baremetal_tokens.tsv";
static char g_admin_key_file[TOKEN_FILE_CAP] = "/var/lib/sphy/sphy_v2_baremetal_admin.sha256";
static char g_admin_json[131072];
static struct stat g_token_stat;
static int g_token_stat_valid = 0;

static void copy_string(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int is_hex64(const char *s) {
    if (strlen(s) != 64) return 0;
    for (int i = 0; i < 64; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) return 0;
    }
    return 1;
}

static int is_valid_client_id(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 64) return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
    }
    return 1;
}

static void token_load(void) {
    g_token_count = 0;
    FILE *fp = fopen(g_token_file, "r");
    if (!fp) return;

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = '\0';
        if (len == 0 || line[0] == '#') continue;
        if (g_token_count >= MAX_TOKEN_ENTRIES) break;

        char *save = NULL;
        char *scope = strtok_r(line, "|", &save);
        char *client = strtok_r(NULL, "|", &save);
        char *hash = strtok_r(NULL, "|", &save);
        char *created = strtok_r(NULL, "|", &save);
        char *expires = strtok_r(NULL, "|", &save);
        char *revoked = strtok_r(NULL, "|", &save);
        if (!scope || !client || !hash || !created || !expires || !revoked) continue;
        if (strcmp(scope, TOKEN_SCOPE) != 0) continue;  /* escopo dedicado */
        if (!is_valid_client_id(client) || !is_hex64(hash)) continue;

        for (int i = 0; i < 64; ++i) hash[i] = (char)tolower((unsigned char)hash[i]);
        TokenEntry *e = &g_tokens[g_token_count];
        memset(e, 0, sizeof(*e));
        copy_string(e->client_id, sizeof(e->client_id), client);
        copy_string(e->token_hash_hex, sizeof(e->token_hash_hex), hash);
        e->created_epoch = strtoll(created, NULL, 10);
        e->expires_epoch = strtoll(expires, NULL, 10);
        e->revoked = (strcmp(revoked, "1") == 0) ? 1 : 0;
        g_token_count++;
    }
    fclose(fp);
}

static void token_reload_if_changed(void) {
    struct stat st;
    if (stat(g_token_file, &st) != 0) {
        g_token_count = 0;
        g_token_stat_valid = 0;
        return;
    }
    int changed = !g_token_stat_valid ||
                  st.st_ino != g_token_stat.st_ino ||
                  st.st_size != g_token_stat.st_size ||
                  st.st_mtim.tv_sec != g_token_stat.st_mtim.tv_sec ||
                  st.st_mtim.tv_nsec != g_token_stat.st_mtim.tv_nsec;
    if (changed) {
        token_load();
        g_token_stat = st;
        g_token_stat_valid = 1;
    }
}

/* Comparação em tempo constante (sem saída antecipada) contra hashes SHA-256. */
static int authenticate_bearer(const char *bearer, AuthInfo *out) {
    token_reload_if_changed();
    if (!bearer || bearer[0] == '\0') return 0;
    size_t blen = strlen(bearer);
    if (blen > 256) return 0;

    char supplied_hash[65];
    sha256_hex_string(bearer, supplied_hash);
    int64_t now = (int64_t)time(NULL);

    int found = -1;
    for (int i = 0; i < g_token_count; ++i) {
        unsigned char diff = 0;
        const char *stored = g_tokens[i].token_hash_hex;
        for (int j = 0; j < 64; ++j) {
            diff |= (unsigned char)(supplied_hash[j] ^ stored[j]);
        }
        int hash_equal = (diff == 0);
        int active = (!g_tokens[i].revoked) &&
                     (g_tokens[i].expires_epoch == 0 || now < g_tokens[i].expires_epoch);
        if (hash_equal && active) {
            found = i;
        }
    }
    if (found < 0) return 0;
    if (out) {
        memset(out, 0, sizeof(*out));
        copy_string(out->client_id, sizeof(out->client_id), g_tokens[found].client_id);
        out->expires_epoch = g_tokens[found].expires_epoch;
    }
    return 1;
}

/* Autenticação administrativa: hash SHA-256 da chave em arquivo 600. */
static int read_admin_key_hash(char stored[65]) {
    FILE *fp = fopen(g_admin_key_file, "r");
    if (!fp) return 0;
    char line[256];
    int ok = 0;
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r' ||
                           line[len-1] == ' ' || line[len-1] == '\t')) line[--len] = '\0';
        if (len == 0 || line[0] == '#') continue;
        if (len == 64 && is_hex64(line)) {
            for (int i = 0; i < 64; ++i) stored[i] = (char)tolower((unsigned char)line[i]);
            stored[64] = '\0';
            ok = 1;
            break;
        }
    }
    fclose(fp);
    return ok;
}

static int authenticate_admin(const char *supplied) {
    if (!supplied || supplied[0] == '\0') return 0;
    if (strlen(supplied) > 256) return 0;
    char stored[65];
    if (!read_admin_key_hash(stored)) return 0;
    char supplied_hash[65];
    sha256_hex_string(supplied, supplied_hash);
    unsigned char diff = 0;
    for (int j = 0; j < 64; ++j) {
        diff |= (unsigned char)(supplied_hash[j] ^ stored[j]);
    }
    return diff == 0;
}

static int random_bytes(unsigned char *buf, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return 0;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return 0;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    return got == n;
}

static int cli_issue_token(const char *client_id, int ttl_hours) {
    if (!is_valid_client_id(client_id)) {
        fprintf(stderr, "[ERROR] client-id inválido (use [A-Za-z0-9_.-], max 64).\n");
        return 1;
    }
    if (ttl_hours < 1 || ttl_hours > 8760) {
        fprintf(stderr, "[ERROR] ttl-hours deve estar entre 1 e 8760.\n");
        return 1;
    }
    unsigned char raw[32];
    if (!random_bytes(raw, sizeof(raw))) {
        fprintf(stderr, "[ERROR] falha ao ler /dev/urandom.\n");
        return 1;
    }
    char hex[65];
    bytes_to_hex(raw, hex);
    char token[128];
    snprintf(token, sizeof(token), "%s%s", TOKEN_PREFIX, hex);
    char hash[65];
    sha256_hex_string(token, hash);

    int existed = (access(g_token_file, F_OK) == 0);
    FILE *fp = fopen(g_token_file, "a");
    if (!fp) {
        fprintf(stderr, "[ERROR] não foi possível abrir %s: %s\n", g_token_file, strerror(errno));
        return 1;
    }
    fchmod(fileno(fp), 0600);
    if (!existed) {
        fprintf(fp, "# SPHY V2 Bare-Metal token registry (scope %s)\n", TOKEN_SCOPE);
        fprintf(fp, "# scope|client_id|token_sha256|created_epoch|expires_epoch|revoked\n");
    }
    int64_t now = (int64_t)time(NULL);
    int64_t expires = now + (int64_t)ttl_hours * 3600;
    fprintf(fp, "%s|%s|%s|%lld|%lld|0\n", TOKEN_SCOPE, client_id, hash,
            (long long)now, (long long)expires);
    fclose(fp);

    char exp_iso[40];
    time_t et = (time_t)expires;
    struct tm tm_utc;
    gmtime_r(&et, &tm_utc);
    strftime(exp_iso, sizeof(exp_iso), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);

    printf("TOKEN_SCOPE=%s\n", TOKEN_SCOPE);
    printf("CLIENT_ID=%s\n", client_id);
    printf("EXPIRES_AT=%lld\n", (long long)expires);
    printf("EXPIRES_UTC=%s\n", exp_iso);
    printf("TOKEN=%s\n", token);
    printf("TOKEN_FILE=%s\n", g_token_file);
    return 0;
}

static void format_epoch_utc(int64_t epoch, char *out, size_t cap) {
    if (epoch <= 0) {
        snprintf(out, cap, "never");
        return;
    }
    time_t t = (time_t)epoch;
    struct tm tm_utc;
    gmtime_r(&t, &tm_utc);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

static int cli_list_tokens(void) {
    token_load();
    printf("scope=%s tokens=%d file=%s\n", TOKEN_SCOPE, g_token_count, g_token_file);
    for (int i = 0; i < g_token_count; ++i) {
        char c_iso[40], e_iso[40];
        format_epoch_utc(g_tokens[i].created_epoch, c_iso, sizeof(c_iso));
        format_epoch_utc(g_tokens[i].expires_epoch, e_iso, sizeof(e_iso));
        printf("%-20s created=%s expires=%s revoked=%d hash_prefix=%.12s\n",
               g_tokens[i].client_id, c_iso, e_iso, g_tokens[i].revoked,
               g_tokens[i].token_hash_hex);
    }
    return 0;
}

static int revoke_tokens_internal(const char *client_id, const char *token_arg,
                                  int *changed_out, char *err, size_t errcap) {
    FILE *in = fopen(g_token_file, "r");
    if (!in) {
        snprintf(err, errcap, "erro ao abrir registro de tokens: %.120s", strerror(errno));
        return 0;
    }
    char tmp_path[TOKEN_FILE_CAP + 64];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", g_token_file, (long)getpid());
    FILE *out = fopen(tmp_path, "w");
    if (!out) {
        fclose(in);
        snprintf(err, errcap, "erro ao criar arquivo temporario: %.120s", strerror(errno));
        return 0;
    }
    fchmod(fileno(out), 0600);

    char target_hash[65] = {0};
    if (token_arg && token_arg[0]) sha256_hex_string(token_arg, target_hash);
    int changed = 0;
    char line[1024];
    while (fgets(line, sizeof(line), in)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = '\0';
        if (len == 0 || line[0] == '#') {
            fprintf(out, "%s\n", line);
            continue;
        }
        char copy[1024];
        copy_string(copy, sizeof(copy), line);
        char *save = NULL;
        char *scope = strtok_r(copy, "|", &save);
        char *client = strtok_r(NULL, "|", &save);
        char *hash = strtok_r(NULL, "|", &save);
        char *created = strtok_r(NULL, "|", &save);
        char *expires = strtok_r(NULL, "|", &save);
        char *revoked = strtok_r(NULL, "|", &save);
        if (!scope || !client || !hash || !created || !expires || !revoked) {
            fprintf(out, "%s\n", line);
            continue;
        }
        for (int i = 0; hash[i]; ++i) hash[i] = (char)tolower((unsigned char)hash[i]);
        int match = 0;
        if (strcmp(scope, TOKEN_SCOPE) == 0) {
            if (client_id && client_id[0] && strcmp(client, client_id) == 0) match = 1;
            if (token_arg && token_arg[0] && strcmp(hash, target_hash) == 0) match = 1;
        }
        if (match && strcmp(revoked, "0") == 0) {
            revoked[0] = '1';
            changed++;
        }
        fprintf(out, "%s|%s|%s|%s|%s|%s\n", scope, client, hash, created, expires, revoked);
    }
    fclose(in);
    fclose(out);
    if (rename(tmp_path, g_token_file) != 0) {
        snprintf(err, errcap, "falha no rename: %s", strerror(errno));
        unlink(tmp_path);
        return 0;
    }
    *changed_out = changed;
    return 1;
}

static int cli_revoke(const char *client_id, const char *token_arg) {
    int changed = 0;
    char err[256] = {0};
    if (!revoke_tokens_internal(client_id, token_arg, &changed, err, sizeof(err))) {
        fprintf(stderr, "[ERROR] %s\n", err);
        return 1;
    }
    printf("revoked=%d scope=%s file=%s\n", changed, TOKEN_SCOPE, g_token_file);
    return 0;
}

/* ============================================================================
 * 7. PARÂMETROS DA SIMULAÇÃO (DEFAULTS SEGUROS / SANITIZAÇÃO)
 * ============================================================================ */
typedef struct {
    uint64_t seed;
    double duracao_s;
    double ruido_std;
    double prob_bitflip;
    char auditor_name[MAX_AUDITOR_LEN + 1];
} SimParams;

typedef struct {
    int ok;
    char error[256];
    double wall_s;
    double sim_duration_s;
    double avg_rdtsc;
    double R_avg;
    uint64_t frames;
    uint64_t tsc_min;
    uint64_t tsc_max;
    long heap_delta_final;
    char final_hash[65];
    char run_utc[40];
    size_t csv_len;
} RunResult;

static void params_init(SimParams *p) {
    p->seed = 0x9E3779B97F4A7C15ULL;
    p->duracao_s = 60.0;
    p->ruido_std = 0.35;
    p->prob_bitflip = 1.0;
    p->auditor_name[0] = '\0';
}

static int parse_u64_strict(const char *s, uint64_t *out) {
    if (!s || !*s || s[0] == '-' || s[0] == '+') return 0;
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno == ERANGE || end == s) return 0;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = (uint64_t)v;
    return 1;
}

static int parse_double_strict(const char *s, double *out) {
    if (!s || !*s) return 0;
    errno = 0;
    char *end = NULL;
    double v = strtod(s, &end);
    if (errno == ERANGE || end == s || !isfinite(v)) return 0;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

static int sanitize_auditor(const char *in, char *out, size_t out_cap) {
    if (!in || !out || out_cap < 2) return 0;
    size_t j = 0;
    int last_space = 1;
    for (size_t i = 0; in[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)in[i];
        int allowed = (c < 128) && (isalnum(c) || c == '_' || c == '-' || c == '.');
        int space = (c == ' ' || c == '\t');
        if (!allowed && !space) continue;  /* remove vírgulas, CR/LF e especiais */
        if (space) {
            if (last_space) continue;
            if (j + 1 >= out_cap) break;
            out[j++] = ' ';
            last_space = 1;
        } else {
            if (j + 1 >= out_cap || j >= MAX_AUDITOR_LEN) break;
            out[j++] = (char)c;
            last_space = 0;
        }
    }
    while (j > 0 && out[j-1] == ' ') j--;
    out[j] = '\0';
    return j > 0;
}

static int apply_seed(SimParams *p, const char *v, char *err, size_t errcap) {
    uint64_t seed = 0;
    if (!parse_u64_strict(v, &seed) || seed == 0) {
        snprintf(err, errcap, "seed deve ser inteiro decimal entre 1 e 18446744073709551615.");
        return 0;
    }
    p->seed = seed;
    return 1;
}

static int apply_double_param(const char *name, double lo, double hi,
                              const char *v, double *dst,
                              char *err, size_t errcap) {
    double d = 0.0;
    if (!parse_double_strict(v, &d) || d < lo || d > hi) {
        snprintf(err, errcap, "%s deve ser numérico no intervalo [%.2f, %.2f].", name, lo, hi);
        return 0;
    }
    *dst = d;
    return 1;
}

static int apply_auditor(SimParams *p, const char *v, char *err, size_t errcap) {
    if (!v || strlen(v) > 256) {
        snprintf(err, errcap, "auditor_name inválido ou muito longo (max 80 caracteres).");
        return 0;
    }
    char clean[MAX_AUDITOR_LEN + 1];
    if (!sanitize_auditor(v, clean, sizeof(clean))) {
        snprintf(err, errcap, "auditor_name é obrigatório e deve conter letras/números.");
        return 0;
    }
    copy_string(p->auditor_name, sizeof(p->auditor_name), clean);
    return 1;
}

static int url_decode(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            int hi = src[i+1] ? tolower((unsigned char)src[i+1]) : -1;
            int lo = src[i+2] ? tolower((unsigned char)src[i+2]) : -1;
            int hv = (hi >= '0' && hi <= '9') ? hi - '0' : (hi >= 'a' && hi <= 'f') ? hi - 'a' + 10 : -1;
            int lv = (lo >= '0' && lo <= '9') ? lo - '0' : (lo >= 'a' && lo <= 'f') ? lo - 'a' + 10 : -1;
            if (hv < 0 || lv < 0) return 0;
            c = (unsigned char)((hv << 4) | lv);
            i += 2;
        }
        if (j + 1 >= cap) return 0;
        dst[j++] = (char)c;
    }
    dst[j] = '\0';
    return 1;
}

static int apply_key_value(SimParams *p, const char *key, const char *val,
                           char *err, size_t errcap) {
    if (strcmp(key, "seed") == 0) return apply_seed(p, val, err, errcap);
    if (strcmp(key, "duracao_s") == 0)
        return apply_double_param("duracao_s", MIN_DURACAO_S, MAX_DURACAO_S, val, &p->duracao_s, err, errcap);
    if (strcmp(key, "ruido_std") == 0)
        return apply_double_param("ruido_std", 0.0, MAX_RUIDO_STD, val, &p->ruido_std, err, errcap);
    if (strcmp(key, "prob_bitflip") == 0)
        return apply_double_param("prob_bitflip", 0.0, 1.0, val, &p->prob_bitflip, err, errcap);
    if (strcmp(key, "auditor_name") == 0) return apply_auditor(p, val, err, errcap);
    return 1;  /* chaves desconhecidas são ignoradas */
}

static int parse_query_params(const char *query, SimParams *p, char *err, size_t errcap) {
    const char *cur = query;
    while (cur && *cur) {
        const char *amp = strchr(cur, '&');
        size_t len = amp ? (size_t)(amp - cur) : strlen(cur);
        if (len > 0) {
            if (len > 1024) {
                snprintf(err, errcap, "query parameter muito longo.");
                return 0;
            }
            char pair[1025];
            memcpy(pair, cur, len);
            pair[len] = '\0';
            char *eq = strchr(pair, '=');
            if (eq) {
                *eq = '\0';
                char key[256], val[768];
                if (!url_decode(pair, key, sizeof(key)) ||
                    !url_decode(eq + 1, val, sizeof(val))) {
                    snprintf(err, errcap, "percent-encoding inválido na query.");
                    return 0;
                }
                if (!apply_key_value(p, key, val, err, errcap)) return 0;
            }
        }
        if (!amp) break;
        cur = amp + 1;
    }
    return 1;
}

static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

static const char *json_find_value(const char *json, const char *key) {
    char pattern[96];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = json;
    while ((p = strstr(p, pattern)) != NULL) {
        const char *q = skip_ws(p + strlen(pattern));
        if (*q == ':') return skip_ws(q + 1);
        p += strlen(pattern);
    }
    return NULL;
}

/* Retorna 1 = extraído, 0 = null/inválido, -1 = ausente. */
static int json_extract_scalar(const char *v, char *out, size_t cap) {
    if (!v || !*v) return 0;
    if (*v == '"') {
        const char *p = v + 1;
        size_t j = 0;
        while (*p && *p != '"') {
            unsigned char c = (unsigned char)*p++;
            if (c == '\\') {
                char esc = *p++;
                if (!esc) return 0;
                switch (esc) {
                    case '"': c = '"'; break;
                    case '\\': c = '\\'; break;
                    case '/': c = '/'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    case 'n': c = '\n'; break;
                    case 'r': c = '\r'; break;
                    case 't': c = '\t'; break;
                    case 'u': {
                        int code = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = p[k];
                            if (!h) return 0;
                            int hv = (h >= '0' && h <= '9') ? h - '0' :
                                     (h >= 'a' && h <= 'f') ? h - 'a' + 10 :
                                     (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                            if (hv < 0) return 0;
                            code = (code << 4) | hv;
                        }
                        p += 4;
                        c = (code > 0 && code < 128) ? (unsigned char)code : '?';
                        break;
                    }
                    default: return 0;
                }
            }
            if (j + 1 >= cap) return 0;
            out[j++] = (char)c;
        }
        if (*p != '"') return 0;
        out[j] = '\0';
        return 1;
    }
    const char *p = v;
    size_t j = 0;
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) {
        if (j + 1 >= cap) return 0;
        out[j++] = *p++;
    }
    out[j] = '\0';
    if (j == 0) return 0;
    if (strcmp(out, "null") == 0 || strcmp(out, "true") == 0 || strcmp(out, "false") == 0) return 0;
    return 1;
}

static int parse_json_params(const char *body, size_t body_len, SimParams *p,
                             char *err, size_t errcap) {
    if (body_len == 0) return 1;
    if (body_len > HTTP_BODY_CAP) {
        snprintf(err, errcap, "corpo JSON muito grande.");
        return 0;
    }
    char json[HTTP_BODY_CAP + 1];
    memcpy(json, body, body_len);
    json[body_len] = '\0';
    const char *start = skip_ws(json);
    if (*start != '{') {
        snprintf(err, errcap, "corpo deve ser um objeto JSON.");
        return 0;
    }
    static const char *keys[] = {
        "seed", "duracao_s", "ruido_std", "prob_bitflip", "auditor_name"
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        const char *val = json_find_value(start, keys[i]);
        if (!val) continue;
        char scalar[768];
        if (!json_extract_scalar(val, scalar, sizeof(scalar))) {
            snprintf(err, errcap, "valor JSON inválido para '%s'.", keys[i]);
            return 0;
        }
        if (!apply_key_value(p, keys[i], scalar, err, errcap)) return 0;
    }
    return 1;
}

/* ============================================================================
 * 8. MOTOR DE EXECUÇÃO — CSV + LEDGER SHA-256 COM CERTIFICADO DE EXECUÇÃO
 * ============================================================================ */
static const char *CSV_HEADER =
    "frame,tempo_s,atomic_ts_ns,utc_timestamp,auditor_name,rdtsc_ticks,"
    "zero_heap,static_mem_bytes,heap_delta_bytes,phi_sistema_limpo,"
    "phi_sistema_atacado,phi_agente,bit_flip,ruido_termico,erro_rad,"
    "erro_graus,erro_bruto_graus,u_controle,z_sphy_cos_dphi,coerencia_R,"
    "phi_rand,z_rand,x_sis,y_sis,x_sphy,y_sphy,x_rand,y_rand,sha256\n";

static int run_simulation(const SimParams *p, RunResult *res) {
    memset(res, 0, sizeof(*res));
    res->ok = 0;

    uint64_t n_passos = (uint64_t)floor(p->duracao_s / DT + 1e-9);
    if (n_passos < 1) n_passos = 1;
    if (n_passos > MAX_FRAMES) n_passos = MAX_FRAMES;

    /* Inicializa estado de formatação UTC antes de medir o heap delta. */
    utc_now_iso(res->run_utc, sizeof(res->run_utc));

    size_t pos = 0;
    int n = snprintf(g_csv_buf, CSV_BUF_CAP, "%s", CSV_HEADER);
    if (n < 0 || (size_t)n >= CSV_BUF_CAP) {
        snprintf(res->error, sizeof(res->error), "buffer CSV insuficiente para cabeçalho.");
        return 0;
    }
    pos = (size_t)n;

    static SphyAgent agente;
    sphy_init(&agente, OMEGA_REF);

    RngState rng;
    rng.state = p->seed;
    rng.has_spare = 0;
    rng.spare = 0.0;

    const int zero_heap = 1;
    const size_t static_mem_bytes = sizeof(SphyAgent) + sizeof(RngState);
    const double rad2deg = 180.0 / M_PI;

    double t_atual = 0.0;
    uint64_t tsc_sum = 0, tsc_min = UINT64_MAX, tsc_max = 0;
    double R_sum = 0.0;

    void *brk_inicio = sbrk(0);
    uint64_t t_wall0 = atomic_ts_ns();

    for (uint64_t frame = 1; frame <= n_passos; ++frame) {
        uint64_t t0 = rdtsc_begin();
        uint64_t ts_ns = atomic_ts_ns();
        char utc_ts[40];
        utc_now_iso(utc_ts, sizeof(utc_ts));

        t_atual += DT;

        /* 1. Fase real limpa + ruído térmico */
        double ruido = rng_normal(&rng, 0.0, p->ruido_std);
        double phi_sis_limpo = OMEGA_REF * t_atual;

        /* 2. Bit-flip aplicado com probabilidade configurável (+pi) */
        int bit_flip = (rng_uniform01(&rng) < p->prob_bitflip) ? 1 : 0;
        double phi_sis_atacado = phi_sis_limpo + ruido + (M_PI * bit_flip);
        double phi_sis_ruido = phi_sis_limpo + ruido;

        /* 3. Passo da IA Simbiótica SPHY */
        double z_s = 0.0, R_val = 0.0, erro_ctrl = 0.0, erro_bruto = 0.0, u_ctrl = 0.0;
        sphy_step(&agente, phi_sis_atacado, bit_flip, DT,
                  &z_s, &R_val, &erro_ctrl, &erro_bruto, &u_ctrl);

        /* 4. Shot aleatório dessincronizado */
        double phi_rand = rng_uniform01(&rng) * 2.0 * M_PI;
        double z_rand = cos(phi_rand);

        /* 5. Telemetria de silício e heap (zero alocação dinâmica) */
        uint64_t dtsc = rdtsc_end() - t0;
        long heap_delta = (long)((char *)sbrk(0) - (char *)brk_inicio);

        double x_sis = cos(phi_sis_ruido);
        double y_sis = sin(phi_sis_ruido);
        double x_sphy = cos(agente.phi);
        double y_sphy = sin(agente.phi);
        double x_rand = cos(phi_rand);
        double y_rand = sin(phi_rand);

        /* 6. Ledger SHA-256: todos os campos + auditor + timestamp duplo + prev_hash */
        char payload[1024];
        int plen = snprintf(payload, sizeof(payload),
            "%llu|%.8f|%llu|%s|%s|%llu|%d|%zu|%ld|"
            "%.8f|%.8f|%.8f|%d|%.8f|%.8f|%.8f|%.8f|%.8f|%.8f|%.8f|%.8f|%.8f|"
            "%.8f|%.8f|%.8f|%.8f|%.8f|%.8f|%s",
            (unsigned long long)frame, t_atual,
            (unsigned long long)ts_ns, utc_ts, p->auditor_name,
            (unsigned long long)dtsc, zero_heap, static_mem_bytes, heap_delta,
            phi_sis_limpo, phi_sis_atacado, agente.phi,
            bit_flip, ruido, erro_ctrl, erro_ctrl * rad2deg,
            erro_bruto * rad2deg, u_ctrl, z_s, R_val, phi_rand, z_rand,
            x_sis, y_sis, x_sphy, y_sphy, x_rand, y_rand,
            agente.prev_hash);
        if (plen < 0 || (size_t)plen >= sizeof(payload)) {
            snprintf(res->error, sizeof(res->error), "payload do ledger excedeu o buffer.");
            return 0;
        }

        SHA256_CTX ctx;
        uint8_t digest[32];
        sha256_init(&ctx);
        sha256_update(&ctx, (const uint8_t *)payload, (size_t)plen);
        sha256_final(&ctx, digest);
        char new_hash[65];
        bytes_to_hex(digest, new_hash);
        memcpy(agente.prev_hash, new_hash, 65);

        size_t rem = CSV_BUF_CAP - pos;
        int rlen = snprintf(g_csv_buf + pos, rem,
            "%llu,%.8f,%llu,%s,%s,%llu,%d,%zu,%ld,"
            "%.8f,%.8f,%.8f,%d,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,"
            "%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%s\n",
            (unsigned long long)frame, t_atual,
            (unsigned long long)ts_ns, utc_ts, p->auditor_name,
            (unsigned long long)dtsc, zero_heap, static_mem_bytes, heap_delta,
            phi_sis_limpo, phi_sis_atacado, agente.phi,
            bit_flip, ruido, erro_ctrl, erro_ctrl * rad2deg,
            erro_bruto * rad2deg, u_ctrl, z_s, R_val, phi_rand, z_rand,
            x_sis, y_sis, x_sphy, y_sphy, x_rand, y_rand,
            new_hash);
        if (rlen < 0 || (size_t)rlen >= rem) {
            snprintf(res->error, sizeof(res->error), "buffer CSV excedido (limite de segurança).");
            return 0;
        }
        pos += (size_t)rlen;

        tsc_sum += dtsc;
        if (dtsc < tsc_min) tsc_min = dtsc;
        if (dtsc > tsc_max) tsc_max = dtsc;
        R_sum += R_val;
    }

    uint64_t t_wall1 = atomic_ts_ns();
    res->heap_delta_final = (long)((char *)sbrk(0) - (char *)brk_inicio);
    res->wall_s = (double)(t_wall1 - t_wall0) * 1e-9;
    res->sim_duration_s = (double)n_passos * DT;
    res->frames = n_passos;
    res->avg_rdtsc = (double)tsc_sum / (double)n_passos;
    res->tsc_min = tsc_min;
    res->tsc_max = tsc_max;
    res->R_avg = R_sum / (double)n_passos;
    copy_string(res->final_hash, sizeof(res->final_hash), agente.prev_hash);
    res->csv_len = pos;
    res->ok = 1;
    return 1;
}

/* ============================================================================
 * 9. HTTP: RESPOSTAS, CORS, AUTENTICAÇÃO E ROTAS
 * ============================================================================ */
static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static const char *http_reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 414: return "URI Too Long";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

static const char *CORS_BASE =
    "Access-Control-Allow-Origin: *\r\n"
    "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
    "Access-Control-Allow-Headers: Authorization, Content-Type, X-Admin-Key\r\n"
    "Access-Control-Max-Age: 600\r\n";

static const char *EXPOSE_HEADERS =
    "Content-Disposition, X-SPHY-Execution-Time-S, X-SPHY-Avg-RDTSC-Ticks, "
    "X-SPHY-Heap-Delta-Bytes, X-SPHY-Final-SHA256, X-SPHY-Frames, X-SPHY-Auditor, "
    "X-SPHY-UTC-Timestamp, X-SPHY-Zero-Heap, X-SPHY-Token-Scope, "
    "X-SPHY-Token-Client, X-SPHY-Coherence-R-Avg, X-SPHY-Simulated-Duration-S, "
    "X-SPHY-TSC-Min, X-SPHY-TSC-Max";

static void send_error(int fd, int status, const char *code, const char *message) {
    char body[512];
    int blen = snprintf(body, sizeof(body),
                        "{\"status\":\"error\",\"error\":\"%s\",\"message\":\"%s\"}\n",
                        code, message);
    if (blen < 0 || (size_t)blen >= sizeof(body)) blen = 0;
    char hdr[1024];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json; charset=utf-8\r\n"
        "Content-Length: %d\r\n"
        "Cache-Control: no-store\r\n"
        "%s"
        "%s"
        "%s"
        "Connection: close\r\n\r\n",
        status, http_reason(status), blen, CORS_BASE,
        (status == 401) ? "WWW-Authenticate: Bearer realm=\"sphy_v2_baremetal\"\r\n" : "",
        "X-SPHY-Token-Scope: sphy_v2_baremetal\r\n");
    if (hlen < 0 || (size_t)hlen >= sizeof(hdr)) return;
    send_all(fd, hdr, (size_t)hlen);
    if (blen > 0) send_all(fd, body, (size_t)blen);
}

static void send_preflight(int fd) {
    const char *resp =
        "HTTP/1.1 204 No Content\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Authorization, Content-Type, X-Admin-Key\r\n"
        "Access-Control-Max-Age: 600\r\n"
        "Content-Length: 0\r\n"
        "Connection: close\r\n\r\n";
    send_all(fd, resp, strlen(resp));
}

static void send_json_ok(int fd, const char *json) {
    size_t len = strlen(json);
    char hdr[1024];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "%s"
        "%s"
        "Connection: close\r\n\r\n",
        len, CORS_BASE, EXPOSE_HEADERS);
    if (hlen < 0 || (size_t)hlen >= sizeof(hdr)) return;
    send_all(fd, hdr, (size_t)hlen);
    send_all(fd, json, len);
}

static void serve_panel(int fd) {
    int pfd = open(g_panel_path, O_RDONLY);
    if (pfd < 0) {
        send_error(fd, 404, "panel_not_found", "Painel HTML não encontrado no servidor.");
        return;
    }
    ssize_t total = 0;
    while (total < (ssize_t)PANEL_BUF_CAP) {
        ssize_t n = read(pfd, g_panel_buf + total, PANEL_BUF_CAP - (size_t)total);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        total += n;
    }
    close(pfd);
    if (total <= 0) {
        send_error(fd, 500, "panel_read_error", "Falha ao ler o painel HTML.");
        return;
    }
    g_panel_buf[total] = '\0';
    char hdr[1024];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %zd\r\n"
        "Cache-Control: no-cache\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "%s"
        "Connection: close\r\n\r\n",
        total, CORS_BASE);
    if (hlen < 0 || (size_t)hlen >= sizeof(hdr)) return;
    send_all(fd, hdr, (size_t)hlen);
    send_all(fd, g_panel_buf, (size_t)total);
}

static void serve_health(int fd, int port) {
    char body[640];
    snprintf(body, sizeof(body),
        "{\"status\":\"ok\",\"service\":\"sphy_v2_baremetal\","
        "\"scope\":\"%s\",\"port\":%d,\"zero_heap\":true,"
        "\"max_duracao_s\":%.1f,\"max_frames\":%llu,"
        "\"endpoints\":{\"panel\":\"/\",\"generate\":\"/generate\","
        "\"me\":\"/v1/me\",\"health\":\"/health\"},"
        "\"owner\":\"Harpia Quantum Deep Tech - Black Swan Research\"}\n",
        TOKEN_SCOPE, port, MAX_DURACAO_S, (unsigned long long)MAX_FRAMES);
    send_json_ok(fd, body);
}

static void serve_me(int fd, const AuthInfo *auth) {
    char exp_iso[40];
    format_epoch_utc(auth->expires_epoch, exp_iso, sizeof(exp_iso));
    char body[512];
    snprintf(body, sizeof(body),
        "{\"status\":\"ok\",\"scope\":\"%s\",\"client_id\":\"%s\","
        "\"expires_at\":%lld,\"expires_utc\":\"%s\",\"authorized\":true}\n",
        TOKEN_SCOPE, auth->client_id, (long long)auth->expires_epoch, exp_iso);
    send_json_ok(fd, body);
}

/* ============================================================================
 * 9b. ADMINISTRAÇÃO REMOTA DE TOKENS (X-Admin-Key, somente hash SHA-256)
 * ============================================================================ */
static int query_get_value(const char *query, const char *name, char *out, size_t cap) {
    if (!query || !*query) return 0;
    const char *cur = query;
    while (cur && *cur) {
        const char *amp = strchr(cur, '&');
        size_t len = amp ? (size_t)(amp - cur) : strlen(cur);
        if (len > 0 && len <= 1024) {
            char pair[1025];
            memcpy(pair, cur, len);
            pair[len] = '\0';
            char *eq = strchr(pair, '=');
            if (eq) {
                *eq = '\0';
                char key[256];
                if (url_decode(pair, key, sizeof(key)) && strcmp(key, name) == 0) {
                    return url_decode(eq + 1, out, cap);
                }
            }
        }
        if (!amp) break;
        cur = amp + 1;
    }
    return 0;
}

static int admin_get_param(const char *query, const char *json, const char *key,
                           char *out, size_t cap) {
    if (query_get_value(query, key, out, cap)) return 1;
    if (json && json[0]) {
        const char *val = json_find_value(json, key);
        if (val && json_extract_scalar(val, out, cap)) return 1;
    }
    return 0;
}

static int copy_admin_json_body(const char *body, size_t body_len, char *out, size_t cap) {
    out[0] = '\0';
    if (body_len == 0) return 1;
    if (body_len >= cap) return 0;
    memcpy(out, body, body_len);
    out[body_len] = '\0';
    return 1;
}

static void serve_admin_issue(int fd, const char *query, const char *body, size_t body_len) {
    char json[HTTP_BODY_CAP + 1];
    if (!copy_admin_json_body(body, body_len, json, sizeof(json))) {
        send_error(fd, 400, "bad_request", "Corpo JSON muito grande.");
        return;
    }
    char client_id[96];
    if (!admin_get_param(query, json, "client_id", client_id, sizeof(client_id)) ||
        !is_valid_client_id(client_id)) {
        send_error(fd, 400, "invalid_client_id", "client_id inválido (use [A-Za-z0-9_.-], max 64).");
        return;
    }
    int ttl_hours = 24;
    char ttl_str[64];
    if (admin_get_param(query, json, "ttl_hours", ttl_str, sizeof(ttl_str))) {
        uint64_t tv = 0;
        if (!parse_u64_strict(ttl_str, &tv) || tv < 1 || tv > 8760) {
            send_error(fd, 400, "invalid_ttl", "ttl_hours deve estar entre 1 e 8760.");
            return;
        }
        ttl_hours = (int)tv;
    }
    unsigned char raw[32];
    if (!random_bytes(raw, sizeof(raw))) {
        send_error(fd, 500, "rng_error", "Falha ao ler /dev/urandom.");
        return;
    }
    char hex[65];
    bytes_to_hex(raw, hex);
    char token[128];
    snprintf(token, sizeof(token), "%s%s", TOKEN_PREFIX, hex);
    char hash[65];
    sha256_hex_string(token, hash);

    int existed = (access(g_token_file, F_OK) == 0);
    FILE *fp = fopen(g_token_file, "a");
    if (!fp) {
        send_error(fd, 500, "token_file_error", "Não foi possível abrir o registro de tokens.");
        return;
    }
    fchmod(fileno(fp), 0600);
    if (!existed) {
        fprintf(fp, "# SPHY V2 Bare-Metal token registry (scope %s)\n", TOKEN_SCOPE);
        fprintf(fp, "# scope|client_id|token_sha256|created_epoch|expires_epoch|revoked\n");
    }
    int64_t now = (int64_t)time(NULL);
    int64_t expires = now + (int64_t)ttl_hours * 3600;
    fprintf(fp, "%s|%s|%s|%lld|%lld|0\n", TOKEN_SCOPE, client_id, hash,
            (long long)now, (long long)expires);
    fclose(fp);
    token_reload_if_changed();

    char exp_iso[40];
    format_epoch_utc(expires, exp_iso, sizeof(exp_iso));
    char resp[1024];
    snprintf(resp, sizeof(resp),
        "{\"status\":\"ok\",\"scope\":\"%s\",\"client_id\":\"%s\",\"ttl_hours\":%d,"
        "\"created_at\":%lld,\"expires_at\":%lld,\"expires_utc\":\"%s\",\"token\":\"%s\"}\n",
        TOKEN_SCOPE, client_id, ttl_hours, (long long)now, (long long)expires,
        exp_iso, token);
    send_json_ok(fd, resp);
}

static void serve_admin_list(int fd) {
    token_load();
    size_t pos = 0;
    int n = snprintf(g_admin_json, sizeof(g_admin_json),
                     "{\"status\":\"ok\",\"scope\":\"%s\",\"tokens\":[", TOKEN_SCOPE);
    if (n < 0 || (size_t)n >= sizeof(g_admin_json)) {
        send_error(fd, 500, "buffer_error", "Falha ao montar lista de tokens.");
        return;
    }
    pos = (size_t)n;
    for (int i = 0; i < g_token_count; ++i) {
        TokenEntry *e = &g_tokens[i];
        char c_iso[40], e_iso[40], prefix[13];
        format_epoch_utc(e->created_epoch, c_iso, sizeof(c_iso));
        format_epoch_utc(e->expires_epoch, e_iso, sizeof(e_iso));
        copy_string(prefix, sizeof(prefix), e->token_hash_hex);
        size_t rem = sizeof(g_admin_json) - pos;
        int w = snprintf(g_admin_json + pos, rem,
            "%s{\"client_id\":\"%s\",\"created_at\":%lld,\"expires_at\":%lld,"
            "\"created_utc\":\"%s\",\"expires_utc\":\"%s\",\"revoked\":%s,"
            "\"hash_prefix\":\"%s\"}",
            (i > 0) ? "," : "", e->client_id,
            (long long)e->created_epoch, (long long)e->expires_epoch,
            c_iso, e_iso, e->revoked ? "true" : "false", prefix);
        if (w < 0 || (size_t)w >= rem) {
            send_error(fd, 500, "buffer_error", "Lista de tokens excedeu o buffer.");
            return;
        }
        pos += (size_t)w;
    }
    size_t rem = sizeof(g_admin_json) - pos;
    int w = snprintf(g_admin_json + pos, rem, "]}\n");
    if (w < 0 || (size_t)w >= rem) {
        send_error(fd, 500, "buffer_error", "Falha ao finalizar lista de tokens.");
        return;
    }
    send_json_ok(fd, g_admin_json);
}

static void serve_admin_revoke(int fd, const char *query, const char *body, size_t body_len) {
    char json[HTTP_BODY_CAP + 1];
    if (!copy_admin_json_body(body, body_len, json, sizeof(json))) {
        send_error(fd, 400, "bad_request", "Corpo JSON muito grande.");
        return;
    }
    char client_id[96] = {0};
    char token_arg[256] = {0};
    int has_client = admin_get_param(query, json, "client_id", client_id, sizeof(client_id));
    int has_token = admin_get_param(query, json, "token", token_arg, sizeof(token_arg));
    if (!has_client && !has_token) {
        send_error(fd, 400, "invalid_parameters", "Informe client_id ou token para revogar.");
        return;
    }
    if (has_client && !is_valid_client_id(client_id)) {
        send_error(fd, 400, "invalid_client_id", "client_id inválido.");
        return;
    }
    int changed = 0;
    char err[256] = {0};
    if (!revoke_tokens_internal(has_client ? client_id : NULL,
                                has_token ? token_arg : NULL,
                                &changed, err, sizeof(err))) {
        send_error(fd, 500, "revoke_error", err[0] ? err : "Falha ao revogar tokens.");
        return;
    }
    token_reload_if_changed();
    char resp[256];
    snprintf(resp, sizeof(resp),
             "{\"status\":\"ok\",\"scope\":\"%s\",\"revoked\":%d}\n",
             TOKEN_SCOPE, changed);
    send_json_ok(fd, resp);
}

static void sanitize_filename_part(const char *in, char *out, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; ++i) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.') out[j++] = (char)c;
        else if (c == ' ') out[j++] = '_';
    }
    out[j] = '\0';
    if (j == 0) copy_string(out, cap, "auditor");
}

static void send_csv_response(int fd, const SimParams *p, const RunResult *res,
                              const AuthInfo *auth) {
    char file_auditor[96];
    sanitize_filename_part(p->auditor_name, file_auditor, sizeof(file_auditor));
    char stamp[32];
    size_t sl = 0;
    for (size_t i = 0; res->run_utc[i] && sl + 1 < sizeof(stamp); ++i) {
        char c = res->run_utc[i];
        if (isalnum((unsigned char)c)) stamp[sl++] = c;
    }
    stamp[sl] = '\0';
    char filename[256];
    snprintf(filename, sizeof(filename), "dataset_sphy_v2_%s_%s.csv", file_auditor, stamp);

    char hdr[3072];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/csv; charset=utf-8\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "%s"
        "Access-Control-Expose-Headers: %s\r\n"
        "X-SPHY-Execution-Time-S: %.9f\r\n"
        "X-SPHY-Avg-RDTSC-Ticks: %.2f\r\n"
        "X-SPHY-Heap-Delta-Bytes: %ld\r\n"
        "X-SPHY-Final-SHA256: %s\r\n"
        "X-SPHY-Frames: %llu\r\n"
        "X-SPHY-Auditor: %s\r\n"
        "X-SPHY-UTC-Timestamp: %s\r\n"
        "X-SPHY-Zero-Heap: 1\r\n"
        "X-SPHY-Token-Scope: %s\r\n"
        "X-SPHY-Token-Client: %s\r\n"
        "X-SPHY-Coherence-R-Avg: %.8f\r\n"
        "X-SPHY-Simulated-Duration-S: %.8f\r\n"
        "X-SPHY-TSC-Min: %llu\r\n"
        "X-SPHY-TSC-Max: %llu\r\n"
        "Connection: close\r\n\r\n",
        filename, res->csv_len, CORS_BASE, EXPOSE_HEADERS,
        res->wall_s, res->avg_rdtsc, res->heap_delta_final, res->final_hash,
        (unsigned long long)res->frames, p->auditor_name, res->run_utc,
        TOKEN_SCOPE, auth->client_id, res->R_avg, res->sim_duration_s,
        (unsigned long long)res->tsc_min, (unsigned long long)res->tsc_max);
    if (hlen < 0 || (size_t)hlen >= sizeof(hdr)) {
        send_error(fd, 500, "header_buffer_overflow", "Falha ao montar cabeçalhos HTTP.");
        return;
    }
    send_all(fd, hdr, (size_t)hlen);
    send_all(fd, g_csv_buf, res->csv_len);
}

/* ============================================================================
 * 10. PARSER HTTP E DESPACHO
 * ============================================================================ */
static const char *find_bytes(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (needle_len == 0 || hay_len < needle_len) return NULL;
    for (size_t i = 0; i + needle_len <= hay_len; ++i) {
        if (memcmp(hay + i, needle, needle_len) == 0) return hay + i;
    }
    return NULL;
}

static int ascii_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

static void copy_trimmed(const char *src, size_t len, char *dst, size_t cap) {
    while (len > 0 && (*src == ' ' || *src == '\t')) { src++; len--; }
    while (len > 0 && (src[len-1] == ' ' || src[len-1] == '\t' || src[len-1] == '\r')) len--;
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

typedef struct {
    char method[16];
    char target[2048];
    char auth_header[512];
    char admin_header[512];
    size_t content_length;
    int header_end;
    int has_auth;
    int has_admin;
    int chunked;
} HttpRequest;

static int parse_http_headers(const char *buf, size_t header_len, HttpRequest *req) {
    /* primeira linha */
    const char *line_end = find_bytes(buf, header_len, "\r\n", 2);
    if (!line_end) return 0;
    size_t first_len = (size_t)(line_end - buf);
    if (first_len >= 4096) return 0;

    /* method / target / version */
    const char *p = buf;
    const char *sp1 = memchr(p, ' ', first_len);
    if (!sp1) return 0;
    size_t mlen = (size_t)(sp1 - p);
    if (mlen == 0 || mlen >= sizeof(req->method)) return 0;
    memcpy(req->method, p, mlen);
    req->method[mlen] = '\0';

    const char *tstart = sp1 + 1;
    const char *sp2 = memchr(tstart, ' ', (size_t)((buf + first_len) - tstart));
    if (!sp2) return 0;
    size_t tlen = (size_t)(sp2 - tstart);
    if (tlen == 0 || tlen >= sizeof(req->target)) return 0;
    memcpy(req->target, tstart, tlen);
    req->target[tlen] = '\0';

    /* headers */
    const char *cur = line_end + 2;
    const char *end = buf + header_len - 2;  /* aponta para o \r\n final antes da linha vazia */
    while (cur < end) {
        const char *eol = find_bytes(cur, (size_t)(end - cur), "\r\n", 2);
        const char *lend = eol ? eol : end;
        size_t llen = (size_t)(lend - cur);

        if (llen >= 14 && ascii_strncasecmp(cur, "Authorization:", 14) == 0) {
            copy_trimmed(cur + 14, llen - 14, req->auth_header, sizeof(req->auth_header));
            req->has_auth = 1;
        } else if (llen >= 12 && ascii_strncasecmp(cur, "X-Admin-Key:", 12) == 0) {
            copy_trimmed(cur + 12, llen - 12, req->admin_header, sizeof(req->admin_header));
            req->has_admin = 1;
        } else if (llen >= 15 && ascii_strncasecmp(cur, "Content-Length:", 15) == 0) {
            char val[64];
            copy_trimmed(cur + 15, llen - 15, val, sizeof(val));
            uint64_t cl = 0;
            if (!parse_u64_strict(val, &cl) || cl > (uint64_t)HTTP_BODY_CAP) return 0;
            req->content_length = (size_t)cl;
        } else if (llen >= 18 && ascii_strncasecmp(cur, "Transfer-Encoding:", 18) == 0) {
            char val[128];
            copy_trimmed(cur + 18, llen - 18, val, sizeof(val));
            if (strcasestr(val, "chunked")) req->chunked = 1;
        }
        if (!eol) break;
        cur = eol + 2;
    }
    if (req->chunked) return 0;
    return 1;
}

static int extract_bearer(const char *auth_header, char *out, size_t cap) {
    if (!auth_header || !*auth_header) return 0;
    const char *p = auth_header;
    while (*p == ' ' || *p == '\t') p++;
    if (ascii_strncasecmp(p, "Bearer", 6) != 0) return 0;
    p += 6;
    if (*p != ' ' && *p != '\t') return 0;
    while (*p == ' ' || *p == '\t') p++;
    size_t len = strlen(p);
    while (len > 0 && (p[len-1] == ' ' || p[len-1] == '\t')) len--;
    if (len == 0 || len >= cap) return 0;
    memcpy(out, p, len);
    out[len] = '\0';
    return 1;
}

static int is_generate_path(const char *path) {
    return strcmp(path, "/generate") == 0 ||
           strcmp(path, "/v1/generate") == 0 ||
           strcmp(path, "/simulate") == 0 ||
           strcmp(path, "/v1/simulate") == 0 ||
           strcmp(path, "/api/generate") == 0;
}

static int is_panel_path(const char *path) {
    return strcmp(path, "/") == 0 ||
           strcmp(path, "/panel") == 0 ||
           strcmp(path, "/panel.html") == 0 ||
           strcmp(path, "/sphy_v2_baremetal_panel.html") == 0;
}

static void handle_client(int fd, int port) {
    size_t total = 0;
    int header_end = -1;
    const char *marker = NULL;

    while (total < HTTP_REQ_CAP) {
        ssize_t n = recv(fd, g_req_buf + total, HTTP_REQ_CAP - total, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (n == 0) break;
        total += (size_t)n;
        g_req_buf[total] = '\0';
        marker = find_bytes(g_req_buf, total, "\r\n\r\n", 4);
        if (marker) {
            header_end = (int)(marker - g_req_buf);
            break;
        }
    }
    if (!marker) {
        send_error(fd, 400, "bad_request", "Requisição HTTP inválida ou cabeçalho muito grande.");
        return;
    }
    size_t header_len = (size_t)header_end + 4;

    HttpRequest req;
    memset(&req, 0, sizeof(req));
    req.header_end = header_end;
    if (!parse_http_headers(g_req_buf, header_len, &req)) {
        if (strcasestr(g_req_buf, "chunked") || strcasestr(g_req_buf, "Content-Length:")) {
            send_error(fd, 400, "bad_request", "Cabeçalho HTTP inválido ou Content-Length acima do limite.");
        } else {
            send_error(fd, 400, "bad_request", "Linha de requisição ou cabeçalhos inválidos.");
        }
        return;
    }
    if (req.target[0] == '\0') {
        send_error(fd, 400, "bad_request", "Target HTTP vazio.");
        return;
    }

    /* Ler corpo conforme Content-Length */
    size_t need = header_len + req.content_length;
    if (need > HTTP_REQ_CAP) {
        send_error(fd, 413, "payload_too_large", "Corpo da requisição excede o limite permitido.");
        return;
    }
    while (total < need) {
        ssize_t n = recv(fd, g_req_buf + total, HTTP_REQ_CAP - total, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            send_error(fd, 400, "bad_request", "Falha ao ler o corpo da requisição.");
            return;
        }
        if (n == 0) break;
        total += (size_t)n;
    }
    g_req_buf[total] = '\0';
    if (total < need) {
        send_error(fd, 400, "bad_request", "Corpo da requisição incompleto.");
        return;
    }

    char path[2048];
    char *query = NULL;
    copy_string(path, sizeof(path), req.target);
    char *qmark = strchr(path, '?');
    if (qmark) {
        *qmark = '\0';
        query = qmark + 1;
    }
    const char *body = g_req_buf + header_len;
    size_t body_len = req.content_length;

    if (strcmp(req.method, "OPTIONS") == 0) {
        send_preflight(fd);
        return;
    }

    if (strcmp(req.method, "GET") == 0 && is_panel_path(path)) {
        serve_panel(fd);
        return;
    }
    if (strcmp(req.method, "GET") == 0 &&
        (strcmp(path, "/health") == 0 || strcmp(path, "/api/health") == 0)) {
        serve_health(fd, port);
        return;
    }

    int is_admin_issue = (strcmp(path, "/admin/issue") == 0);
    int is_admin_list = (strcmp(path, "/admin/list") == 0);
    int is_admin_revoke = (strcmp(path, "/admin/revoke") == 0);
    if (is_admin_issue || is_admin_list || is_admin_revoke) {
        if (!req.has_admin || !authenticate_admin(req.admin_header)) {
            send_error(fd, 401, "unauthorized_admin", "Chave administrativa ausente ou inválida.");
            return;
        }
        if (is_admin_issue) {
            if (strcmp(req.method, "POST") != 0) {
                send_error(fd, 405, "method_not_allowed", "Use POST em /admin/issue.");
                return;
            }
            serve_admin_issue(fd, query, body, body_len);
            return;
        }
        if (is_admin_list) {
            if (strcmp(req.method, "GET") != 0 && strcmp(req.method, "POST") != 0) {
                send_error(fd, 405, "method_not_allowed", "Use GET ou POST em /admin/list.");
                return;
            }
            serve_admin_list(fd);
            return;
        }
        if (strcmp(req.method, "POST") != 0) {
            send_error(fd, 405, "method_not_allowed", "Use POST em /admin/revoke.");
            return;
        }
        serve_admin_revoke(fd, query, body, body_len);
        return;
    }

    int need_auth = 0;
    int is_generate = is_generate_path(path);
    int is_me = (strcmp(path, "/v1/me") == 0 || strcmp(path, "/whoami") == 0);
    if (is_generate || is_me) {
        need_auth = 1;
    } else {
        if (strcmp(req.method, "POST") == 0 && strcmp(path, "/generate") == 0) need_auth = 1;
        send_error(fd, 404, "not_found", "Rota não encontrada.");
        return;
    }

    char bearer[257];
    AuthInfo auth;
    memset(&auth, 0, sizeof(auth));
    if (need_auth) {
        if (!extract_bearer(req.auth_header, bearer, sizeof(bearer)) ||
            !authenticate_bearer(bearer, &auth)) {
            send_error(fd, 401, "unauthorized",
                       "Token Bearer ausente, inválido, expirado ou revogado para o escopo sphy_v2_baremetal.");
            return;
        }
    }

    if (is_me) {
        if (strcmp(req.method, "GET") != 0) {
            send_error(fd, 405, "method_not_allowed", "Use GET em /v1/me.");
            return;
        }
        serve_me(fd, &auth);
        return;
    }

    if (is_generate) {
        if (strcmp(req.method, "GET") != 0 && strcmp(req.method, "POST") != 0) {
            send_error(fd, 405, "method_not_allowed", "Use GET ou POST em /generate.");
            return;
        }
        SimParams params;
        params_init(&params);
        char err[256] = {0};
        int ok = 1;
        if (query && *query) ok = parse_query_params(query, &params, err, sizeof(err));
        if (ok && strcmp(req.method, "POST") == 0 && body_len > 0) {
            ok = parse_json_params(body, body_len, &params, err, sizeof(err));
        }
        if (ok && params.auditor_name[0] == '\0') {
            ok = 0;
            snprintf(err, sizeof(err), "auditor_name é obrigatório (letras/números/espaço/._-).");
        }
        if (!ok) {
            send_error(fd, 400, "invalid_parameters", err[0] ? err : "Parâmetros inválidos.");
            return;
        }

        RunResult result;
        if (!run_simulation(&params, &result)) {
            send_error(fd, 500, "execution_failed", result.error[0] ? result.error : "Falha na execução.");
            return;
        }
        send_csv_response(fd, &params, &result, &auth);
        fprintf(stderr,
                "[exec] client=%s auditor=\"%s\" frames=%llu sim_s=%.2f wall_s=%.6f "
                "avg_tsc=%.2f heap_delta=%ld sha256=%s\n",
                auth.client_id, params.auditor_name,
                (unsigned long long)result.frames, result.sim_duration_s,
                result.wall_s, result.avg_rdtsc, result.heap_delta_final,
                result.final_hash);
        return;
    }
}

/* ============================================================================
 * 11. CONFIGURAÇÃO / CLI / MAIN
 * ============================================================================ */
typedef enum {
    MODE_SERVER = 0,
    MODE_ISSUE_TOKEN,
    MODE_LIST_TOKENS,
    MODE_REVOKE_CLIENT,
    MODE_REVOKE_TOKEN
} RunMode;

typedef struct {
    RunMode mode;
    char host[64];
    int port;
    char token_file[TOKEN_FILE_CAP];
    char admin_key_file[TOKEN_FILE_CAP];
    char panel_path[PANEL_PATH_CAP];
    char client_id[96];
    char token_arg[256];
    int ttl_hours;
} Options;

static void print_usage(const char *prog) {
    printf("SPHY V2 Bare-Metal API Server (C99, zero-heap engine, port 9012)\n"
           "Uso servidor:\n"
           "  %s [--host 0.0.0.0] [--port 9012] [--token-file ARQ] [--panel HTML]\n"
           "Administração de tokens (escopo %s):\n"
           "  %s --issue-token --client-id ID [--ttl-hours 24] [--token-file ARQ]\n"
           "  %s --list-tokens [--token-file ARQ]\n"
           "  %s --revoke-client --client-id ID [--token-file ARQ]\n"
           "  %s --revoke-token --token TOKEN [--token-file ARQ]\n"
           "Variáveis de ambiente:\n"
           "  SPHY_V2_BAREMETAL_HOST / SPHY_V2_BAREMETAL_PORT\n"
           "  SPHY_V2_BAREMETAL_TOKEN_FILE / SPHY_V2_BAREMETAL_PANEL\n",
           prog, TOKEN_SCOPE, prog, prog, prog, prog);
}

static int parse_args(int argc, char **argv, Options *o) {
    memset(o, 0, sizeof(*o));
    o->mode = MODE_SERVER;
    o->port = SERVER_DEFAULT_PORT;
    o->ttl_hours = 24;
    copy_string(o->host, sizeof(o->host), SERVER_DEFAULT_HOST);
    copy_string(o->token_file, sizeof(o->token_file), "sphy_v2_baremetal_tokens.tsv");
    copy_string(o->admin_key_file, sizeof(o->admin_key_file), "/var/lib/sphy/sphy_v2_baremetal_admin.sha256");
    copy_string(o->panel_path, sizeof(o->panel_path), "sphy_v2_baremetal_panel.html");

    const char *env;
    if ((env = getenv("SPHY_V2_BAREMETAL_HOST")) && *env)
        copy_string(o->host, sizeof(o->host), env);
    if ((env = getenv("SPHY_V2_BAREMETAL_PORT")) && *env) {
        long p = strtol(env, NULL, 10);
        if (p >= 1 && p <= 65535) o->port = (int)p;
    }
    if ((env = getenv("SPHY_V2_BAREMETAL_TOKEN_FILE")) && *env)
        copy_string(o->token_file, sizeof(o->token_file), env);
    if ((env = getenv("SPHY_V2_BAREMETAL_ADMIN_KEY_FILE")) && *env)
        copy_string(o->admin_key_file, sizeof(o->admin_key_file), env);
    if ((env = getenv("SPHY_V2_BAREMETAL_PANEL")) && *env)
        copy_string(o->panel_path, sizeof(o->panel_path), env);

    int action_count = 0;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_usage(argv[0]);
            return 2;
        } else if (strcmp(a, "--host") == 0 && i + 1 < argc) {
            copy_string(o->host, sizeof(o->host), argv[++i]);
        } else if (strcmp(a, "--port") == 0 && i + 1 < argc) {
            char *end = NULL;
            long p = strtol(argv[++i], &end, 10);
            if (!end || *end || p < 1 || p > 65535) {
                fprintf(stderr, "[ERROR] porta inválida.\n");
                return 0;
            }
            o->port = (int)p;
        } else if (strcmp(a, "--token-file") == 0 && i + 1 < argc) {
            copy_string(o->token_file, sizeof(o->token_file), argv[++i]);
        } else if (strcmp(a, "--admin-key-file") == 0 && i + 1 < argc) {
            copy_string(o->admin_key_file, sizeof(o->admin_key_file), argv[++i]);
        } else if (strcmp(a, "--panel") == 0 && i + 1 < argc) {
            copy_string(o->panel_path, sizeof(o->panel_path), argv[++i]);
        } else if (strcmp(a, "--client-id") == 0 && i + 1 < argc) {
            copy_string(o->client_id, sizeof(o->client_id), argv[++i]);
        } else if (strcmp(a, "--token") == 0 && i + 1 < argc) {
            copy_string(o->token_arg, sizeof(o->token_arg), argv[++i]);
        } else if (strcmp(a, "--ttl-hours") == 0 && i + 1 < argc) {
            char *end = NULL;
            long h = strtol(argv[++i], &end, 10);
            if (!end || *end || h < 1 || h > 8760) {
                fprintf(stderr, "[ERROR] ttl-hours deve estar entre 1 e 8760.\n");
                return 0;
            }
            o->ttl_hours = (int)h;
        } else if (strcmp(a, "--issue-token") == 0) {
            o->mode = MODE_ISSUE_TOKEN;
            action_count++;
        } else if (strcmp(a, "--list-tokens") == 0) {
            o->mode = MODE_LIST_TOKENS;
            action_count++;
        } else if (strcmp(a, "--revoke-client") == 0) {
            o->mode = MODE_REVOKE_CLIENT;
            action_count++;
        } else if (strcmp(a, "--revoke-token") == 0) {
            o->mode = MODE_REVOKE_TOKEN;
            action_count++;
        } else {
            fprintf(stderr, "[ERROR] argumento desconhecido ou incompleto: %s\n", a);
            return 0;
        }
    }
    if (action_count > 1) {
        fprintf(stderr, "[ERROR] informe apenas uma ação de token.\n");
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    Options opt;
    int parsed = parse_args(argc, argv, &opt);
    if (parsed == 0) return 1;
    if (parsed == 2) return 0;

    copy_string(g_token_file, sizeof(g_token_file), opt.token_file);
    copy_string(g_admin_key_file, sizeof(g_admin_key_file), opt.admin_key_file);
    copy_string(g_panel_path, sizeof(g_panel_path), opt.panel_path);

    if (opt.mode == MODE_ISSUE_TOKEN) {
        if (opt.client_id[0] == '\0') {
            fprintf(stderr, "[ERROR] --client-id é obrigatório com --issue-token.\n");
            return 1;
        }
        return cli_issue_token(opt.client_id, opt.ttl_hours);
    }
    if (opt.mode == MODE_LIST_TOKENS) return cli_list_tokens();
    if (opt.mode == MODE_REVOKE_CLIENT) {
        if (opt.client_id[0] == '\0') {
            fprintf(stderr, "[ERROR] --client-id é obrigatório com --revoke-client.\n");
            return 1;
        }
        return cli_revoke(opt.client_id, NULL);
    }
    if (opt.mode == MODE_REVOKE_TOKEN) {
        if (opt.token_arg[0] == '\0') {
            fprintf(stderr, "[ERROR] --token é obrigatório com --revoke-token.\n");
            return 1;
        }
        return cli_revoke(NULL, opt.token_arg);
    }

    /* Fixação de core e travamento de páginas (best-effort, como no motor original) */
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    if (ncpu > 0) CPU_SET(0 % ncpu, &cpuset);
    if (sched_setaffinity(0, sizeof(cpuset), &cpuset) != 0) {
        fprintf(stderr, "[warn] sched_setaffinity falhou: %s\n", strerror(errno));
    }
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        fprintf(stderr, "[warn] mlockall falhou (seguindo sem travar páginas): %s\n", strerror(errno));
    }

    signal(SIGPIPE, SIG_IGN);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        perror("socket");
        return 1;
    }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)opt.port);
    if (inet_pton(AF_INET, opt.host, &addr.sin_addr) != 1) {
        fprintf(stderr, "[ERROR] host inválido: %s\n", opt.host);
        close(srv);
        return 1;
    }
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(srv);
        return 1;
    }
    if (listen(srv, 64) != 0) {
        perror("listen");
        close(srv);
        return 1;
    }

    token_reload_if_changed();  /* carrega e registra mtime inicial */
    fprintf(stderr,
            "SPHY V2 bare-metal API listening on http://%s:%d "
            "(scope=%s, token_file=%s, panel=%s, zero_heap_engine=1)\n",
            opt.host, opt.port, TOKEN_SCOPE, g_token_file, g_panel_path);
    fflush(stderr);

    for (;;) {
        struct sockaddr_in cli;
        socklen_t clilen = sizeof(cli);
        int cfd = accept(srv, (struct sockaddr *)&cli, &clilen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            if (errno == EMFILE || errno == ENFILE) {
                usleep(100000);
                continue;
            }
            continue;
        }
        struct timeval rtv = { .tv_sec = 10, .tv_usec = 0 };
        struct timeval stv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
        handle_client(cfd, opt.port);
        close(cfd);
    }
    close(srv);
    return 0;
}
