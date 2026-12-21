/*
 * Unit tests for Layered's widescreen GIF packet rewriter (port/widescreen.cpp).
 */

#include "widescreen.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

constexpr int kOfx = 1728 << 4;
constexpr int kOfy = 1936 << 4;

u32 FloatBits(float f) {
    u32 bits;
    std::memcpy(&bits, &f, 4);
    return bits;
}

void PushTag(std::vector<u32>& pkt, u32 nloop, bool eop, bool pre, u32 prim, u32 flg, u32 nreg, u64 regs) {
    const u64 lo = u64(nloop) | (u64(eop) << 15) | (u64(pre) << 46) | (u64(prim & 0x7FFu) << 47) |
                   (u64(flg & 3u) << 58) | (u64(nreg & 0xFu) << 60);
    pkt.push_back(u32(lo));
    pkt.push_back(u32(lo >> 32));
    pkt.push_back(u32(regs));
    pkt.push_back(u32(regs >> 32));
}

void PushAD(std::vector<u32>& pkt, u32 addr, u64 val) {
    pkt.push_back(u32(val));
    pkt.push_back(u32(val >> 32));
    pkt.push_back(addr);
    pkt.push_back(0);
}

void PushUVPacked(std::vector<u32>& pkt, int u, int v) {
    pkt.push_back(u32(u & 0x3FFF));
    pkt.push_back(u32(v & 0x3FFF));
    pkt.push_back(0);
    pkt.push_back(0);
}

void PushSTPacked(std::vector<u32>& pkt, float s, float t, float q) {
    pkt.push_back(FloatBits(s));
    pkt.push_back(FloatBits(t));
    pkt.push_back(FloatBits(q));
    pkt.push_back(0);
}

void PushXYZPacked(std::vector<u32>& pkt, int x, int y, u32 z = 0) {
    pkt.push_back(u32(x & 0xFFFF));
    pkt.push_back(u32(y & 0xFFFF));
    pkt.push_back(z);
    pkt.push_back(0);
}

u64 Xyz2Val(int x, int y, u32 z = 0) {
    return u64(x & 0xFFFF) | (u64(y & 0xFFFF) << 16) | (u64(z) << 32);
}

u64 UvVal(int u, int v) {
    return u64(u & 0x3FFF) | (u64(v & 0x3FFF) << 16);
}

void TestHalfTexelUvNormalization() {
    using layered::widescreen::Draw;
    using layered::widescreen::RewritePacketForTest;

    // PACKED sprite: normal, flipped X, font 12x12 V (.25/.50), 1-texel constant, integer untouched.
    std::vector<u32> pkt;
    // Sprite 1: normal (u = 236.5..256.5, v = 28.5..52.5)
    PushTag(pkt, 2, false, true, 0x156u, 0, 2, 0x53u);  // UV, XYZ2
    PushUVPacked(pkt, 236 * 16 + 8, 28 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 100 * 16, kOfy + 20 * 16);
    PushUVPacked(pkt, 256 * 16 + 8, 52 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 120 * 16, kOfy + 44 * 16);

    // Sprite 2: flipped X (u = 255.5..0.5, v = 28.5..52.5)
    PushTag(pkt, 2, false, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(pkt, 255 * 16 + 8, 28 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 320 * 16, kOfy + 180 * 16);
    PushUVPacked(pkt, 0 * 16 + 8, 52 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 520 * 16, kOfy + 204 * 16);

    // Sprite 3: 12x12 font foreground (u = 12.5..24.5, v = 129.25..140.50)
    PushTag(pkt, 2, false, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(pkt, 12 * 16 + 8, 129 * 16 + 4);
    PushXYZPacked(pkt, kOfx + 100 * 16, kOfy + 60 * 16);
    PushUVPacked(pkt, 24 * 16 + 8, 140 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 112 * 16, kOfy + 72 * 16);

    // Sprite 4: 1-texel constant (u = 10.5..10.5, v = 20.5..20.5) must stay untouched
    PushTag(pkt, 2, false, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(pkt, 10 * 16 + 8, 20 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 200 * 16, kOfy + 60 * 16);
    PushUVPacked(pkt, 10 * 16 + 8, 20 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 220 * 16, kOfy + 80 * 16);

    // Sprite 5: integer UVs (u = 0..16, v = 0..16) must stay untouched
    PushTag(pkt, 2, true, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(pkt, 0, 0);
    PushXYZPacked(pkt, kOfx + 240 * 16, kOfy + 60 * 16);
    PushUVPacked(pkt, 16 * 16, 16 * 16);
    PushXYZPacked(pkt, kOfx + 256 * 16, kOfy + 76 * 16);

    RewritePacketForTest(pkt.data(), u32(pkt.size() / 4), 0.75f, 1.0f, Draw::kMenu);

    // Sprite 1 UVs (qwords 1 and 3 -> words 4,5 and 12,13)
    CHECK(pkt[4] == u32(236 * 16) && pkt[5] == u32(28 * 16));
    CHECK(pkt[12] == u32(256 * 16) && pkt[13] == u32(52 * 16));
    // Sprite 2 flipped UVs (tag qword 5, data qwords 6 and 8 -> words 24,25 and 32,33)
    CHECK(pkt[24] == u32(255 * 16) && pkt[25] == u32(28 * 16));
    CHECK(pkt[32] == u32(0) && pkt[33] == u32(52 * 16));
    // Sprite 3 font UVs (tag qword 10, data qwords 11 and 13 -> words 44,45 and 52,53)
    CHECK(pkt[44] == u32(12 * 16) && pkt[45] == u32(128 * 16 + 12));
    CHECK(pkt[52] == u32(24 * 16) && pkt[53] == u32(140 * 16));
    // Sprite 4 constant 1-texel UVs untouched (tag qword 15, data qwords 16 and 18 -> words 64,65 and 72,73)
    CHECK(pkt[64] == u32(10 * 16 + 8) && pkt[65] == u32(20 * 16 + 8));
    CHECK(pkt[72] == u32(10 * 16 + 8) && pkt[73] == u32(20 * 16 + 8));
    // Sprite 5 integer UVs untouched (tag qword 20, data qwords 21 and 23 -> words 84,85 and 92,93)
    CHECK(pkt[84] == 0u && pkt[85] == 0u);
    CHECK(pkt[92] == u32(16 * 16) && pkt[93] == u32(16 * 16));

    // A+D encoding
    std::vector<u32> ad;
    PushTag(ad, 5, true, false, 0, 0, 1, 0xEu);
    PushAD(ad, 0x00u, 0x156u);
    PushAD(ad, 0x03u, UvVal(12 * 16 + 8, 129 * 16 + 4));
    PushAD(ad, 0x05u, Xyz2Val(kOfx + 100 * 16, kOfy + 60 * 16));
    PushAD(ad, 0x03u, UvVal(24 * 16 + 8, 140 * 16 + 8));
    PushAD(ad, 0x05u, Xyz2Val(kOfx + 112 * 16, kOfy + 72 * 16));
    RewritePacketForTest(ad.data(), u32(ad.size() / 4), 0.75f, 1.0f, Draw::kMenu);
    CHECK((ad[8] & 0x3FFFu) == u32(12 * 16));
    CHECK(((ad[8] >> 16) & 0x3FFFu) == u32(128 * 16 + 12));
    CHECK((ad[16] & 0x3FFFu) == u32(24 * 16));
    CHECK(((ad[16] >> 16) & 0x3FFFu) == u32(140 * 16));

    // REGLIST encoding: UV (3), XYZ2 (5), UV (3), XYZ2 (5) -> 2 qwords after tag
    std::vector<u32> rl;
    PushTag(rl, 2, true, true, 0x156u, 1, 2, 0x53u);
    rl.push_back(u32(UvVal(240 * 16 + 8, 16 * 16 + 8)));
    rl.push_back(0u);
    rl.push_back(u32(Xyz2Val(kOfx + 100 * 16, kOfy + 60 * 16)));
    rl.push_back(0u);
    rl.push_back(u32(UvVal(252 * 16 + 8, 28 * 16 + 8)));
    rl.push_back(0u);
    rl.push_back(u32(Xyz2Val(kOfx + 112 * 16, kOfy + 72 * 16)));
    rl.push_back(0u);
    RewritePacketForTest(rl.data(), u32(rl.size() / 4), 0.75f, 1.0f, Draw::kMenu);
    CHECK((rl[4] & 0x3FFFu) == u32(240 * 16));
    CHECK(((rl[4] >> 16) & 0x3FFFu) == u32(16 * 16));
    CHECK((rl[8] & 0x3FFFu) == u32(252 * 16));
    CHECK(((rl[8] >> 16) & 0x3FFFu) == u32(28 * 16));
}

void TestMenuPerspectiveShadowSkipped() {
    using layered::widescreen::Draw;
    using layered::widescreen::RewritePacketForTest;

    std::vector<u32> pkt;
    // Perspective 3D AC floor shadow: prim = 0x5C (TRIANGLE_STRIP | IIP | TME | ABE, FST=0), Q = 0.02.
    PushTag(pkt, 3, false, true, 0x5Cu, 0, 2, 0x52u);  // ST, XYZ2
    PushSTPacked(pkt, 0.0f, 0.0f, 0.02f);
    PushXYZPacked(pkt, kOfx + 200 * 16, kOfy + 160 * 16, 12345u);
    PushSTPacked(pkt, 0.02f, 0.0f, 0.02f);
    PushXYZPacked(pkt, kOfx + 280 * 16, kOfy + 160 * 16, 12345u);
    PushSTPacked(pkt, 0.0f, 0.02f, 0.02f);
    PushXYZPacked(pkt, kOfx + 200 * 16, kOfy + 200 * 16, 12345u);

    // 2D UV triangle strip (prim = 0x14C, FST=1) must still be placed.
    PushTag(pkt, 2, false, true, 0x14Cu, 0, 2, 0x53u);
    PushUVPacked(pkt, 0, 0);
    PushXYZPacked(pkt, kOfx + 100 * 16, kOfy + 40 * 16);
    PushUVPacked(pkt, 16 * 16, 0);
    PushXYZPacked(pkt, kOfx + 200 * 16, kOfy + 40 * 16);

    // 2D UV blended triangle strip (prim = 0x15C, FST=1) must still be placed.
    PushTag(pkt, 2, true, true, 0x15Cu, 0, 2, 0x53u);
    PushUVPacked(pkt, 0, 0);
    PushXYZPacked(pkt, kOfx + 500 * 16, kOfy + 40 * 16);
    PushUVPacked(pkt, 16 * 16, 0);
    PushXYZPacked(pkt, kOfx + 540 * 16, kOfy + 40 * 16);

    RewritePacketForTest(pkt.data(), u32(pkt.size() / 4), 0.75f, 1.0f, Draw::kMenu);

    // Shadow vertices untouched (tag qword 0; XYZ at qwords 2, 4, 6 -> words 8, 16, 24).
    CHECK(pkt[8] == u32(kOfx + 200 * 16));
    CHECK(pkt[16] == u32(kOfx + 280 * 16));
    CHECK(pkt[24] == u32(kOfx + 200 * 16));

    // 0x14C placed: 100 -> 320 + (100 - 320) * 0.75 = 155; 200 -> 230.
    // Tag qword 7; XYZ at qwords 9, 11 -> words 36, 44.
    CHECK(pkt[36] == u32(kOfx + 155 * 16));
    CHECK(pkt[44] == u32(kOfx + 230 * 16));

    // 0x15C placed: 500 -> 320 + 180 * 0.75 = 455; 540 -> 320 + 220 * 0.75 = 485.
    // Tag qword 12; XYZ at qwords 14, 16 -> words 56, 64.
    CHECK(pkt[56] == u32(kOfx + 455 * 16));
    CHECK(pkt[64] == u32(kOfx + 485 * 16));
}

void TestPath2PersistentOffsets() {
    using layered::widescreen::FilterPath2PacketForTest;

    int ofx[2] = {kOfx, kOfx};
    int ofy[2] = {kOfy, kOfy};

    // Packet 1 switches XYOFFSET_1 to offscreen (2016, 2016) and draws a 64x64 sprite (prim = 0x006).
    std::vector<u32> p1;
    PushTag(p1, 1, false, false, 0, 0, 1, 0xEu);
    PushAD(p1, 0x18u, u64(2016 << 4) | (u64(2016 << 4) << 32));
    PushTag(p1, 2, true, true, 0x006u, 0, 1, 0x5u);
    PushXYZPacked(p1, (2016 << 4) + 0, (2016 << 4) + 0);
    PushXYZPacked(p1, (2016 << 4) + 64 * 16, (2016 << 4) + 64 * 16);
    FilterPath2PacketForTest(p1.data(), u32(p1.size() / 4), 0.75f, 1.0f, ofx, ofy);
    CHECK(ofx[0] == (2016 << 4) && ofy[0] == (2016 << 4));
    CHECK(ofx[1] == kOfx && ofy[1] == kOfy);
    CHECK(p1[12] == u32(2016 << 4));
    CHECK(p1[16] == u32((2016 << 4) + 64 * 16));

    // Packet 2 draws a CTXT=0 FST=1 sprite while XYOFFSET_1 is still offscreen -> untouched.
    std::vector<u32> p2;
    PushTag(p2, 2, true, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(p2, 0, 0);
    PushXYZPacked(p2, kOfx + 328 * 16, kOfy + 34 * 16);
    PushUVPacked(p2, 312 * 16, 92 * 16);
    PushXYZPacked(p2, kOfx + 640 * 16, kOfy + 126 * 16);
    FilterPath2PacketForTest(p2.data(), u32(p2.size() / 4), 0.75f, 1.0f, ofx, ofy);
    CHECK(p2[8] == u32(kOfx + 328 * 16));
    CHECK(p2[16] == u32(kOfx + 640 * 16));

    // Packet 3 restores XYOFFSET_1 to (1728, 1936) and emits the shop backdrop (328,34)-(640,126).
    std::vector<u32> p3;
    PushTag(p3, 1, false, false, 0, 0, 1, 0xEu);
    PushAD(p3, 0x18u, u64(kOfx) | (u64(kOfy) << 32));
    PushTag(p3, 2, true, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(p3, 0, 0);
    PushXYZPacked(p3, kOfx + 328 * 16, kOfy + 34 * 16);
    PushUVPacked(p3, 312 * 16, 92 * 16);
    PushXYZPacked(p3, kOfx + 640 * 16, kOfy + 126 * 16);
    FilterPath2PacketForTest(p3.data(), u32(p3.size() / 4), 0.75f, 1.0f, ofx, ofy);
    CHECK(ofx[0] == kOfx && ofy[0] == kOfy);
    // 328 -> 320 + 8 * 0.75 = 326; 640 -> 320 + 320 * 0.75 = 560.
    // Tag qword 2; XYZ at qwords 4, 6 -> words 16, 24.
    CHECK(p3[16] == u32(kOfx + 326 * 16));
    CHECK(p3[24] == u32(kOfx + 560 * 16));

    // Packet 4 sets odd-field interlaced XYOFFSET_1 = (1728.0, 1936.5) (0x6C00, 0x7908)
    // and emits the shop backdrop (328,34)-(640,126); it must still be placed to (326,34)-(560,126).
    std::vector<u32> p4;
    PushTag(p4, 1, false, false, 0, 0, 1, 0xEu);
    PushAD(p4, 0x18u, u64(kOfx) | (u64(kOfy + 8) << 32));
    PushTag(p4, 2, true, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(p4, 0, 0);
    PushXYZPacked(p4, kOfx + 328 * 16, kOfy + 34 * 16);
    PushUVPacked(p4, 312 * 16, 92 * 16);
    PushXYZPacked(p4, kOfx + 640 * 16, kOfy + 126 * 16);
    FilterPath2PacketForTest(p4.data(), u32(p4.size() / 4), 0.75f, 1.0f, ofx, ofy);
    CHECK(ofx[0] == kOfx && ofy[0] == kOfy + 8);
    CHECK(p4[16] == u32(kOfx + 326 * 16));
    CHECK(p4[24] == u32(kOfx + 560 * 16));
}

void TestFourThreeUntouched() {
    using layered::widescreen::Draw;
    using layered::widescreen::RewritePacketForTest;

    std::vector<u32> pkt;
    PushTag(pkt, 2, true, true, 0x156u, 0, 2, 0x53u);
    PushUVPacked(pkt, 236 * 16 + 8, 28 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 100 * 16, kOfy + 20 * 16);
    PushUVPacked(pkt, 256 * 16 + 8, 52 * 16 + 8);
    PushXYZPacked(pkt, kOfx + 120 * 16, kOfy + 44 * 16);
    const std::vector<u32> orig = pkt;

    RewritePacketForTest(pkt.data(), u32(pkt.size() / 4), 1.0f, 1.0f, Draw::kMenu);
    CHECK(pkt == orig);
}

}  // namespace

int main() {
    TestHalfTexelUvNormalization();
    TestMenuPerspectiveShadowSkipped();
    TestPath2PersistentOffsets();
    TestFourThreeUntouched();
    if (g_failures == 0) {
        std::printf("layered_widescreen_tests: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "layered_widescreen_tests: %d FAILED\n", g_failures);
    return 1;
}
