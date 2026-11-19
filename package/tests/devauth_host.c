// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests of the RPMB listener dispatcher (package/ShengRpmb.h). The fake storage records every transfer's direction, frame count
// and first byte, hands out recognizable data, and can be told to fail the Nth transfer.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ShengRpmb.h"

static unsigned checks;
#define CHECK(x) do {if (!(x)) {fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1);} ++checks;} while (0)

static uint32_t get32(const uint8_t *p, uint32_t off) {uint32_t v; memcpy(&v, p + off, 4); return v;}
static void put32(uint8_t *p, uint32_t off, uint32_t v) {memcpy(p + off, &v, 4);}

struct xfer {int to_device; uint32_t frames; uint8_t first, last2[2]; int zero510;};
struct fake {
    uint32_t sectors, rel;
    int info_fails;
    unsigned fail_at;        /* 1-based transfer number that fails, 0 never */
    struct xfer log[64];
    unsigned n;
    uint8_t next_in;         /* first byte of the next SPI frame, incremented per frame */
};

static int fake_info(void *ctx, uint32_t *sectors, uint32_t *rel)
{
    struct fake *f = ctx;
    if (f->info_fails) return -5;
    *sectors = f->sectors;
    *rel = f->rel;
    return 0;
}

static int fake_transfer(void *ctx, int to_device, void *buf, uint32_t frames)
{
    struct fake *f = ctx;
    CHECK(f->n < 64);
    uint8_t *b = buf;
    struct xfer *x = &f->log[f->n++];
    x->to_device = to_device;
    x->frames = frames;
    x->first = b[0];
    x->last2[0] = b[510];
    x->last2[1] = b[511];
    x->zero510 = 1;
    for (unsigned i = 0; i < 510; ++i) if (b[i]) x->zero510 = 0;
    if (f->fail_at && f->n == f->fail_at) return -5;
    if (!to_device) for (uint32_t i = 0; i < frames; ++i) {memset(b + i * 512, 0, 512); b[i * 512] = f->next_in++;}
    return 0;
}

static struct sheng_rpmb_storage storage(struct fake *f) {return (struct sheng_rpmb_storage){f, fake_info, fake_transfer};}
static void fake_init(struct fake *f) {memset(f, 0, sizeof *f); f->sectors = 4096; f->rel = 2; f->next_in = 0x40;}

static uint8_t buf[SHENG_RPMB_BUF_LEN];

static void init_v1_v2(void)
{
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0xee, sizeof buf);
    put32(buf, 0, 0x101); put32(buf, 4, 1);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(get32(buf, 0) == 0x101 && get32(buf, 4) == 1 && get32(buf, 8) == 0 && get32(buf, 12) == 4096 && get32(buf, 16) == 2);
    CHECK(buf[20] == 0xee);   /* v1 response is exactly 20 bytes */
    memset(buf, 0xee, sizeof buf);
    put32(buf, 0, 0x101); put32(buf, 4, 2);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(get32(buf, 4) == 2 && get32(buf, 8) == 0 && get32(buf, 12) == 4096 && get32(buf, 16) == 2 && get32(buf, 20) == 9);
    CHECK(get32(buf, 24) == 0 && get32(buf, 36) == 0 && buf[40] == 0xee);
    CHECK(s.inits == 2 && s.errors == 0 && s.last_cmd == 0x101 && s.last_status == 0);
    f.info_fails = 1;
    put32(buf, 0, 0x101); put32(buf, 4, 2);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK((int32_t)get32(buf, 8) == -1 && get32(buf, 12) == 0 && get32(buf, 16) == 0);
    CHECK(get32(buf, 20) == 0x7fffffffu);
    CHECK(s.inits == 3 && s.errors == 1 && s.last_status == -1);
    f.info_fails = 0;
    memset(buf, 0xee, sizeof buf);
    put32(buf, 0, 0x101); put32(buf, 4, 0);   /* version 0 is refused with a v1-shaped response */
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(get32(buf, 4) == 1 && (int32_t)get32(buf, 8) == -1 && get32(buf, 12) == 0 && buf[20] == 0xee);
    CHECK(s.errors == 2 && f.n == 0);
}

static void read_req(uint8_t *b, uint32_t num, uint32_t off, uint32_t rel)
{
    memset(b, 0, 24);
    put32(b, 0, 0x102); put32(b, 4, num); put32(b, 8, 0); put32(b, 12, off); put32(b, 16, 1); put32(b, 20, rel);
}

static void read_in_batches(void)
{
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    read_req(buf, 5, 1024, 2);
    for (unsigned i = 0; i < 3; ++i) buf[1024 + i * 512] = (uint8_t)(0x10 + i);   /* one request frame per batch */
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(f.n == 6);
    static const uint32_t spi[3] = {2, 2, 1};
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(f.log[2 * i].to_device == 1 && f.log[2 * i].frames == 1 && f.log[2 * i].first == 0x10 + i);
        CHECK(f.log[2 * i + 1].to_device == 0 && f.log[2 * i + 1].frames == spi[i]);
    }
    CHECK(get32(buf, 0) == 0x102 && get32(buf, 4) == 0 && get32(buf, 8) == 5 * 512 && get32(buf, 12) == 20 && get32(buf, 16) == 1);
    for (unsigned i = 0; i < 5; ++i) CHECK(buf[20 + i * 512] == 0x40 + i);
    CHECK(s.reads == 1 && s.errors == 0 && s.last_cmd == 0x102);
}

static void read_overlapping_request(void)
{
    /* The request frames sit inside the response data region; later batches' frames must survive the earlier responses. */
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    read_req(buf, 4, 24, 2);
    buf[24] = 0x21; buf[24 + 512] = 0x22;
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(f.n == 4 && f.log[0].first == 0x21 && f.log[2].first == 0x22);
    CHECK(get32(buf, 4) == 0 && get32(buf, 8) == 4 * 512);
    for (unsigned i = 0; i < 4; ++i) CHECK(buf[20 + i * 512] == 0x40 + i);
    /* A single batch needs no cache: the SPO is done before the SPI overwrites its frame. */
    fake_init(&f);
    memset(buf, 0, sizeof buf);
    read_req(buf, 2, 24, 2);
    buf[24] = 0x23;
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(f.n == 2 && f.log[0].first == 0x23 && f.log[1].frames == 2);
    CHECK(get32(buf, 4) == 0 && get32(buf, 8) == 2 * 512 && buf[20] == 0x40 && buf[20 + 512] == 0x41);
}

static void read_full_buffer(void)
{
    /* The largest in-bounds read: 39 sectors, 20 batches, request frames overlapping the response area. */
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    read_req(buf, 39, 24, 2);
    for (unsigned i = 0; i < 20; ++i) buf[24 + i * 512] = (uint8_t)(0x80 + i);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(f.n == 40 && s.errors == 0);
    unsigned done = 0;
    for (unsigned i = 0; i < 20; ++i) {
        uint32_t n = i < 19 ? 2 : 1;
        CHECK(f.log[2 * i].to_device == 1 && f.log[2 * i].frames == 1 && f.log[2 * i].first == 0x80 + i);
        CHECK(f.log[2 * i + 1].to_device == 0 && f.log[2 * i + 1].frames == n);
        done += n;
    }
    CHECK(done == 39 && get32(buf, 4) == 0 && get32(buf, 8) == 39 * 512 && get32(buf, 12) == 20);
    for (unsigned i = 0; i < 39; ++i) CHECK(buf[20 + i * 512] == 0x40 + i);
}

static void write_in_batches(void)
{
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    put32(buf, 0, 0x103); put32(buf, 4, 3); put32(buf, 8, 3 * 512); put32(buf, 12, 2048); put32(buf, 16, 1); put32(buf, 20, 2);
    buf[2048] = 0x31; buf[2048 + 2 * 512] = 0x32;
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(f.n == 6);
    static const uint32_t spo[2] = {2, 1};
    for (unsigned i = 0; i < 2; ++i) {
        struct xfer *x = &f.log[3 * i];
        CHECK(x[0].to_device == 1 && x[0].frames == spo[i] && x[0].first == 0x31 + i);
        CHECK(x[1].to_device == 1 && x[1].frames == 1 && x[1].first == 0 && x[1].zero510 && x[1].last2[0] == 0x00 && x[1].last2[1] == 0x05);
        CHECK(x[2].to_device == 0 && x[2].frames == 1);
    }
    CHECK(get32(buf, 0) == 0x103 && get32(buf, 4) == 0 && get32(buf, 8) == 512 && get32(buf, 12) == 20 && get32(buf, 16) == 1);
    CHECK(buf[20] == 0x41);   /* the second (last) result frame */
    CHECK(s.writes == 1 && s.errors == 0);
}

static void partition(void)
{
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    put32(buf, 0, 0x104); put32(buf, 4, 0x100); put32(buf, 8, 0);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK(get32(buf, 0) == 0x104 && (int32_t)get32(buf, 4) == -1 && get32(buf, 8) == 0 && get32(buf, 12) == 16);
    CHECK(s.partitions == 1 && f.n == 0);
}

static void oversized_refused(void)
{
    struct fake f; fake_init(&f);
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    /* read: offset out of range, offset+batches overflow u32, too many sectors, zero sectors */
    static const uint32_t rd[][2] = {{4, 20040}, {4, 0xfffffe00u}, {80, 24}, {0, 24}, {4, 23}};
    for (unsigned i = 0; i < sizeof rd / sizeof rd[0]; ++i) {
        memset(buf, 0, sizeof buf);
        read_req(buf, rd[i][0], rd[i][1], 2);
        CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
        CHECK((int32_t)get32(buf, 4) == -1 && get32(buf, 8) == 0);
    }
    /* write: same, plus rel_wr_count 0 and above the device's */
    static const uint32_t wr[][3] = {{3, 20040, 2}, {3, 0xfffffe00u, 2}, {0xffffffffu, 24, 2}, {0, 24, 2}, {3, 24, 0}, {3, 24, 3}, {39, 4096, 2}, {3, 23, 2}};
    for (unsigned i = 0; i < sizeof wr / sizeof wr[0]; ++i) {
        memset(buf, 0, sizeof buf);
        put32(buf, 0, 0x103); put32(buf, 4, wr[i][0]); put32(buf, 12, wr[i][1]); put32(buf, 20, wr[i][2]);
        CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
        CHECK((int32_t)get32(buf, 4) == -1);
    }
    CHECK(f.n == 0);
    CHECK(s.errors == 5 + 8);
    /* a buffer shorter than TZ_MAX_BUF_LEN, an unknown command */
    put32(buf, 0, 0x101); put32(buf, 4, 1);
    CHECK(sheng_rpmb_dispatch(&st, buf, SHENG_RPMB_BUF_LEN - 1, &s) == -1);
    put32(buf, 0, 0x105);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == -1);
    CHECK(f.n == 0 && s.inits == 0 && s.last_status == -1);
}

static void storage_failure_is_status(void)
{
    struct fake f; fake_init(&f);
    f.fail_at = 4;           /* the SPI of the second read batch */
    struct sheng_rpmb_storage st = storage(&f);
    struct sheng_rpmb_stats s = {0};
    memset(buf, 0, sizeof buf);
    read_req(buf, 5, 1024, 2);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK((int32_t)get32(buf, 4) != 0 && get32(buf, 8) == 0 && f.n == 4);
    CHECK(s.errors == 1 && s.last_status != 0);
    fake_init(&f); f.fail_at = 5;   /* the result SPI of the second write batch */
    memset(buf, 0, sizeof buf);
    put32(buf, 0, 0x103); put32(buf, 4, 3); put32(buf, 12, 2048); put32(buf, 20, 2);
    CHECK(sheng_rpmb_dispatch(&st, buf, sizeof buf, &s) == 0);
    CHECK((int32_t)get32(buf, 4) != 0 && f.n == 5 && s.errors == 2);
}

int main(void)
{
    init_v1_v2();
    read_in_batches();
    read_overlapping_request();
    read_full_buffer();
    write_in_batches();
    partition();
    oversized_refused();
    storage_failure_is_status();
    printf("%u checks\n", checks);
    return 0;
}
