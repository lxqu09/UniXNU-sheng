// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../KeyboardCover.cpp"
extern "C" {volatile int32_t native_keyboard_stats[17];}   // KeyboardProbe.cpp's controller counters
#include <cstdio>
#include <cstdlib>
#include <thread>
static unsigned checks;
#define CHECK(x) do {if (!(x)) {std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1);} ++checks;} while (0)
// Parse the actual descriptor globals, including push/pop. Check the resolution and scroll units the OS sees.
static void checkDescriptor() {
    struct Globals {int32_t v[16] = {};};
    Globals g; std::vector<Globals> stack;
    uint32_t usage = 0;
    unsigned axes = 0, wheel = 0, pan = 0;
    for (size_t i = 0; i < sizeof kDescriptor;) {
        const uint8_t tag = kDescriptor[i++];
        const unsigned size = (tag & 3) == 3 ? 4 : tag & 3, type = (tag >> 2) & 3, key = tag >> 4;
        CHECK(i + size <= sizeof kDescriptor);
        uint32_t value = 0;
        for (unsigned j = 0; j < size; ++j) value |= uint32_t(kDescriptor[i++]) << (8 * j);
        if (type == 1) {
            if (key == 10) stack.push_back(g);
            else if (key == 11) {CHECK(!stack.empty()); g = stack.back(); stack.pop_back();}
            else {
                if ((key == 1 || key == 3) && size && size < 4 && (value & (1u << (size * 8 - 1)))) value |= ~((1u << (size * 8)) - 1);
                g.v[key] = static_cast<int32_t>(value);
            }
        } else if (type == 2 && key == 0) usage = value;
        else if (type == 0) {
            if (key == 8 && g.v[8] == WN8030_POINTER_ID) {
                if (g.v[0] == 1 && usage == 0x31) {
                    CHECK(g.v[1] == -32767 && g.v[2] == 32767 && g.v[7] == 16 && g.v[9] == 2 && (value & 4));
                    CHECK(g.v[6] == 0x13 && g.v[5] == 13);
                    CHECK((g.v[2] - g.v[1]) * 1000 / (g.v[4] - g.v[3]) == 828);
                    ++axes;
                } else if (g.v[0] == 1 && usage == 0x38) {CHECK(!g.v[6] && !g.v[5] && g.v[7] == 8); ++wheel;}
                else if (g.v[0] == 12 && usage == 0x238) {CHECK(!g.v[6] && !g.v[5]); ++pan;}
            }
            usage = 0;
        }
    }
    CHECK(stack.empty());
    CHECK(axes == NATIVE_COVER_POINTER && wheel == NATIVE_COVER_POINTER && pan == NATIVE_COVER_POINTER);
}
int main() {
    checkDescriptor();
    IOService provider;
    const unsigned baseline = liveObjects;
    // Cleanup includes partially started devices, including an installed gate but no report buffer.
    for (unsigned failure = 0; failure < 3; ++failure) {
        failCapacity = failure == 0; failGateAdd = failure == 1; failSuperStart = failure == 2;
        auto cover = new ShengKeyboardCover;
        CHECK(!cover->start(&provider)); cover->release(); CHECK(liveObjects == baseline);
    }
    failCapacity = failGateAdd = failSuperStart = false;
    auto cover = new ShengKeyboardCover; CHECK(cover->start(&provider));
    unsigned allocated = allocations;
    const uint8_t key[9] = {5, 2, 0, 4, 0, 0, 0, 0, 0}, consumer[3] = {6, 0xe9, 0};
    for (unsigned i = 0; i < 1000; ++i) {cover->submit(key, sizeof key); cover->submit(consumer, sizeof consumer);}
    CHECK(allocations == allocated && reports.size() == 2000);
    for (unsigned i = 0; i < reports.size(); ++i) {
        CHECK(descriptors[i] == descriptors[0]);
        CHECK(reports[i] == (i & 1 ? std::vector<uint8_t>(consumer, consumer + 3) : std::vector<uint8_t>(key, key + 9)));
    }
    // Reentrant input cannot corrupt the report being read by an IOHID callback.
    reportCallback = [&] {cover->submit(consumer, sizeof consumer);};
    cover->submit(key, sizeof key); reportCallback = nullptr;
    CHECK(reports.size() == 2001 && reports.back() == std::vector<uint8_t>(key, key + 9));
    CHECK(native_keyboard_hid_stats[2] == 0);
    // Independent producer threads share one descriptor through the gate.
    std::thread first([&] {for (unsigned i = 0; i < 500; ++i) cover->submit(key, sizeof key);});
    std::thread second([&] {for (unsigned i = 0; i < 500; ++i) cover->submit(consumer, sizeof consumer);});
    first.join(); second.join();
    CHECK(reports.size() == 3001 && allocations == allocated);
    for (unsigned i = 2001; i < reports.size(); ++i) CHECK(reports[i].size() == (reports[i][0] == 5 ? 9 : 3));
#if NATIVE_COVER_POINTER
    // The touchpad report carries no time; the device stamps each one as it arrives. A finger whose lift was never reported and
    // that lands far away after a pause starts from there instead of moving the pointer by the whole distance.
    auto touch = [&](uint64_t ms, uint16_t x) {
        uint8_t pad[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID, 0, 7, 3, uint8_t(x), uint8_t(x >> 8), 0xe8, 0x03};
        pad[WN8030_TOUCHPAD_REPORT - 1] = 1;
        hostClockNs = ms * 1000000;
        const size_t before = reports.size();
        cover->submit(pad, sizeof pad);
        return reports.size() == before ? 0 : int16_t(reports.back()[2] | reports.back()[3] << 8);
    };
    CHECK(touch(1000, 1000) == 0);
    CHECK(touch(1013, 1013) == 13);
    CHECK(touch(1163, 2500) == 0);   // 150 ms later, 1487 counts away
    CHECK(touch(1176, 2504) == 4);
    CHECK(reports.back().size() == WN8030_POINTER_REPORT && reports.back()[0] == WN8030_POINTER_ID);
    // The timing record goes out with the first touchpad report and then at most once a second of report time, as 32-bit
    // little-endian words: layout 1, reports, pointer reports sent, restarts, the gap buckets, then the controller's counters.
    auto record = [&] {
        const auto &bytes = cover->dataProperties.at("ShengTouchpadTiming");
        std::vector<uint32_t> words(bytes.size() / 4);
        std::memcpy(words.data(), bytes.data(), words.size() * 4);
        return words;
    };
    auto words = record();
    CHECK(words.size() == 4 + WN8030_GAP_BUCKETS + 17 && words[0] == 1 && words[1] == 1 && words[2] == 0);
    native_keyboard_stats[6] = 1234;
    CHECK(touch(2200, 2510) == 0);   // over a second after the first record, and 1024 ms after the last report: a new touch
    words = record();
    CHECK(words[1] == 5 && words[2] == 2 && words[3] == 2);
    CHECK(words[4 + 1] == 2 && words[4 + 6] == 1 && words[4 + 7] == 1);   // 13 ms twice, 150 ms, 1024 ms
    CHECK(words[4 + WN8030_GAP_BUCKETS + 6] == 1234);
    CHECK(touch(2213, 2516) == 6);
    CHECK(record()[1] == 5);         // within the second: the record is not sent again
    // The probe has the record sent with each keep-awake command too, so that it follows the controller's counters while no touchpad
    // report arrives: an idle cover and one that stopped answering then differ in what `ioreg` shows.
    native_keyboard_stats[6] = 4321; hostClockNs = 14213ull * 1000000;
    const size_t beforeTick = reports.size();
    sheng_keyboard_cover_tick(cover);
    words = record();
    CHECK(words[1] == 6 && words[4 + WN8030_GAP_BUCKETS + 6] == 4321 && reports.size() == beforeTick);   // six touchpad reports so far
    // Three or more fingers on the touchpad are a swipe, not a pointer. The cover's reports hold three finger slots; pad4 fills all
    // three with contact ids 1, 2 and 3 side by side (X x-100, x, x+100, all at Y y) and states the contact count: 3, as the cover
    // sends three fingers, or 4, as a cover that split a frame would.
    auto pad4 = [&](ShengKeyboardCover *device, uint64_t ms, uint8_t count, uint16_t x, uint16_t y, uint8_t buttons) {
        uint8_t pad[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID, buttons};
        for (unsigned f = 0; f < 3; ++f) {
            uint8_t *p = pad + 2 + 6 * f;
            const uint16_t fx = uint16_t(x + 100 * (int(f) - 1));
            p[0] = 7; p[1] = uint8_t(f + 1); p[2] = uint8_t(fx); p[3] = uint8_t(fx >> 8); p[4] = uint8_t(y); p[5] = uint8_t(y >> 8);
        }
        pad[WN8030_TOUCHPAD_REPORT - 1] = count;
        hostClockNs = ms * 1000000;
        device->submit(pad, sizeof pad);
    };
    // The fingers leave: a report with a contact count and no contact touching. (A report with count 0 is the rest of a frame and
    // does not end a swipe.)
    auto lift = [&](ShengKeyboardCover *device, uint64_t ms) {
        uint8_t pad[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID};
        pad[WN8030_TOUCHPAD_REPORT - 1] = 3;
        hostClockNs = ms * 1000000;
        device->submit(pad, sizeof pad);
    };
    auto moves = [&](const std::vector<uint8_t> &r) {   // a pointer report with displacement or scroll
        return r[0] == WN8030_POINTER_ID && (r[2] || r[3] || r[4] || r[5] || r[6] || r[7]);
    };
    {   // A click held by one finger is released when the swipe starts, not left as a drag, though the pad stays pressed under the
        // three fingers: one pointer report lets go of the button, and nothing presses it again while the swipe lasts.
        uint8_t one[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID, 1, 7, 1, 0xe8, 0x03, 0xe8, 0x03};
        one[WN8030_TOUCHPAD_REPORT - 1] = 1;
        hostClockNs = 14400ull * 1000000;
        cover->submit(one, sizeof one);
        CHECK(reports.back().size() == WN8030_POINTER_REPORT && reports.back()[0] == WN8030_POINTER_ID && reports.back()[1] == 1);
        const size_t before = reports.size();
        for (unsigned i = 0; i < 4; ++i) pad4(cover, 14413 + 13 * i, 4, uint16_t(1000 - 20 * i), 1000, 1);
        lift(cover, 14465);
        unsigned pointers = 0;
        for (size_t i = before; i < reports.size(); ++i) {
            CHECK(reports[i][0] == WN8030_POINTER_ID && reports[i][1] == 0 && !moves(reports[i]));
            ++pointers;
        }
        CHECK(pointers == 1);
    }
    {   // Swipes, on a device of their own: what its log keeps of its first wide reports and first swipes, and the recognizer's
        // counts in the swipe lines, then come from this case alone.
        auto swiper = new ShengKeyboardCover; CHECK(swiper->start(&provider));
        allocated = allocations;   // its report buffer; the reports themselves allocate nothing
        const size_t logged = logLines.size();
        const auto lines = [&](const char *part) {   // the lines this case logged with part in them
            return std::count_if(logLines.begin() + logged, logLines.end(),
                                 [&](const std::string &s) {return s.find(part) != std::string::npos;});
        };
        const auto first = [&](const char *part) {   // the first of them
            const auto at = std::find_if(logLines.begin() + logged, logLines.end(),
                                         [&](const std::string &s) {return s.find(part) != std::string::npos;});
            return at == logLines.end() ? std::string() : *at;
        };
        // 13 reports of three fingers (contact count 4 unless given) 13 ms apart from (x, y), moving (dx, dy) each, then the fingers
        // leave. Every report the device sends meanwhile is a keyboard report (the pointer has nothing to let go of); they are returned.
        using Reports = std::vector<std::vector<uint8_t>>;
        auto swipe = [&](uint64_t ms, int x, int y, int dx, int dy, uint8_t count = 4) {
            const size_t before = reports.size();
            for (int i = 0; i < 13; ++i) pad4(swiper, ms + 13 * i, count, uint16_t(x + dx * i), uint16_t(y + dy * i), 0);
            lift(swiper, ms + 13 * 13);
            for (size_t i = before; i < reports.size(); ++i) CHECK(reports[i][0] == WN8030_KEYBOARD_ID && reports[i].size() == 9);
            return Reports(reports.begin() + before, reports.end());
        };
        const uint8_t held[9] = {5, 2, 0, 4, 0, 0, 0, 0, 0}, none[9] = {5}, full[9] = {5, 0, 0, 4, 5, 6, 7, 8, 9};
        // To the left: Control + Right Arrow (next space) on top of the keys held, then the keys held again.
        swiper->submit(held, sizeof held);
        CHECK(swipe(20000, 2000, 1000, -50, 0) == (Reports{{5, 3, 0, 4, 0x4f, 0, 0, 0, 0}, {5, 2, 0, 4, 0, 0, 0, 0, 0}}));
        // To the right: Control + Left Arrow (previous space). Up: Control + Up Arrow (Mission Control).
        swiper->submit(none, sizeof none);
        CHECK(swipe(21000, 1000, 1000, 50, 0) == (Reports{{5, 1, 0, 0x50, 0, 0, 0, 0, 0}, {5, 0, 0, 0, 0, 0, 0, 0, 0}}));
        CHECK(swipe(22000, 1500, 800, 0, 40) == (Reports{{5, 1, 0, 0x52, 0, 0, 0, 0, 0}, {5, 0, 0, 0, 0, 0, 0, 0, 0}}));
        // With all six key slots taken there is no room for the arrow: nothing is sent, and the swipe line says so.
        swiper->submit(full, sizeof full);
        CHECK(swipe(23000, 2000, 1000, -50, 0).empty());
        swiper->submit(none, sizeof none);
        CHECK(swipe(24000, 2000, 1000, -50, 0).size() == 2);   // a fifth swipe
        // A sixth in the form the cover sends (count 3, measured on cd30): the same shortcut, no wide report.
        CHECK(swipe(25000, 2000, 1000, -50, 0, 3) == (Reports{{5, 1, 0, 0x4f, 0, 0, 0, 0, 0}, {5, 0, 0, 0, 0, 0, 0, 0, 0}}));
        // Each swipe line carries the swipes and the wide reports (contact count above three) the recognizer has counted: 13 wide
        // reports a swipe of count 4, the action on the 11th (12th up).
        CHECK(lines("sheng keyboard: three-finger swipe") == 6);
        CHECK(lines("sheng keyboard: three-finger swipe, next space (swipes 1, wide reports 11)\n") == 1);
        CHECK(lines("sheng keyboard: three-finger swipe, previous space (swipes 2, wide reports 24)\n") == 1);
        CHECK(lines("sheng keyboard: three-finger swipe, Mission Control (swipes 3, wide reports 38)\n") == 1);
        CHECK(lines("sheng keyboard: three-finger swipe, next space, not sent (swipes 4, wide reports 50)\n") == 1);
        CHECK(lines("sheng keyboard: three-finger swipe, next space (swipes 5, wide reports 63)\n") == 1);
        CHECK(lines("sheng keyboard: three-finger swipe, next space (swipes 6, wide reports 65)\n") == 1);
        // The touchpad reports as the device took them (processed): the first four wide ones and the one after each (which is not
        // counted as wide), all in the first swipe; then the report that ended each of the first four swipes and the one after it.
        CHECK(lines("sheng keyboard: touchpad report (processed) with ") == 16);
        CHECK(lines(" contacts: ") == 4 && lines(" (the one after): ") == 4);
        CHECK(lines(" (swipe end): ") == 4 && lines(" (after the end): ") == 4);
        CHECK(first(" contacts: ") == "sheng keyboard: touchpad report (processed) with 4 contacts: 190007016c07e8030702d007e80307033408e80304\n");
        CHECK(first(" (swipe end): ") == "sheng keyboard: touchpad report (processed) with 3 contacts (swipe end): 19" + std::string(38, '0') + "03\n");
        CHECK(first(" (after the end): ") == "sheng keyboard: touchpad report (processed) with 4 contacts (after the end): 190007018403e8030702e803e80307034c04e80304\n");
        swiper->stop(&provider); swiper->release();
    }
    {   // Three fingers do not scroll (they swipe); two fingers do.
        bool scrolled = false;
        for (unsigned i = 0; i < 5; ++i) {
            const size_t before = reports.size();
            pad4(cover, 15000 + 13 * i, 3, 1000, uint16_t(1000 + 50 * i), 0);
            for (size_t j = before; j < reports.size(); ++j) scrolled = scrolled || (reports[j][0] == WN8030_POINTER_ID && reports[j][6]);
        }
        CHECK(!scrolled);
        lift(cover, 15100);
        for (unsigned i = 0; i < 5; ++i) {
            uint8_t two[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID, 0};
            for (unsigned f = 0; f < 2; ++f) {
                uint8_t *q = two + 2 + 6 * f;
                const uint16_t fx = uint16_t(1000 + 100 * f), fy = uint16_t(1000 + 50 * i);
                q[0] = 7; q[1] = uint8_t(f + 1); q[2] = uint8_t(fx); q[3] = uint8_t(fx >> 8); q[4] = uint8_t(fy); q[5] = uint8_t(fy >> 8);
            }
            two[WN8030_TOUCHPAD_REPORT - 1] = 2;
            hostClockNs = (15200ull + 13 * i) * 1000000;
            const size_t before = reports.size();
            cover->submit(two, sizeof two);
            for (size_t j = before; j < reports.size(); ++j) scrolled = scrolled || (reports[j][0] == WN8030_POINTER_ID && reports[j][6]);
        }
        CHECK(scrolled);
        lift(cover, 15300);
    }
    const uint8_t released[9] = {5, 0, 0, 0, 0, 0, 0, 0, 0};
    cover->submit(released, sizeof released);
    const size_t stamped = reports.size();
#else
    sheng_keyboard_cover_tick(cover);   // nothing to send without the pointer record
    const size_t stamped = 3001;
    CHECK(reports.size() == stamped);
#endif
    cover->stop(&provider); cover->submit(key, sizeof key);
    CHECK(reports.size() == stamped && allocations == allocated);
    cover->release(); CHECK(liveObjects == baseline);
    std::printf("PASS keyboard HID (%s): %u checks\n", NATIVE_COVER_POINTER ? "macOS" : "iPadOS", checks);
}
