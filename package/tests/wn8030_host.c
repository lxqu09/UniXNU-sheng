// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests of the WN8030 keyboard controller codec (package/Wn8030.c). With a firmware path argument, the image's header and data
// commands are also printed as hex lines for scripts/check-wn8030-host.py to compare with its own encoding.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../Wn8030.h"

static unsigned checks;
#define CHECK(x) do {if (!(x)) {fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1);} ++checks;} while (0)

static void hex(const char *tag, const uint8_t *p, uint32_t n)
{
    printf("%s ", tag);
    for (uint32_t i = 0; i < n; ++i) printf("%02x", p[i]);
    printf("\n");
}

static uint8_t *load(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {fclose(f); free(p); return NULL;}
    fclose(f);
    *size = (uint32_t)n;
    return p;
}

/* A touchpad report with n fingers pressed (slots 0..n-1, state 7) and the contact count `count`. */
static void swipe_report(uint8_t r[21], uint8_t count, unsigned n, const uint16_t x[], const uint16_t y[], const uint8_t id[])
{
    memset(r, 0, WN8030_TOUCHPAD_REPORT);
    r[0] = WN8030_TOUCHPAD_ID;
    for (unsigned f = 0; f < n; ++f) {
        uint8_t *p = r + 2 + 6 * f;
        p[0] = 7; p[1] = id[f];
        p[2] = (uint8_t)x[f]; p[3] = (uint8_t)(x[f] >> 8);
        p[4] = (uint8_t)y[f]; p[5] = (uint8_t)(y[f] >> 8);
    }
    r[20] = count;
}

/* One report of three fingers around (cx, cy) with the given contact ids, 13 ms after the one before; the result of
 * wn8030_gesture_report, the action in *action. */
static unsigned swipe_feed(struct wn8030_gesture *g, uint32_t *t, uint8_t count, unsigned n, int cx, int cy, const uint8_t id[],
                           enum wn8030_gesture_action *action)
{
    const uint16_t x[3] = {(uint16_t)(cx - 100), (uint16_t)cx, (uint16_t)(cx + 100)};
    const uint16_t y[3] = {(uint16_t)(cy - 60), (uint16_t)cy, (uint16_t)(cy + 60)};
    uint8_t r[WN8030_TOUCHPAD_REPORT];
    swipe_report(r, count, n, x, y, id);
    *t += 13;
    return (unsigned)wn8030_gesture_report(g, r, *t, action);
}

struct v7_contact {
    int32_t mt_x, mt_y;
    uint8_t finger, state, major, minor, size, pressure, slot_id, flags;
};

struct v7_frame {
    uint8_t button, flags;
    uint32_t ts21;
    unsigned count;
    struct v7_contact c[15];
};

static int unpack_v7(const uint8_t *buf, uint32_t len, struct v7_frame *out)
{
    memset(out, 0, sizeof *out);
    if (len < 4 || buf[0] != 0x31 || (len - 4) % 9 != 0) return 0;
    const unsigned n = (len - 4) / 9;
    if (n > 15) return 0;
    const uint32_t hdr = (uint32_t)buf[1] | (uint32_t)buf[2] << 8 | (uint32_t)buf[3] << 16;
    out->button = (uint8_t)(hdr & 1u);
    out->flags = (uint8_t)((hdr >> 1) & 3u);
    out->ts21 = (hdr >> 3) & 0x1fffffu;
    out->count = n;
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t *p = buf + 4 + 9 * i;
        const uint32_t ux = (uint32_t)p[0] | ((uint32_t)(p[1] & 0x1fu) << 8);
        const uint32_t uy = ((uint32_t)(p[1] >> 5) & 0x07u) | ((uint32_t)p[2] << 3) | ((uint32_t)(p[3] & 0x03u) << 11);
        const int32_t sx = ux & 0x1000u ? (int32_t)ux - 0x2000 : (int32_t)ux;
        const int32_t sy = uy & 0x1000u ? (int32_t)uy - 0x2000 : (int32_t)uy;
        out->c[i].mt_x = sx * 2;
        out->c[i].mt_y = sy * 2 + 5000;
        out->c[i].finger = (uint8_t)((p[3] >> 2) & 0x07u);
        out->c[i].state = (uint8_t)((p[3] >> 5) & 0x07u);
        out->c[i].major = p[4];
        out->c[i].minor = p[5];
        out->c[i].size = p[6];
        out->c[i].pressure = p[7];
        out->c[i].slot_id = (uint8_t)(p[8] & 0x0fu);
        out->c[i].flags = (uint8_t)(p[8] >> 4);
    }
    return 1;
}

int main(int argc, char **argv)
{
    uint8_t out[1 + WN8030_DATA_COMMAND_BYTES];

    /* Sums. */
    const uint8_t s[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    CHECK(wn8030_sum8(s, 9) == 45 && wn8030_sum32(s, 8) == 0x04030201u + 0x08070605u && wn8030_sum32(s, 9) == 0x04030201u + 0x08070605u + 9u);

    /* Control commands: register byte, the 66-byte frame, the checksum over bytes 2 .. 7 + length of the frame. */
    const uint8_t on = 1;
    CHECK(wn8030_control(out, WN8030_CMD_TOUCHPAD, &on, 1) == 67);
    const uint8_t touchpad[] = {0x5c, 0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0x21, 0x01, 0x01, 0x5a};
    CHECK(memcmp(out, touchpad, sizeof touchpad) == 0);
    for (unsigned i = sizeof touchpad; i < 67; ++i) CHECK(out[i] == 0);
    const uint8_t caps = WN8030_LED_CAPS_ON;
    CHECK(wn8030_control(out, WN8030_CMD_INDICATOR, &caps, 1) == 67 && out[7] == 0x2e && out[9] == 0xfd &&
          out[10] == (uint8_t)(0x4e + 0x31 + 0x80 + 0x38 + 0x2e + 0x01 + 0xfd));
    uint8_t long_payload[58] = {0};
    CHECK(wn8030_control(out, 0x40, long_payload, 57) == 67 && wn8030_control(out, 0x40, long_payload, 58) == 0);
    CHECK(wn8030_control(out, 0x40, NULL, 1) == 0 && wn8030_control(out, WN8030_CMD_KEYBOARD_POWER, &on, 1) == 67 && out[7] == 0x25);

    /* A synthetic image: magic, a code size, the byte sum of the code. */
    static uint8_t image[0xa400];
    memset(image, 0, sizeof image);
    memcpy(image + WN8030_IMAGE_HEADER, "NANO IC", 7);
    const uint32_t code = 0x2000 + 17;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < code; ++i) {image[WN8030_IMAGE_CODE + i] = (uint8_t)(i * 13 + 1); sum += image[WN8030_IMAGE_CODE + i];}
    uint8_t *h = image + WN8030_IMAGE_HEADER;
    h[48] = (uint8_t)code; h[49] = (uint8_t)(code >> 8);
    h[52] = (uint8_t)sum; h[53] = (uint8_t)(sum >> 8); h[54] = (uint8_t)(sum >> 16); h[55] = (uint8_t)(sum >> 24);
    h[21] = 0x44; h[24] = 0x1f; h[25] = 0x4c; h[26] = 0x12; h[27] = 0x06; h[28] = 0x32; h[29] = 37; h[30] = 1;
    uint32_t size = 0;
    CHECK(wn8030_image_check(image, sizeof image, &size) == 0 && size == code);
    CHECK(wn8030_image_check(image, WN8030_IMAGE_MIN - 1, NULL) == -1);
    image[WN8030_IMAGE_HEADER] = 'X'; CHECK(wn8030_image_check(image, sizeof image, NULL) == -2); image[WN8030_IMAGE_HEADER] = 'N';
    h[50] = 1; CHECK(wn8030_image_check(image, sizeof image, NULL) == -3); h[50] = 0;
    image[WN8030_IMAGE_CODE] ^= 1; CHECK(wn8030_image_check(image, sizeof image, NULL) == -4); image[WN8030_IMAGE_CODE] ^= 1;

    CHECK(wn8030_header_command(out, image, code) == 66 && out[0] == 0x5c && out[1] == 0x06 && memcmp(out + 2, "NANO IC", 7) == 0);
    CHECK(out[9] == 0x40 && out[10] == 0x81 && out[11] == 0x45 && out[12] == 0x23 && out[15] == 0x40 && out[19] == (uint8_t)code);
    CHECK(out[23] == 0x44 && out[26] == 0x1f && out[27] == 0x4c && out[29] == 0x06 && out[31] == 37 && out[32] == 1);
    CHECK(out[65] == wn8030_sum8(out + 2, 63));
    const uint32_t sum32 = wn8030_sum32(image + WN8030_IMAGE_CODE, code);
    CHECK(out[54] == (uint8_t)sum32 && out[57] == (uint8_t)(sum32 >> 24));

    /* Data commands: 503 bytes per chunk, offset and size big-endian, the last chunk short, nothing past the end. */
    uint32_t offset = 0, next = 0, chunks = 0, sent = 0;
    while (wn8030_data_command(out, image, code, offset, &next) == 513) {
        const uint32_t n = (uint32_t)out[6] << 24 | (uint32_t)out[7] << 16 | (uint32_t)out[8] << 8 | out[9];
        CHECK(out[0] == 0x5c && out[1] == 0x07 && ((uint32_t)out[2] << 24 | (uint32_t)out[3] << 16 | (uint32_t)out[4] << 8 | out[5]) == offset);
        CHECK(n == (code - offset < 503 ? code - offset : 503) && memcmp(out + 10, image + WN8030_IMAGE_CODE + offset, n) == 0);
        for (uint32_t i = 10 + n; i < 513; ++i) CHECK(out[i] == 0);
        sent += n; offset = next; ++chunks;
    }
    CHECK(sent == code && chunks == (code + 502) / 503 && wn8030_data_command(out, image, code, code, &next) == 0);

    /* Frames. */
    uint8_t frame[WN8030_FRAME_BYTES] = {0};
    Wn8030Frame f;
    CHECK(wn8030_parse(frame, &f) == Wn8030Invalid);
    frame[0] = 0x57; CHECK(wn8030_parse(frame, &f) == Wn8030Invalid);   /* empty */
    frame[2] = 0x0a; frame[3] = 0x05; frame[5] = 0x04;
    CHECK(wn8030_parse(frame, &f) == Wn8030Keyboard && f.report == frame + 3 && f.length == 9 && f.report[2] == 0x04);
    frame[3] = 0x06; CHECK(wn8030_parse(frame, &f) == Wn8030Consumer && f.length == 3);
    frame[3] = 0x19; CHECK(wn8030_parse(frame, &f) == Wn8030Touchpad && f.length == 21);
    frame[3] = 0x33; CHECK(wn8030_parse(frame, &f) == Wn8030Other && !f.report);
    /* Attach state. */
    memset(frame, 0, sizeof frame);
    frame[0] = 0x57; frame[2] = 0x10; frame[3] = 0x24; frame[5] = 0x38; frame[6] = 0x80; frame[7] = 0xa2;
    frame[12] = 0x03; CHECK(wn8030_parse(frame, &f) == Wn8030Attach && f.attached == 1 && !f.report);
    frame[12] = 0x00; CHECK(wn8030_parse(frame, &f) == Wn8030Attach && f.attached == 0);
    frame[12] = 0x01; CHECK(wn8030_parse(frame, &f) == Wn8030Attach && f.attached == -1);
    frame[12] = 0xf3; CHECK(wn8030_parse(frame, &f) == Wn8030Attach && f.attached == 1);
    frame[6] = 0x81; CHECK(wn8030_parse(frame, &f) == Wn8030Other); frame[6] = 0x80;
    frame[7] = 0x24; CHECK(wn8030_parse(frame, &f) == Wn8030AuthRequest);
    frame[7] = 0x31; CHECK(wn8030_parse(frame, &f) == Wn8030AuthInit);
    frame[7] = 0x32; CHECK(wn8030_parse(frame, &f) == Wn8030AuthChallenge);
    /* Accelerometer: x = +256 (1 g), y = -1, z = -2048 in the cover's axes; the tablet's y and z are the negated ones. */
    frame[7] = 0x64; frame[8] = 0x06;
    frame[9] = 0x00; frame[10] = 0x10;      /* 0x100 */
    frame[11] = 0xf0; frame[12] = 0xff;     /* 0xfff = -1 */
    frame[13] = 0x00; frame[14] = 0x80;     /* 0x800 = -2048 */
    CHECK(wn8030_parse(frame, &f) == Wn8030Accel && f.x == 256 && f.y == 1 && f.z == 2048);
    frame[8] = 0x05; CHECK(wn8030_parse(frame, &f) == Wn8030Other);

    uint8_t kb[9], cs[3], tp[21];
    memset(kb, 0xff, sizeof kb); memset(cs, 0xff, sizeof cs); memset(tp, 0xff, sizeof tp);
    wn8030_release_reports(kb, cs, tp);
    CHECK(kb[0] == 5 && cs[0] == 6 && tp[0] == 0x19);
    for (unsigned i = 1; i < 9; ++i) CHECK(!kb[i]);
    for (unsigned i = 1; i < 21; ++i) CHECK(!tp[i]);
    CHECK(!cs[1] && !cs[2]);

    /* Touchpad reports: Y from the other edge, X, ids, buttons and count unchanged; a touching palm goes out lifted. */
    {
        uint8_t in[21] = {0x19, 0x01}, out[21];
        const struct {uint8_t flags, id; uint16_t x, y;} fingers[3] = {{0x07, 3, 100, 0}, {0x03, 4, 3047, 2031}, {0x00, 0, 5, 3000}};
        for (unsigned f = 0; f < 3; ++f) {
            uint8_t *p = in + 2 + 6 * f;
            p[0] = fingers[f].flags; p[1] = fingers[f].id;
            p[2] = (uint8_t)fingers[f].x; p[3] = (uint8_t)(fingers[f].x >> 8);
            p[4] = (uint8_t)fingers[f].y; p[5] = (uint8_t)(fingers[f].y >> 8);
        }
        in[20] = 2;
        CHECK(wn8030_touchpad_report(in, out) == 1);
        CHECK(out[0] == 0x19 && out[1] == 0x01 && out[20] == 2);
        CHECK(out[2] == 0x07 && out[3] == 3 && (out[4] | out[5] << 8) == 100 && (out[6] | out[7] << 8) == 2031);
        CHECK(out[8] == 0x00 && out[9] == 4 && (out[10] | out[11] << 8) == 3047 && (out[12] | out[13] << 8) == 0);   /* palm: lifted */
        CHECK(out[14] == 0x00 && (out[18] | out[19] << 8) == 0);   /* an idle slot past the range clamps to the edge */
        in[8] = 0x06;   /* in range, confident, not touching: unchanged */
        CHECK(wn8030_touchpad_report(in, out) == 0 && out[8] == 0x06);
        for (unsigned y = 0; y <= 2031; ++y) {
            in[6] = (uint8_t)y; in[7] = (uint8_t)(y >> 8);
            wn8030_touchpad_report(in, out);
            CHECK((unsigned)(out[6] | out[7] << 8) == 2031 - y);
        }
    }

    /* The pinned image, when given. */
    if (argc > 1) {
        uint32_t bytes = 0;
        uint8_t *fw = load(argv[1], &bytes);
        CHECK(fw != NULL);
        uint32_t fw_code = 0;
        CHECK(wn8030_image_check(fw, bytes, &fw_code) == 0);
        CHECK(wn8030_header_command(out, fw, fw_code) == 66);
        hex("HEADER", out, 66);
        uint32_t at = 0, after = 0, count = 0;
        while (wn8030_data_command(out, fw, fw_code, at, &after) == 513) {
            if (count == 0 || after == fw_code) hex(count == 0 ? "FIRST" : "LAST", out, 513);
            at = after; ++count;
        }
        printf("CHUNKS %u CODE %u\n", count, fw_code);
        free(fw);
    }
    {   /* The touchpad as a pointer (macOS): one finger moves, two scroll, the click is left and with two fingers right. */
        struct wn8030_pointer st; memset(&st, 0, sizeof st);
        uint8_t r[WN8030_TOUCHPAD_REPORT], o[WN8030_POINTER_REPORT];
        memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
#define FINGER(i, tip, id, x, y) do {uint8_t *f = r + 2 + 6 * (i); f[0] = (tip) ? 7 : 0; f[1] = (id); f[2] = (uint8_t)(x); f[3] = (uint8_t)((x) >> 8); \
                                     f[4] = (uint8_t)(y); f[5] = (uint8_t)((y) >> 8);} while (0)
#define S16(p) ((int16_t)((p)[0] | (p)[1] << 8))
        FINGER(0, 1, 3, 1000, 1000);
        CHECK(wn8030_pointer_report(&st, r, o) == 0);                       /* the first touch does not move */
        FINGER(0, 1, 3, 1021, 990);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[0] == WN8030_POINTER_ID && S16(o + 2) == 21 && S16(o + 4) == 10 && !o[6] && !o[7]);   /* Y falling by 10: the pointer goes down */
        FINGER(0, 1, 3, 1022, 990);                                         /* one raw count is visible immediately */
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && S16(o + 2) == 1 && S16(o + 4) == 0);
        FINGER(1, 1, 4, 1500, 990);
        CHECK(wn8030_pointer_report(&st, r, o) == 0);                       /* a second finger does not jump */
        FINGER(0, 1, 3, 1022, 1090); FINGER(1, 1, 4, 1500, 1090);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 2 && !S16(o + 2) && !S16(o + 4));   /* away from the user by 100: two steps up */
        r[1] = 1;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 2);   /* click with two fingers: right */
        r[1] = 0; FINGER(1, 0, 0, 0, 0);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 0 && !S16(o + 2) && !S16(o + 4));
        r[1] = 1;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 1);   /* click with one finger: left */

        /* One press is one button. A second finger landing during a left click leaves it left; when the click ends and begins
         * again with both fingers down it is right, and stays right while one of them lifts before the click ends. */
        FINGER(1, 1, 4, 1500, 1090);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.buttons == 1);
        r[1] = 0;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 0);
        r[1] = 1;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 2);
        FINGER(1, 0, 0, 0, 0);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.buttons == 2);
        FINGER(0, 0, 0, 0, 0);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.buttons == 2);                 /* no finger left, the pad still pressed */
        r[1] = 0;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 0);
        r[1] = 2;                                                                        /* the report's second button is the right one */
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 2);
        r[1] = 0;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && o[1] == 0);

        /* Every one-count sample is sent, including diagonals and a reversal. */
        memset(&st, 0, sizeof st);
        FINGER(0, 1, 7, 500, 500);
        CHECK(wn8030_pointer_report(&st, r, o) == 0);
        int total = 0;
        for (int i = 1; i <= 101; ++i) {
            FINGER(0, 1, 7, 500 + i, 500 + i);
            CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT);
            CHECK(S16(o + 2) == 1 && S16(o + 4) == -1);
            total += S16(o + 2);
        }
        CHECK(total == 101 && st.move_x == 0 && st.move_y == 0);
        FINGER(0, 1, 7, 600, 602);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && S16(o + 2) == -1 && S16(o + 4) == -1);
        FINGER(0, 1, 7, 597, 605);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && S16(o + 2) == -3 && S16(o + 4) == -3);
        /* Another contact in the finger's place starts without a jump or a remainder. */
        FINGER(0, 1, 8, 2500, 100);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.move_x == 0);
        FINGER(0, 1, 8, 2504, 100);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && S16(o + 2) == 4 && !S16(o + 4));
        CHECK(wn8030_pointer_report(&st, r, o) == 0);  /* genuinely unchanged samples remain suppressed */
        /* Equal-rate paths retain all nonzero samples at every angle, including alternating (1,0)/(0,1). */
        for (int path = 0; path < 4; ++path) {
            memset(&st, 0, sizeof st);
            int x = 1000, y = 1000, tx = 0, ty = 0;
            FINGER(0, 1, 8, x, y);
            CHECK(wn8030_pointer_report(&st, r, o) == 0);
            for (int i = 0; i < 300; ++i) {
                const int dx = path == 1 ? 0 : path == 3 ? (i & 1) : 1;
                const int dy = path == 0 ? 0 : path == 3 ? !(i & 1) : 1;
                x += dx; y += dy;
                FINGER(0, 1, 8, x, y);
                CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT);
                CHECK(S16(o + 2) == dx && S16(o + 4) == -dy);
                tx += S16(o + 2); ty += S16(o + 4);
            }
            CHECK(tx == x - 1000 && ty == 1000 - y);
        }

        /* Scroll: 48 counts a step, the rest kept; more steps than a report holds go out with the next reports. */
        memset(&st, 0, sizeof st);
        FINGER(0, 1, 1, 1000, 1000); FINGER(1, 1, 2, 1400, 1000);
        CHECK(wn8030_pointer_report(&st, r, o) == 0);
        FINGER(0, 1, 1, 1000, 1047); FINGER(1, 1, 2, 1400, 1047);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.scroll_y == 47);
        FINGER(0, 1, 1, 1000, 1048); FINGER(1, 1, 2, 1400, 1048);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 1 && !o[7] && st.scroll_y == 0);
        FINGER(0, 1, 1, 1000 - 50, 1048 - 100); FINGER(1, 1, 2, 1400 - 50, 1048 - 100);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == -2 && (int8_t)o[7] == -1 &&
              st.scroll_y == -4 && st.scroll_x == -2 && !S16(o + 2) && !S16(o + 4));
        /* The same two fingers in the other slots: the same contacts, no new start and no step. */
        FINGER(0, 1, 2, 1350, 948); FINGER(1, 1, 1, 950, 948);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.scroll_y == -4 && st.scroll_x == -2);
        /* One of the two replaced by another contact within one report: a new start although two fingers stay down. */
        FINGER(1, 1, 5, 2950, 1948);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && st.scroll_y == -4 && st.scroll_x == -2);
        FINGER(0, 1, 2, 1350, 1948);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 10 && !o[7]);   /* 500 up at the centre, less the 4 pending */
        /* The whole pad's height in one report: 127 steps now, the remaining ones next. */
        memset(&st, 0, sizeof st);
        FINGER(0, 1, 1, 1000, 0); FINGER(1, 1, 2, 1400, 0);
        CHECK(wn8030_pointer_report(&st, r, o) == 0);
        FINGER(0, 1, 1, 1000, 2031); FINGER(1, 1, 2, 1400, 2031);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 42 && st.scroll_y == 2031 - 42 * 48);
        st.scroll_y += 200 * 48;
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 127);
        CHECK(wn8030_pointer_report(&st, r, o) == WN8030_POINTER_REPORT && (int8_t)o[6] == 73 && st.scroll_y == 2031 - 42 * 48);
        /* A finger lifting ends the scroll: what was pending does not become pointer movement. */
        FINGER(1, 0, 0, 0, 0);
        CHECK(wn8030_pointer_report(&st, r, o) == 0 && !st.scroll_y && !st.move_x && !st.move_y);

        /* Reports with their arrival time. The controller can keep a finger's contact id across a lift and a new touch, and the
         * report of the lift may never arrive: the touch then reads as one finger that leapt from where it lifted to where it landed.
         * A report more than WN8030_POINTER_GAP_MS after the one before starts from where the finger is, as a new touch does. */
        memset(&st, 0, sizeof st); memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
        FINGER(0, 1, 3, 1000, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 5000, o) == 0);
        FINGER(0, 1, 3, 1013, 1000);                                        /* 13 ms later, the usual interval while moving */
        CHECK(wn8030_pointer_report_at(&st, r, 5013, o) == WN8030_POINTER_REPORT && S16(o + 2) == 13 && !S16(o + 4));
        FINGER(0, 1, 3, 2500, 300);                                         /* the same id 150 ms later, far away: a new touch */
        CHECK(wn8030_pointer_report_at(&st, r, 5163, o) == 0 && !st.move_x && !st.move_y && st.x == 2500 && st.y == 300);
        FINGER(0, 1, 3, 2504, 300);                                         /* and it moves on from there */
        CHECK(wn8030_pointer_report_at(&st, r, 5176, o) == WN8030_POINTER_REPORT && S16(o + 2) == 4 && !S16(o + 4));
        FINGER(0, 1, 3, 2510, 300);                                         /* exactly the limit apart: still the same touch */
        CHECK(wn8030_pointer_report_at(&st, r, 5176 + WN8030_POINTER_GAP_MS, o) == WN8030_POINTER_REPORT && S16(o + 2) == 6);
        FINGER(0, 1, 3, 2600, 300);                                         /* one millisecond past it: a new touch */
        CHECK(wn8030_pointer_report_at(&st, r, 5177 + 2 * WN8030_POINTER_GAP_MS, o) == 0 && st.x == 2600);
        /* The millisecond count wraps: 13 ms across the wrap is 13 ms. */
        memset(&st, 0, sizeof st);
        FINGER(0, 1, 3, 1000, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 0xfffffff8u, o) == 0);
        FINGER(0, 1, 3, 1009, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 5u, o) == WN8030_POINTER_REPORT && S16(o + 2) == 9);
        /* Two fingers that pause and land elsewhere neither scroll nor keep what was pending. */
        memset(&st, 0, sizeof st);
        FINGER(0, 1, 1, 1000, 1000); FINGER(1, 1, 2, 1400, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 100, o) == 0);
        FINGER(0, 1, 1, 1000, 1040); FINGER(1, 1, 2, 1400, 1040);
        CHECK(wn8030_pointer_report_at(&st, r, 113, o) == 0 && st.scroll_y == 40);
        FINGER(0, 1, 1, 1000, 1900); FINGER(1, 1, 2, 1400, 1900);
        CHECK(wn8030_pointer_report_at(&st, r, 400, o) == 0 && !st.scroll_y && !st.scroll_x);
        /* A held click is not released by a pause. */
        memset(&st, 0, sizeof st); FINGER(1, 0, 0, 0, 0);
        FINGER(0, 1, 3, 1000, 1000); r[1] = 1;
        CHECK(wn8030_pointer_report_at(&st, r, 100, o) == WN8030_POINTER_REPORT && o[1] == 1);
        FINGER(0, 1, 3, 1500, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 400, o) == 0 && st.buttons == 1);
        r[1] = 0;

        /* The timing record: every report, the gap before each report that follows one with a finger down (by bucket), the touches
         * the pause rule restarted, and the pointer reports sent. */
        CHECK(wn8030_gap_bucket(0) == 0 && wn8030_gap_bucket(9) == 0 && wn8030_gap_bucket(10) == 1 && wn8030_gap_bucket(19) == 1);
        CHECK(wn8030_gap_bucket(20) == 2 && wn8030_gap_bucket(29) == 2 && wn8030_gap_bucket(30) == 3 && wn8030_gap_bucket(44) == 3);
        CHECK(wn8030_gap_bucket(45) == 4 && wn8030_gap_bucket(59) == 4 && wn8030_gap_bucket(60) == 5 && wn8030_gap_bucket(99) == 5);
        CHECK(wn8030_gap_bucket(100) == 6 && wn8030_gap_bucket(249) == 6 && wn8030_gap_bucket(250) == 7);
        CHECK(wn8030_gap_bucket(0xffffffffu) == WN8030_GAP_BUCKETS - 1);
        memset(&st, 0, sizeof st); memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
        FINGER(0, 1, 3, 1000, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 1000, o) == 0);              /* no finger before: no gap */
        FINGER(0, 1, 3, 1010, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 1013, o) == WN8030_POINTER_REPORT);   /* 13 ms: bucket 1 */
        FINGER(0, 1, 3, 1020, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 1063, o) == WN8030_POINTER_REPORT);   /* 50 ms: bucket 4 */
        FINGER(0, 1, 3, 1900, 1000);
        CHECK(wn8030_pointer_report_at(&st, r, 1163, o) == 0);              /* 100 ms: bucket 6, a restart */
        FINGER(0, 0, 0, 0, 0);
        CHECK(wn8030_pointer_report_at(&st, r, 1170, o) == 0);              /* the lift, 7 ms: bucket 0 */
        FINGER(0, 1, 4, 500, 500);
        CHECK(wn8030_pointer_report_at(&st, r, 3000, o) == 0);              /* no finger before: no gap, no restart */
        CHECK(st.reports == 6 && st.sent == 2 && st.restarts == 1);
        CHECK(st.gaps[0] == 1 && st.gaps[1] == 1 && st.gaps[4] == 1 && st.gaps[6] == 1);
        CHECK(st.gaps[2] == 0 && st.gaps[3] == 0 && st.gaps[5] == 0 && st.gaps[7] == 0);
#undef FINGER
#undef S16
    }
    {   /* Three-finger swipes. The cover reports three fingers as one report with contact count 3 (on hardware it never reported
         * more, cd30); a count above three, should a cover split a frame, starts a swipe as well. */
        static const uint8_t ids[3] = {1, 2, 3}, other[3] = {4, 5, 6};
        enum wn8030_gesture_action a;
        uint32_t t;
        {   /* two fingers are not a swipe: they scroll */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 20; ++i) {
                CHECK(swipe_feed(&g, &t, 2, 2, 2000 - 50 * i, 1000, ids, &a) == 0 && a == Wn8030GestureNone);
            }
            CHECK(g.wide == 0 && !g.active && g.swipes == 0);
        }
        {   /* three fingers in a report of count 3: a left swipe sends Next once */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 9; ++i) {
                CHECK(swipe_feed(&g, &t, 3, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            }
            CHECK(swipe_feed(&g, &t, 3, 3, 2000 - 500, 1000, ids, &a) == 1 && a == Wn8030GestureNext);
            for (int i = 11; i <= 20; ++i) {
                CHECK(swipe_feed(&g, &t, 3, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            }
            CHECK(g.swipes == 1 && g.wide == 0);
            CHECK(swipe_feed(&g, &t, 3, 0, 0, 0, ids, &a) == 1 && !g.active && g.ends == 1);   /* the fingers leave */
        }
        {   /* the same with reports of count 4: Next once, every report counted wide */
            struct wn8030_gesture g = {0}; t = 1000; unsigned sent = 0;
            for (int i = 0; i <= 9; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone); ++sent;
            }
            CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 500, 1000, ids, &a) == 1 && a == Wn8030GestureNext); ++sent;
            for (int i = 11; i <= 20; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone); ++sent;
            }
            CHECK(g.swipes == 1 && g.wide == sent);
        }
        {   /* right swipe sends Previous */
            struct wn8030_gesture g = {0}; t = 1000; int n = 0;
            for (int i = 0; i <= 12; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 1000 + 50 * i, 1000, ids, &a) == 1); n += a == Wn8030GesturePrevious;
                CHECK(a == (i == 10 ? Wn8030GesturePrevious : Wn8030GestureNone));
            }
            CHECK(n == 1 && g.swipes == 1);
        }
        {   /* up swipe sends MissionControl */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 14; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 1500, 800 + 40 * i, ids, &a) == 1);
                CHECK(a == (i == 11 ? Wn8030GestureMissionControl : Wn8030GestureNone));
            }
            CHECK(g.swipes == 1);
        }
        {   /* down swipe sends nothing */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 20; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 1500, 1800 - 50 * i, ids, &a) == 1 && a == Wn8030GestureNone);
            }
            CHECK(g.swipes == 0);
        }
        {   /* diagonal needs one axis twice the other */
            struct wn8030_gesture g = {0}; t = 1000;
            CHECK(swipe_feed(&g, &t, 4, 3, 2000, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 490, 1000 + 300, ids, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 700, 1000 + 300, ids, &a) == 1 && a == Wn8030GestureNext);
        }
        {   /* up needs Y twice X: 500 up with 300 aside is no action, with 200 aside Mission Control */
            struct wn8030_gesture g = {0}; t = 1000;
            CHECK(swipe_feed(&g, &t, 4, 3, 2000, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 300, 1000 + 500, ids, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 200, 1000 + 500, ids, &a) == 1 && a == Wn8030GestureMissionControl);
        }
        {   /* continuation reports are ignored: Next comes at the same displacement as without them */
            struct wn8030_gesture g = {0}; t = 1000; int at = -1;
            for (int i = 0; i <= 12; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
                if (a == Wn8030GestureNext) at = i;
                const uint16_t x = 100, y = 100; const uint8_t id = 1; uint8_t r[WN8030_TOUCHPAD_REPORT];
                swipe_report(r, 0, 1, &x, &y, &id);
                t += 13;
                CHECK(wn8030_gesture_report(&g, r, t, &a) == 1 && a == Wn8030GestureNone);
            }
            CHECK(at == 10 && g.swipes == 1);
        }
        {   /* lifting finger by finger stays in the swipe */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 10; ++i) CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
            CHECK(a == Wn8030GestureNext);
            CHECK(swipe_feed(&g, &t, 2, 2, 1500 - 800, 1000, ids, &a) == 1 && a == Wn8030GestureNone && g.active && !g.ends);
            CHECK(swipe_feed(&g, &t, 3, 0, 0, 0, ids, &a) == 1 && a == Wn8030GestureNone && !g.active && g.ends == 1);
            CHECK(swipe_feed(&g, &t, 1, 1, 1000, 1000, ids, &a) == 0 && a == Wn8030GestureNone && g.ends == 1);
        }
        {   /* two swipes switch twice */
            struct wn8030_gesture g = {0}; t = 1000; unsigned nexts = 0;
            for (int round = 0; round < 2; ++round) {
                for (int i = 0; i <= 12; ++i) {
                    CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1); nexts += a == Wn8030GestureNext;
                }
                CHECK(swipe_feed(&g, &t, 4, 0, 0, 0, ids, &a) == 1 && !g.active);   /* the fingers leave: a count, none touching */
            }
            CHECK(nexts == 2 && g.swipes == 2 && g.ends == 2);
        }
        {   /* a report with count 0 is the rest of a frame and does not end the swipe, though its contact does not touch */
            static const uint8_t lifted[2] = {0x04, 0x00};   /* a finger that lifted; a palm wn8030_touchpad_report lifted */
            struct wn8030_gesture g = {0}; t = 1000; unsigned nexts = 0;
            for (int i = 0; i <= 10; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1); nexts += a == Wn8030GestureNext;
            }
            CHECK(nexts == 1);
            for (int k = 0; k < 2; ++k) {
                const uint16_t x = 1500, y = 1000; const uint8_t id = 4; uint8_t r[WN8030_TOUCHPAD_REPORT];
                swipe_report(r, 0, 1, &x, &y, &id);
                r[2] = lifted[k];
                t += 13;
                CHECK(wn8030_gesture_report(&g, r, t, &a) == 1 && a == Wn8030GestureNone && g.active);
            }
            /* The same fingers go on another 550 counts: still the one swipe, which has had its action. */
            for (int i = 11; i <= 22; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            }
            CHECK(g.swipes == 1 && g.active && !g.ends);
            CHECK(swipe_feed(&g, &t, 1, 0, 0, 0, ids, &a) == 1 && a == Wn8030GestureNone && !g.active && g.ends == 1);
        }
        {   /* a pause ends the swipe: a report exactly WN8030_POINTER_GAP_MS after the one before is still in it, one more ms is not */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 3; ++i) CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
            CHECK(g.active);
            t += WN8030_POINTER_GAP_MS - 13;
            CHECK(swipe_feed(&g, &t, 1, 1, 1000, 1000, ids, &a) == 1 && g.active && a == Wn8030GestureNone && !g.ends);
            t += WN8030_POINTER_GAP_MS + 1 - 13;
            CHECK(swipe_feed(&g, &t, 1, 1, 1000, 1000, ids, &a) == 0 && !g.active && a == Wn8030GestureNone && g.ends == 1);
            /* A pause that ends one swipe on the first report of the next also counts as an end. */
            for (int i = 0; i <= 3; ++i) CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
            t += 100;
            CHECK(swipe_feed(&g, &t, 4, 3, 1000, 1000, ids, &a) == 1 && g.active && g.ends == 2);
        }
        {   /* a palm is not a finger: four contacts of which wn8030_touchpad_report lifted two palms are the pointer's */
            struct wn8030_gesture g = {0}; t = 1000;
            uint8_t raw[WN8030_TOUCHPAD_REPORT], r[WN8030_TOUCHPAD_REPORT];
            for (int i = 0; i <= 12; ++i) {   /* 600 counts to the left */
                const uint16_t x[3] = {(uint16_t)(2000 - 50 * i), (uint16_t)(1900 - 50 * i), (uint16_t)(2100 - 50 * i)};
                const uint16_t y[3] = {1000, 400, 400};
                swipe_report(raw, 4, 3, x, y, ids);
                raw[2 + 6] = raw[2 + 12] = 0x03;   /* touching, without confidence */
                CHECK(wn8030_touchpad_report(raw, r) == 2 && (r[2] & 1u) && !(r[2 + 6] & 1u) && !(r[2 + 12] & 1u));
                t += 13;
                CHECK(wn8030_gesture_report(&g, r, t, &a) == 0 && a == Wn8030GestureNone && !g.active);
            }
            CHECK(g.swipes == 0);
            /* three fingers touching: a swipe as before */
            for (int i = 0; i <= 12; ++i) {
                CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
                CHECK(a == (i == 10 ? Wn8030GestureNext : Wn8030GestureNone));
            }
            CHECK(g.swipes == 1);
        }
        {   /* during a swipe a palm-lifted slot carries no travel: the one finger left moving 600 counts sends nothing */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 3; ++i) CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1);
            uint8_t raw[WN8030_TOUCHPAD_REPORT], r[WN8030_TOUCHPAD_REPORT];
            for (int i = 0; i <= 12; ++i) {
                const uint16_t x[3] = {(uint16_t)(1800 - 50 * i), 1700, 1900};
                const uint16_t y[3] = {1000, 400, 400};
                swipe_report(raw, 4, 3, x, y, ids);
                raw[2 + 6] = raw[2 + 12] = 0x03;
                CHECK(wn8030_touchpad_report(raw, r) == 2);
                t += 13;
                CHECK(wn8030_gesture_report(&g, r, t, &a) == 1 && a == Wn8030GestureNone && g.active);
            }
            CHECK(g.swipes == 0);
        }
        {   /* changed contact ids re-anchor */
            struct wn8030_gesture g = {0}; t = 1000;
            for (int i = 0; i <= 3; ++i) CHECK(swipe_feed(&g, &t, 4, 3, 2000 - 50 * i, 1000, ids, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 3000, 1000, other, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 3000 - 480, 1000, other, &a) == 1 && a == Wn8030GestureNone);
            CHECK(swipe_feed(&g, &t, 4, 3, 3000 - 490, 1000, other, &a) == 1 && a == Wn8030GestureNext);
        }
    }
    {   /* The keyboard reports a swipe sends: Control plus an arrow, on top of what is held. */
        CHECK(wn8030_gesture_usage(Wn8030GestureNext) == 0x4f && wn8030_gesture_usage(Wn8030GesturePrevious) == 0x50 &&
              wn8030_gesture_usage(Wn8030GestureMissionControl) == 0x52 && wn8030_gesture_usage(Wn8030GestureNone) == 0);
        uint8_t press[WN8030_KEYBOARD_REPORT], release[WN8030_KEYBOARD_REPORT];
        {   /* no held keys */
            const uint8_t held[WN8030_KEYBOARD_REPORT] = {5, 0, 0, 0, 0, 0, 0, 0, 0};
            const uint8_t want[WN8030_KEYBOARD_REPORT] = {5, 0x01, 0, 0x4f, 0, 0, 0, 0, 0};
            CHECK(wn8030_shortcut_reports(held, 0x4f, press, release) == 1 && memcmp(press, want, sizeof want) == 0 &&
                  memcmp(release, held, sizeof held) == 0);
        }
        {   /* held keys stay */
            const uint8_t held[WN8030_KEYBOARD_REPORT] = {5, 0x02, 0, 0x04, 0, 0, 0, 0, 0};
            const uint8_t want[WN8030_KEYBOARD_REPORT] = {5, 0x03, 0, 0x04, 0x50, 0, 0, 0, 0};
            CHECK(wn8030_shortcut_reports(held, 0x50, press, release) == 1 && memcmp(press, want, sizeof want) == 0 &&
                  memcmp(release, held, sizeof held) == 0);
        }
        {   /* refused: nothing is written */
            const uint8_t full[WN8030_KEYBOARD_REPORT] = {5, 0, 0, 1, 2, 3, 4, 5, 6};
            const uint8_t other[WN8030_KEYBOARD_REPORT] = {6, 0, 0, 0, 0, 0, 0, 0, 0};
            const uint8_t none[WN8030_KEYBOARD_REPORT] = {5, 0, 0, 0, 0, 0, 0, 0, 0};
            const uint8_t *helds[3] = {full, other, none}; const uint8_t usages[3] = {0x4f, 0x4f, 0};
            for (int i = 0; i < 3; ++i) {
                memset(press, 0xee, sizeof press); memset(release, 0xee, sizeof release);
                CHECK(wn8030_shortcut_reports(helds[i], usages[i], press, release) == 0);
                for (unsigned k = 0; k < sizeof press; ++k) CHECK(press[k] == 0xee && release[k] == 0xee);
            }
        }
    }
    {   /* The census of the touchpad's reports: contacts with and without confidence, the palms' travel and the kept reports. */
        struct wn8030_census c; memset(&c, 0, sizeof c);
        c.palm_x[0] = c.palm_x[1] = c.palm_y[0] = c.palm_y[1] = -1;
        uint8_t r[WN8030_TOUCHPAD_REPORT], o[WN8030_TOUCHPAD_REPORT];
        memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
#define CONTACT(i, flags, id, x, y) do {uint8_t *f = r + 2 + 6 * (i); f[0] = (flags); f[1] = (id); f[2] = (uint8_t)(x); f[3] = (uint8_t)((x) >> 8); \
                                        f[4] = (uint8_t)(y); f[5] = (uint8_t)((y) >> 8);} while (0)
        wn8030_touchpad_census(&c, r);
        CHECK(c.reports == 1 && c.idle == 1 && c.palm_x[0] == -1);
        CONTACT(0, 7, 1, 100, 200); r[20] = 1;
        wn8030_touchpad_census(&c, r);
        CHECK(c.fingers == 1 && !c.samples && !c.beyond);
        CONTACT(1, 3, 2, 2962, 40);                          /* a palm beside the finger, in a slot the contact count does not cover */
        wn8030_touchpad_census(&c, r);
        CHECK(c.mixed == 1 && c.palm_x[0] == 2962 && c.palm_x[1] == 2962 && c.palm_y[0] == 40 && !c.palm_pairs && !c.samples);
        CHECK(c.beyond == 1);
        r[20] = 3;
        CONTACT(0, 3, 1, 100, 200);                          /* both without confidence: the first report with palms only is kept */
        wn8030_touchpad_census(&c, r);
        CHECK(c.palms[1] == 1 && c.samples == 1 && memcmp(c.sample[0], r, sizeof r) == 0 && !c.palm_pairs);
        CHECK(c.palm_x[0] == 100 && c.palm_x[1] == 2962 && c.palm_y[0] == 40 && c.palm_y[1] == 200);
        CONTACT(0, 3, 1, 110, 195);                          /* one of them moves 10 + 5, the other lies still */
        wn8030_touchpad_census(&c, r);
        CHECK(c.palms[1] == 2 && c.palm_pairs == 2 && c.palm_travel == 15 && c.samples == 1);
        CONTACT(1, 3, 9, 2962, 40);                          /* another contact in the slot is not a pair */
        wn8030_touchpad_census(&c, r);
        CHECK(c.palms[1] == 3 && c.palm_pairs == 3 && c.palm_travel == 15);
        CONTACT(1, 0, 0, 0, 0);
        wn8030_touchpad_census(&c, r);                       /* the fourth report with palms only is kept as well */
        CHECK(c.palms[0] == 1 && c.palm_pairs == 4 && c.samples == 2 && memcmp(c.sample[1], r, sizeof r) == 0);
        CONTACT(0, 7, 1, 110, 195);                          /* confident again: the next palm starts a new pair */
        wn8030_touchpad_census(&c, r);
        CONTACT(0, 3, 1, 300, 195);
        wn8030_touchpad_census(&c, r);
        CHECK(c.fingers == 2 && c.palms[0] == 2 && c.palm_pairs == 4 && c.palm_travel == 15);
        for (unsigned i = 0; i < 2000; ++i) wn8030_touchpad_census(&c, r);
        CHECK(c.samples == WN8030_PALM_SAMPLES && c.palm_pairs == 2004 && c.palm_travel == 15 && c.reports == 2009);
        CHECK(c.reports == c.idle + c.fingers + c.mixed + c.palms[0] + c.palms[1] + c.palms[2] && c.beyond == 1 && !c.more);
        r[20] = 5;                                           /* five contacts in the frame: a report holds three of them */
        wn8030_touchpad_census(&c, r);
        CHECK(c.more == 1 && c.beyond == 1 && c.reports == 2010);
        r[20] = 3;
        /* wn8030_touchpad_report counts what it is given, before it changes anything. */
        const struct wn8030_census before = native_keyboard_census;
        CHECK(wn8030_touchpad_report(r, o) == 1 && native_keyboard_census.reports == before.reports + 1 &&
              native_keyboard_census.palms[0] == before.palms[0] + 1);
#undef CONTACT
    }
    /* Authentication commands: the control layout with 0x4f as frame byte 2. */
    {
        static const uint8_t host_challenge[16] = {0x80, 0x3d, 0x84, 0x36, 0x29, 0x82, 0xde, 0x6a, 0x0e, 0x68, 0x1d, 0x3d, 0x6b, 0x32, 0xa5, 0xa6};
        uint8_t c[1 + WN8030_COMMAND_BYTES], token[16];
        for (unsigned i = 0; i < 16; ++i) token[i] = (uint8_t)(0xc0 + i);
        const uint8_t head[] = {0x5c, 0x32, 0x00, 0x4f, 0x31, 0x80, 0x38};
        CHECK(wn8030_auth_init(c) == 67 && memcmp(c, head, sizeof head) == 0 && c[7] == 0x31 && c[8] == 6 &&
              memcmp(c + 9, "MIAUTH", 6) == 0 && c[15] == wn8030_sum8(c + 3, 12) && c[15] == 0x37);   /* the plain byte sum */
        for (unsigned i = 16; i < 67; ++i) CHECK(c[i] == 0);
        CHECK(wn8030_auth_s3t1(c) == 67 && memcmp(c, head, sizeof head) == 0 && c[7] == 0x32 && c[8] == 20 && c[9] == 0 && c[10] == 0 && c[11] == 0 && c[12] == 2 &&
              memcmp(c + 13, host_challenge, 16) == 0 && c[29] == wn8030_sum8(c + 3, 26));
        for (unsigned i = 30; i < 67; ++i) CHECK(c[i] == 0);
        CHECK(wn8030_auth_s5t1(c, token) == 67 && memcmp(c, head, sizeof head) == 0 && c[7] == 0x33 && c[8] == 16 && memcmp(c + 9, token, 16) == 0 &&
              c[25] == wn8030_sum8(c + 3, 22));
        for (unsigned i = 26; i < 67; ++i) CHECK(c[i] == 0);
    }
    /* Authentication frames parse. */
    {
        uint8_t fr[WN8030_FRAME_BYTES] = {0};
        Wn8030Frame pf;
        fr[0] = 0x57; fr[2] = 0x10; fr[3] = 0x24; fr[5] = 0x38; fr[6] = 0x80; fr[7] = 0x24; fr[9] = 0x64;
        CHECK(wn8030_parse(fr, &pf) == Wn8030AuthRequest && pf.auth_param == 0x64 && !pf.uid && !pf.challenge);
        fr[7] = 0x31; for (unsigned i = 0; i < 16; ++i) fr[11 + i] = (uint8_t)i;
        CHECK(wn8030_parse(fr, &pf) == Wn8030AuthInit && pf.uid == fr + 11 && pf.uid[15] == 15 && !pf.challenge);
        fr[7] = 0x32; for (unsigned i = 0; i < 16; ++i) fr[25 + i] = (uint8_t)(0xa0 + i);
        CHECK(wn8030_parse(fr, &pf) == Wn8030AuthChallenge && pf.challenge == fr + 25 && pf.challenge[0] == 0xa0 && pf.challenge[15] == 0xaf && !pf.uid);
    }
    /* The handshake. */
    {
        uint8_t uid[16], chal[16], tok[16];
        Wn8030Frame req, init, ch;
        for (unsigned i = 0; i < 16; ++i) {uid[i] = (uint8_t)i; chal[i] = (uint8_t)(0xa0 + i); tok[i] = (uint8_t)(0x50 + i);}
        req = (Wn8030Frame){.kind = Wn8030AuthRequest, .auth_param = 0x64};
        init = (Wn8030Frame){.kind = Wn8030AuthInit, .uid = uid};
        ch = (Wn8030Frame){.kind = Wn8030AuthChallenge, .challenge = chal};
        struct wn8030_auth a;
        memset(&a, 0, sizeof a);
        /* a full round */
        CHECK(wn8030_auth_frame(&a, &req, 100, 1) == Wn8030AuthSendInit && a.stage == Wn8030AuthSentInit && a.requests == 1 && a.rounds == 1 && a.since_ms == 100);
        CHECK(wn8030_auth_frame(&a, &init, 110, 1) == Wn8030AuthSendS3t1 && a.stage == Wn8030AuthSentChallenge && memcmp(a.uid, uid, 16) == 0);
        CHECK(wn8030_auth_frame(&a, &ch, 120, 1) == Wn8030AuthAskToken && a.stage == Wn8030AuthWaitingToken && memcmp(a.challenge, chal, 16) == 0);
        CHECK(wn8030_auth_token(&a, a.gen, 0, tok, 130) == Wn8030AuthSendToken && memcmp(a.token, tok, 16) == 0);
        wn8030_auth_sent_token(&a, 140);
        CHECK(a.stage == Wn8030AuthDone && a.done == 1);
        /* an idle cover asks again */
        CHECK(wn8030_auth_frame(&a, &req, 60000, 1) == Wn8030AuthSendInit && a.rounds == 2 && a.stage == Wn8030AuthSentInit && a.requests == 2);
        /* a request restarts a round in any stage */
        CHECK(wn8030_auth_frame(&a, &init, 60010, 1) == Wn8030AuthSendS3t1);
        CHECK(wn8030_auth_frame(&a, &req, 60020, 1) == Wn8030AuthSendInit && a.rounds == 3 && a.stage == Wn8030AuthSentInit);
        /* out of order frames are ignored */
        wn8030_auth_reset(&a);
        CHECK(a.stage == Wn8030AuthIdle && wn8030_auth_frame(&a, &init, 1, 1) == Wn8030AuthNothing && wn8030_auth_frame(&a, &ch, 1, 1) == Wn8030AuthNothing && a.stage == Wn8030AuthIdle);
        CHECK(wn8030_auth_frame(&a, &req, 2, 1) == Wn8030AuthSendInit);
        CHECK(wn8030_auth_frame(&a, &ch, 3, 1) == Wn8030AuthNothing && a.stage == Wn8030AuthSentInit);
        CHECK(wn8030_auth_frame(&a, &init, 4, 1) == Wn8030AuthSendS3t1);
        CHECK(wn8030_auth_frame(&a, &init, 5, 1) == Wn8030AuthNothing && a.stage == Wn8030AuthSentChallenge);
        CHECK(wn8030_auth_frame(&a, &(Wn8030Frame){.kind = Wn8030Keyboard}, 6, 1) == Wn8030AuthNothing && a.stage == Wn8030AuthSentChallenge);
        /* not ready: no answer, the next request completes */
        memset(&a, 0, sizeof a);
        CHECK(wn8030_auth_frame(&a, &req, 10, 0) == Wn8030AuthNothing && a.unanswered == 1 && a.requests == 1 && a.rounds == 0 && a.stage == Wn8030AuthIdle);
        CHECK(wn8030_auth_frame(&a, &req, 20, 0) == Wn8030AuthNothing && a.unanswered == 2);
        CHECK(wn8030_auth_frame(&a, &req, 30, 1) == Wn8030AuthSendInit && a.unanswered == 2 && a.rounds == 1);
        CHECK(wn8030_auth_frame(&a, &init, 31, 1) == Wn8030AuthSendS3t1 && wn8030_auth_frame(&a, &ch, 32, 1) == Wn8030AuthAskToken);
        CHECK(wn8030_auth_token(&a, a.gen, 0, tok, 33) == Wn8030AuthSendToken);
        wn8030_auth_sent_token(&a, 34);
        CHECK(a.done == 1 && a.stage == Wn8030AuthDone);
        /* a detach drops the token in flight */
        memset(&a, 0, sizeof a);
        wn8030_auth_frame(&a, &req, 0, 1); wn8030_auth_frame(&a, &init, 1, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 2, 1) == Wn8030AuthAskToken);
        const uint32_t old = a.gen;
        wn8030_auth_reset(&a);
        CHECK(a.gen == old + 1 && a.stage == Wn8030AuthIdle);
        CHECK(wn8030_auth_token(&a, old, 0, tok, 3) == Wn8030AuthNothing && a.stale == 1 && a.stage == Wn8030AuthIdle);
        /* a stuck round times out */
        wn8030_auth_frame(&a, &req, 1000, 1); wn8030_auth_frame(&a, &init, 1001, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 1002, 1) == Wn8030AuthAskToken);
        const uint32_t gen = a.gen;
        wn8030_auth_tick(&a, 1002 + 4999);
        CHECK(a.stage == Wn8030AuthWaitingToken && a.timeouts == 0);
        wn8030_auth_tick(&a, 1002 + 5000);
        CHECK(a.stage == Wn8030AuthIdle && a.timeouts == 1);
        CHECK(wn8030_auth_token(&a, gen, 0, tok, 7000) == Wn8030AuthNothing && a.stage == Wn8030AuthIdle);
        wn8030_auth_tick(&a, 99999);
        CHECK(a.timeouts == 1);                                   /* Idle and Done never time out */
        /* the timeout counts from the stage's start, across a wrapped clock */
        wn8030_auth_frame(&a, &req, 0xfffffff0u, 1);
        wn8030_auth_tick(&a, 0xfffffff0u + 4999u);
        CHECK(a.stage == Wn8030AuthSentInit);
        wn8030_auth_tick(&a, 0xfffffff0u + 5000u);
        CHECK(a.stage == Wn8030AuthIdle && a.timeouts == 2);
        /* a failed token */
        const uint32_t stale_before = a.stale;
        wn8030_auth_frame(&a, &req, 10, 1); wn8030_auth_frame(&a, &init, 11, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 12, 1) == Wn8030AuthAskToken);
        CHECK(wn8030_auth_token(&a, a.gen, -5, tok, 13) == Wn8030AuthNothing && a.stage == Wn8030AuthIdle);
        CHECK(a.failed == 1 && a.stale == stale_before);
        /* a token from an abandoned round is dropped */
        memset(&a, 0, sizeof a);
        wn8030_auth_frame(&a, &req, 0, 1); wn8030_auth_frame(&a, &init, 1, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 2, 1) == Wn8030AuthAskToken);
        const uint32_t g1 = a.gen;
        wn8030_auth_frame(&a, &req, 3, 1); wn8030_auth_frame(&a, &init, 4, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 5, 1) == Wn8030AuthAskToken && a.gen != g1);
        CHECK(wn8030_auth_token(&a, g1, 0, tok, 6) == Wn8030AuthNothing && a.stale == 1);
        CHECK(wn8030_auth_token(&a, a.gen, 0, tok, 7) == Wn8030AuthSendToken);
        /* the same after a timeout */
        memset(&a, 0, sizeof a);
        wn8030_auth_frame(&a, &req, 0, 1); wn8030_auth_frame(&a, &init, 1, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 2, 1) == Wn8030AuthAskToken);
        const uint32_t g2 = a.gen;
        wn8030_auth_tick(&a, 2 + 5000);
        CHECK(a.stage == Wn8030AuthIdle && a.gen != g2);
        wn8030_auth_frame(&a, &req, 6000, 1); wn8030_auth_frame(&a, &init, 6001, 1);
        CHECK(wn8030_auth_frame(&a, &ch, 6002, 1) == Wn8030AuthAskToken);
        CHECK(wn8030_auth_token(&a, g2, 0, tok, 6003) == Wn8030AuthNothing && a.stale == 1);
        CHECK(wn8030_auth_token(&a, a.gen, 0, tok, 6004) == Wn8030AuthSendToken);
    }
    /* Apple MTCompactV7 (0x31) multi-packet assembler and 1..15 slot state machine. */
    {
        struct wn8030_mt mt;
        struct wn8030_mt_batch b;
        struct v7_frame f0, f1, f2;
        uint8_t r[WN8030_TOUCHPAD_REPORT];

        /* 1. Four-corner extrema, center mapping, and out-of-range contact_id (0, 200) -> slot_id in [1, 15]. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t xs[3] = {0, 3047, 1523}, ys[3] = {0, 2031, 1015};
            const uint8_t ids[3] = {0, 200, 7};
            swipe_report(r, 3, 3, xs, ys, ids);
            CHECK(wn8030_mt_report(&mt, r, 1000, &b) == 1 && b.count == 1 && b.length[0] == 4 + 3 * 9);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 3 && f0.button == 0 && f0.flags == 0 && f0.ts21 == 1000);
            CHECK(f0.c[0].mt_x == -4674 && f0.c[0].mt_y == 0);
            CHECK(f0.c[1].mt_x == 4674 && f0.c[1].mt_y == 5550);
            CHECK(f0.c[2].mt_x >= -2 && f0.c[2].mt_x <= 2 && f0.c[2].mt_y == 2774);
            for (unsigned i = 0; i < 3; ++i) {
                CHECK(f0.c[i].slot_id >= 1 && f0.c[i].slot_id <= 15 && f0.c[i].flags == 0);
                CHECK(f0.c[i].finger == 2 && f0.c[i].state == 3);
                CHECK(f0.c[i].major == 100 && f0.c[i].minor == 100 && f0.c[i].size == 30 && f0.c[i].pressure == 10);
            }
            CHECK(f0.c[0].slot_id != f0.c[1].slot_id && f0.c[0].slot_id != f0.c[2].slot_id && f0.c[1].slot_id != f0.c[2].slot_id);
        }

        /* 2. Single-finger lifecycle, 21-bit timestamp wrap, single-packet liftoff + trailing 4B empty frame, and idle suppression. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t x0 = 1200, y0 = 900, x1 = 1240, y1 = 920;
            const uint8_t id = 5;
            swipe_report(r, 1, 1, &x0, &y0, &id);
            CHECK(wn8030_mt_report(&mt, r, 0x1ffff8u, &b) == 1 && b.length[0] == 13);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 1 && f0.ts21 == 0x1ffff8u && f0.c[0].state == 3);
            const uint8_t slot = f0.c[0].slot_id;
            CHECK(slot >= 1 && slot <= 15);

            swipe_report(r, 1, 1, &x1, &y1, &id);
            CHECK(wn8030_mt_report(&mt, r, 0x1ffff8u + 13u, &b) == 1 && b.length[0] == 13);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 1 && f0.ts21 == 5u);
            CHECK(f0.c[0].slot_id == slot && f0.c[0].state == 4 && f0.c[0].pressure == 10);

            /* Single-packet liftoff must emit state=7 AND trailing 4-byte empty convergence frame in the SAME call. */
            memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
            CHECK(wn8030_mt_report(&mt, r, 0x1ffff8u + 26u, &b) == 2 && b.count == 2);
            CHECK(b.length[0] == 13 && unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 1 && f0.ts21 == 18u);
            CHECK(f0.c[0].slot_id == slot && f0.c[0].state == 7);
            CHECK(f0.c[0].major == 0 && f0.c[0].minor == 0 && f0.c[0].size == 0 && f0.c[0].pressure == 0);
            CHECK(b.length[1] == 4 && unpack_v7(b.data[1], b.length[1], &f1) && f1.count == 0 && f1.button == 0 && f1.ts21 == 19u);

            /* Subsequent idle empty reports are suppressed. */
            CHECK(wn8030_mt_report(&mt, r, 0x1ffff8u + 39u, &b) == 0 && b.count == 0);
        }

        /* 3. Physical button press & two-finger secondary click force distribution (200g primary + 20g secondary = 220g < 300g). */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t xs[2] = {1000, 1500}, ys[2] = {1000, 1000};
            const uint8_t ids[2] = {2, 3};
            swipe_report(r, 2, 2, xs, ys, ids);
            CHECK(wn8030_mt_report(&mt, r, 500, &b) == 1 && unpack_v7(b.data[0], b.length[0], &f0));
            CHECK(f0.button == 0 && f0.count == 2 && f0.c[0].pressure == 10 && f0.c[1].pressure == 10);

            r[1] = 1;
            CHECK(wn8030_mt_report(&mt, r, 513, &b) == 1 && unpack_v7(b.data[0], b.length[0], &f0));
            CHECK(f0.button == 1 && f0.count == 2 && f0.c[0].pressure == 100 && f0.c[1].pressure == 10);

            r[1] = 0;
            CHECK(wn8030_mt_report(&mt, r, 526, &b) == 1 && unpack_v7(b.data[0], b.length[0], &f0));
            CHECK(f0.button == 0 && f0.count == 2 && f0.c[0].pressure == 10 && f0.c[1].pressure == 10);
        }

        /* 4a. Standard 4-finger hybrid two-packet assembly. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t x_a[3] = {600, 1000, 1400}, y_a[3] = {900, 950, 950};
            const uint8_t id_a[3] = {1, 2, 3};
            const uint16_t x_b[1] = {1800}, y_b[1] = {900};
            const uint8_t id_b[1] = {4};
            swipe_report(r, 4, 3, x_a, y_a, id_a);
            CHECK(wn8030_mt_report(&mt, r, 2000, &b) == 0 && mt.wide == 1);
            swipe_report(r, 0, 1, x_b, y_b, id_b);
            CHECK(wn8030_mt_report(&mt, r, 2002, &b) == 1 && b.length[0] == 4 + 4 * 9);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 4);
            for (unsigned i = 0; i < 4; ++i) CHECK(f0.c[i].state == 3);
        }

        /* 4b. Hybrid 4-finger where packet 1 had a lifted palm (only 2 valid contacts left): does NOT stall waiting for 4th finger. */
        memset(&mt, 0, sizeof mt);
        {
            uint8_t raw[WN8030_TOUCHPAD_REPORT];
            const uint16_t x_a[3] = {600, 1000, 2900}, y_a[3] = {900, 950, 200};
            const uint8_t id_a[3] = {1, 2, 9};
            const uint16_t x_b[1] = {1800}, y_b[1] = {900};
            const uint8_t id_b[1] = {4};
            swipe_report(raw, 4, 3, x_a, y_a, id_a);
            raw[2 + 12] = 0x03;   /* palm without confidence in slot 2 */
            CHECK(wn8030_touchpad_report(raw, r) == 1);
            CHECK(wn8030_mt_report(&mt, r, 3000, &b) == 0);
            swipe_report(r, 0, 1, x_b, y_b, id_b);
            CHECK(wn8030_mt_report(&mt, r, 3002, &b) == 1 && b.length[0] == 4 + 3 * 9);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 3);
        }

        /* 4c. Wide report without continuation flushes on next count > 0, and full release hits WN8030_MT_MAX_OUT == 3. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t x_a[3] = {700, 1100, 1500}, y_a[3] = {1000, 1000, 1000};
            const uint16_t x_b[3] = {730, 1130, 1530};
            const uint8_t ids[3] = {1, 2, 3};
            swipe_report(r, 4, 3, x_a, y_a, ids);
            CHECK(wn8030_mt_report(&mt, r, 4000, &b) == 0);
            /* Firmware sends next count=4 directly without a count=0 continuation: previous 3-finger frame flushes immediately. */
            swipe_report(r, 4, 3, x_b, y_a, ids);
            CHECK(wn8030_mt_report(&mt, r, 4013, &b) == 1 && b.length[0] == 31);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 3 && f0.c[0].state == 3);
            /* Now an immediate all-lifted report arrives while the second count=4 frame is staged:
             * [0] flushed 3-finger Touching frame, [1] 3-finger state=7 liftoff frame, [2] 4B empty convergence frame! */
            memset(r, 0, sizeof r); r[0] = WN8030_TOUCHPAD_ID;
            CHECK(wn8030_mt_report(&mt, r, 4020, &b) == 3 && b.count == WN8030_MT_MAX_OUT);
            CHECK(b.length[0] == 31 && unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 3 && f0.c[0].state == 4);
            CHECK(b.length[1] == 31 && unpack_v7(b.data[1], b.length[1], &f1) && f1.count == 3 && f1.c[0].state == 7);
            CHECK(b.length[2] == 4 && unpack_v7(b.data[2], b.length[2], &f2) && f2.count == 0);
            CHECK(f0.ts21 < f1.ts21 && f1.ts21 < f2.ts21);
        }

        /* 5a. Stationary hold over 60 ms (200 ms gap, 20 counts <= 300) preserves slot_id and state=4 without restart. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t x0 = 1500, y0 = 1000, x1 = 1512, y1 = 1008;
            const uint8_t id = 6;
            swipe_report(r, 1, 1, &x0, &y0, &id);
            CHECK(wn8030_mt_report(&mt, r, 5000, &b) == 1 && unpack_v7(b.data[0], b.length[0], &f0));
            const uint8_t slot = f0.c[0].slot_id;
            swipe_report(r, 1, 1, &x1, &y1, &id);
            CHECK(wn8030_mt_report(&mt, r, 5200, &b) == 1 && unpack_v7(b.data[0], b.length[0], &f1));
            CHECK(f1.c[0].slot_id == slot && f1.c[0].state == 4 && mt.restarts == 0 && mt.gaps[6] == 1);
        }

        /* 5b. Five-finger jump after > 60 ms retires 5 old slots (state=7) and lands 5 new slots (state=3) -> 10 records (94B) in one report. */
        memset(&mt, 0, sizeof mt);
        {
            const uint16_t x1_a[3] = {400, 700, 1000}, y1_a[3] = {800, 800, 800};
            const uint16_t x1_b[2] = {1300, 1600}, y1_b[2] = {800, 800};
            const uint16_t x2_a[3] = {800, 1100, 1400}, y2_a[3] = {900, 900, 900};   /* |dx|+|dy| = 500 > 300 */
            const uint16_t x2_b[2] = {1700, 2000}, y2_b[2] = {900, 900};
            const uint8_t id_a[3] = {1, 2, 3}, id_b[2] = {4, 5};

            swipe_report(r, 5, 3, x1_a, y1_a, id_a);
            CHECK(wn8030_mt_report(&mt, r, 6000, &b) == 0);
            swipe_report(r, 0, 2, x1_b, y1_b, id_b);
            CHECK(wn8030_mt_report(&mt, r, 6002, &b) == 1 && b.length[0] == 4 + 5 * 9);
            CHECK(unpack_v7(b.data[0], b.length[0], &f0) && f0.count == 5);
            uint16_t old_mask = 0;
            for (unsigned i = 0; i < 5; ++i) {
                CHECK(f0.c[i].state == 3);
                old_mask |= (uint16_t)(1u << f0.c[i].slot_id);
            }

            /* 100 ms later (> 60 ms), same 5 contact_ids jump by +500 counts. */
            swipe_report(r, 5, 3, x2_a, y2_a, id_a);
            CHECK(wn8030_mt_report(&mt, r, 6102, &b) == 0);
            swipe_report(r, 0, 2, x2_b, y2_b, id_b);
            CHECK(wn8030_mt_report(&mt, r, 6104, &b) == 1 && b.length[0] == 4 + 10 * 9);
            CHECK(unpack_v7(b.data[0], b.length[0], &f1) && f1.count == 10 && mt.restarts >= 5);
            unsigned retired = 0, landed = 0;
            uint16_t new_mask = 0;
            for (unsigned i = 0; i < 10; ++i) {
                if (f1.c[i].state == 7) {
                    ++retired;
                    CHECK((old_mask & (1u << f1.c[i].slot_id)) != 0);
                    CHECK(f1.c[i].major == 0 && f1.c[i].pressure == 0);
                } else {
                    CHECK(f1.c[i].state == 3);
                    ++landed;
                    CHECK((old_mask & (1u << f1.c[i].slot_id)) == 0);
                    new_mask |= (uint16_t)(1u << f1.c[i].slot_id);
                }
            }
            CHECK(retired == 5 && landed == 5 && (old_mask & new_mask) == 0);
        }
    }
    printf("PASS WN8030: %u checks\n", checks);
    return 0;
}
