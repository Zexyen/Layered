#include "widescreen.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace layered {
namespace widescreen {
namespace {

using ps2host::hud::Anchor;

// Both games draw their 2D in a 640x224 field with XYOFFSET (1728, 1936):
// screen (320, 112) is GS (2048, 2048). Other offsets are offscreen targets.
constexpr int kOfx = 1728 << 4, kOfy = 1936 << 4;
constexpr int kCentreX = 2048 << 4, kCentreY = 2048 << 4, kHalfX = 320 << 4, kHalfY = 112 << 4;

float Bits(u32 bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

u32 Bits(float f) {
    u32 bits;
    std::memcpy(&bits, &f, 4);
    return bits;
}

/* What the 4:3 picture is brought in by: sx below 1 for a wider picture
   (Hor+), sy below 1 for a narrower one (Vert+). */
struct Scale {
    float sx = 1.0f, sy = 1.0f;
    bool active() const { return sx < 1.0f || sy < 1.0f; }
};

Scale Current() {
    Scale s{ps2host::hud::Squeeze(), std::min(1.0f, ps2host::hud::Wider())};
    if (s.sx > 0.999f) s.sx = 1.0f;     // auto: a window a pixel off 4:3
    if (s.sy > 0.999f) s.sy = 1.0f;
    return s;
}

struct Scope {
    Draw draw = Draw::kNone;
    u32 context = 0, object = 0;
    u32 anchor = 0;     // kMarker: guest address of the marker's GS x, y (s32 each), 0 for none
    bool backdrop_art = false;  // full-screen art is a backdrop (stretched), not a 4:3 picture
    bool path2_sprites_only = false;  // PATH 2 filter: only place FST=1 textured 2D sprites
};
Scope g_scope;
bool g_inline = false;      // the scope kicks the GIF's DMA itself: placed by the PATH3 filter
bool g_sending = false;     // inside SendPlaced: placed already
std::mutex g_path2_mutex;
int g_path2_ofx[2] = {kOfx, kOfx};
int g_path2_ofy[2] = {kOfy, kOfy};

struct UvRef {
    u32* word_u = nullptr;
    u32* word_v = nullptr;
    bool v_high = false;    // A+D / REGLIST UV: u and v in one word
    int u = 0, v = 0;
};

struct Vertex {
    u32* word_x;
    u32* word_y;
    bool y_high;    // A+D / REGLIST XYZ: x and y in one word
    int x, y;
    UvRef uv;
};

void SetX(const Vertex& v, int x) { *v.word_x = (*v.word_x & 0xFFFF0000u) | u32(std::clamp(x, 0, 0xFFFF)); }
void SetY(const Vertex& v, int y) {
    const u32 c = u32(std::clamp(y, 0, 0xFFFF));
    *v.word_y = v.y_high ? (*v.word_y & 0x0000FFFFu) | (c << 16) : (*v.word_y & 0xFFFF0000u) | c;
}
void SetU(const UvRef& uv, int u) {
    *uv.word_u = (*uv.word_u & ~0x3FFFu) | u32(std::clamp(u, 0, 0x3FFF));
}
void SetV(const UvRef& uv, int v) {
    const u32 c = u32(std::clamp(v, 0, 0x3FFF));
    *uv.word_v = uv.v_high ? (*uv.word_v & ~(0x3FFFu << 16)) | (c << 16) : (*uv.word_v & ~0x3FFFu) | c;
}

/* Removes PS2's +0.5 texel offset on multi-texel FST=1 sprites so shrinking X
   over 4:3 (tex_per_px > 1.05) does not wrap or sample adjacent atlas cells. */
void NormalizeSpriteUv(const std::vector<Vertex>& verts, u32 prim) {
    if ((prim & 0x117u) != 0x116u) return;
    for (std::size_t i = 0; i + 1 < verts.size(); i += 2) {
        const UvRef& a = verts[i].uv;
        const UvRef& b = verts[i + 1].uv;
        if (a.word_u && b.word_u && a.word_u != b.word_u &&
            std::abs(b.u - a.u) >= 16 && (a.u & 15) == 8 && (b.u & 15) == 8) {
            SetU(a, a.u - 8);
            SetU(b, b.u - 8);
        }
        if (a.word_v && b.word_v && a.word_v != b.word_v) {
            const bool half_both = std::abs(b.v - a.v) >= 16 && (a.v & 15) == 8 && (b.v & 15) == 8;
            const bool font_v = b.v > a.v && (a.v & 15) == 4 && (b.v & 15) == 8 && a.v >= 8;
            if (half_both || font_v) {
                SetV(a, a.v - 8);
                SetV(b, b.v - 8);
            }
        }
    }
}

/* A cockpit's x: its sides move out in the same shape as the HUD they frame
   (AP left, radar right), and the middle stretches to fill the gap. 250 because
   the widest side panels end at 248, a panel split by the edge gets skewed. */
int CockpitX(int x, float k) {
    constexpr int kSide = 250 << 4, kLeft = kCentreX - kHalfX, kRight = kCentreX + kHalfX;
    if (x <= kLeft + kSide) return ps2host::hud::PlaceGs(x, kCentreX, kHalfX, k, Anchor::kLeft);
    if (x >= kRight - kSide) return ps2host::hud::PlaceGs(x, kCentreX, kHalfX, k, Anchor::kRight);
    return int(std::lround(kCentreX + (x - kCentreX) * (kHalfX - kSide * k) / (kHalfX - kSide)));
}

int About(int x, int centre, float k) { return int(std::lround(centre + (x - centre) * k)); }

/* One primitive group (same PRIM and texture) placed. */
void Place(const std::vector<Vertex>& verts, const Scale& s, const Scope& scope, u32 prim, bool persp_q) {
    if (verts.empty()) return;
    if (scope.path2_sprites_only && (prim & 0x117u) != 0x116u) return;
    // Menus project the AC's floor shadow (FST=0, Q != 1) with the already-widened
    // 3D menu camera and submit it through MenuSend; leave it alone so X is not scaled twice.
    if (scope.draw == Draw::kMenu && (prim & 7u) != 6u && persp_q) return;
    if (scope.draw == Draw::kCockpit) {
        // y stays as it is, so in a picture narrower than 4:3 the cockpit still reaches the top and bottom
        for (const auto& v : verts) SetX(v, CockpitX(v.x, s.sx));
        return;
    }
    int x0 = verts[0].x, x1 = x0, y0 = verts[0].y, y1 = y0;
    for (const auto& v : verts) {
        x0 = std::min(x0, v.x), x1 = std::max(x1, v.x);
        y0 = std::min(y0, v.y), y1 = std::max(y1, v.y);
    }
    const float px0 = (x0 - kOfx) / 16.0f, px1 = (x1 - kOfx) / 16.0f;
    const float py0 = (y0 - kOfy) / 16.0f, py1 = (y1 - kOfy) / 16.0f;

    // Fills across the whole width (fades, flashes, clears) and backdrops
    // (Silent Line's title layers: strips, some running past both edges)
    // cover the wider picture; a full-screen sprite of 4:3 art (the splash
    // pictures) keeps its shape.
    const bool art = (prim & 0x10u) != 0 && (prim & 7u) == 6u;
    if (px0 <= 2.0f && px1 >= 638.0f && (!art || scope.backdrop_art || px0 < -2.0f || px1 > 642.0f)) return;
    // shortcut: AC3's briefing tiles its backdrop with 128x48 sprites on a 128-px grid (5x5); another
    // tiled backdrop needs its own size here, or a look at the whole packet instead of one group.
    if (scope.backdrop_art && art && px1 - px0 == 128.0f && py1 - py0 == 48.0f && int(px0) % 128 == 0) return;

    if (scope.draw == Draw::kMarker) {
        if ((prim & 7u) != 6u) return;      // lines and polygons are projected from the 3D already
        // A marker with a known anchor shrinks about it as a whole (its pieces
        // and label keep their 4:3 layout); otherwise each sprite about its centre.
        // shortcut: only Silent Line's lock markers have an anchor, give AC3's one if they look spread.
        int ax = 0, ay = 0;
        if (scope.anchor) {
            ps2host::Memory& mem = ps2host::GuestMemory();
            ax = int(mem.Read(scope.anchor, 4)), ay = int(mem.Read(scope.anchor + 4, 4));
        }
        for (std::size_t i = 0; i + 1 < verts.size(); i += 2) {
            const int cx = scope.anchor ? ax : (verts[i].x + verts[i + 1].x) / 2;
            const int cy = scope.anchor ? ay : (verts[i].y + verts[i + 1].y) / 2;
            for (std::size_t j = i; j < i + 2; ++j) {
                SetX(verts[j], About(verts[j].x, cx, s.sx));
                SetY(verts[j], About(verts[j].y, cy, s.sy));
            }
        }
        NormalizeSpriteUv(verts, prim);
        return;
    }

    Anchor anchor = Anchor::kCentre;
    if (scope.draw == Draw::kHud) {
        ps2host::hud::ElementId id;
        id.context = scope.context;
        id.object = scope.object;
        ps2host::hud::CellOf(0.5f * (px0 + px1), 0.5f * (py0 + py1), id.cell);
        ps2host::hud::Seen(id);
        anchor = ps2host::hud::AnchorOf(id);
        if (ps2host::hud::Hidden(id)) {
            for (const auto& v : verts) SetX(v, x0);
            return;
        }
        if (anchor == Anchor::kStretch) return;
    }
    for (const auto& v : verts) {
        if (s.sx < 1.0f) SetX(v, ps2host::hud::PlaceGs(v.x, kCentreX, kHalfX, s.sx, anchor));
        if (s.sy < 1.0f) SetY(v, About(v.y, kCentreY, s.sy));
    }
    NormalizeSpriteUv(verts, prim);
}

/* SCISSOR_1/2 of a clipped panel, brought in about the middle like the 2D. */
u64 PlaceScissor(u64 v, const Scale& s) {
    int x0 = int(v & 0x7FF), x1 = int((v >> 16) & 0x7FF), y0 = int((v >> 32) & 0x7FF), y1 = int((v >> 48) & 0x7FF);
    if (s.sx < 1.0f && !(x0 <= 1 && x1 >= 639)) {
        x0 = std::clamp(int(std::floor(320.0f + (x0 - 320.0f) * s.sx)), 0, 2047);
        x1 = std::clamp(int(std::ceil(320.0f + (x1 + 1 - 320.0f) * s.sx)) - 1, x0, 2047);
    }
    if (s.sy < 1.0f && !(y0 <= 1 && y1 >= 223)) {
        y0 = std::clamp(int(std::floor(112.0f + (y0 - 112.0f) * s.sy)), 0, 2047);
        y1 = std::clamp(int(std::ceil(112.0f + (y1 + 1 - 112.0f) * s.sy)) - 1, y0, 2047);
    }
    return u64(x0) | u64(x1) << 16 | u64(y0) << 32 | u64(y1) << 48;
}

/* Walks a GIF packet (tags, PACKED, REGLIST, IMAGE) placing its vertices. */
void Rewrite(u32* words, u32 qwords, const Scale& s, const Scope& scope,
             int* ofx_state = nullptr, int* ofy_state = nullptr) {
    static thread_local std::vector<Vertex> group;
    group.clear();
    int local_ofx[2] = {kOfx, kOfx};
    int local_ofy[2] = {kOfy, kOfy};
    int* ofx = ofx_state ? ofx_state : local_ofx;
    int* ofy = ofy_state ? ofy_state : local_ofy;
    u32 prim = 0;
    UvRef cur_uv{};
    float q_cur = 1.0f;
    bool group_persp_q = false;
    auto flush = [&] {
        const int ctxt = int((prim >> 9) & 1u);
        if ((ofx[ctxt] & ~15) == kOfx && (ofy[ctxt] & ~15) == kOfy) Place(group, s, scope, prim, group_persp_q);
        group.clear();
        cur_uv = {};
        group_persp_q = false;
    };
    auto is_xyz = [](u32 reg) { return reg == 0x4u || reg == 0x5u || reg == 0xCu || reg == 0xDu; };
    auto note_q = [&] {
        if ((prim & 0x10u) != 0 && (prim & 0x100u) == 0 && q_cur != 0.0f && std::fabs(q_cur - 1.0f) > 1e-4f) {
            group_persp_q = true;
        }
    };

    u32 qi = 0;
    while (qi < qwords) {
        const u32* tag = words + qi * 4;
        const u64 lo = u64(tag[0]) | u64(tag[1]) << 32;
        const u64 regs = u64(tag[2]) | u64(tag[3]) << 32;
        ++qi;
        const u32 nloop = u32(lo & 0x7FFF), flg = u32(lo >> 58 & 3);
        u32 nreg = u32(lo >> 60 & 0xF);
        if (!nreg) nreg = 16;
        if (lo >> 46 & 1) {
            flush();
            prim = u32(lo >> 47 & 0x7FF);
        }
        if (flg >= 2) {     // IMAGE: pixels
            flush();
            qi += nloop;
            continue;
        }
        if (flg == 0) {     // PACKED
            if (qi + nloop * nreg > qwords) break;
            for (u32 l = 0; l < nloop; ++l) {
                for (u32 r = 0; r < nreg; ++r, ++qi) {
                    u32* q = words + qi * 4;
                    const u32 reg = u32(regs >> (4 * r) & 0xF);
                    if (is_xyz(reg)) {
                        group.push_back({&q[0], &q[1], false, int(q[0] & 0xFFFF), int(q[1] & 0xFFFF), cur_uv});
                        cur_uv = {};
                        note_q();
                    } else if (reg == 0x2u) {     // ST (q[2] is internal Q)
                        q_cur = Bits(q[2]);
                    } else if (reg == 0x3u) {     // UV
                        cur_uv = {&q[0], &q[1], false, int(q[0] & 0x3FFFu), int(q[1] & 0x3FFFu)};
                    } else if (reg == 0xEu) {     // A+D
                        const u32 addr = q[2] & 0xFF;
                        const u64 val = u64(q[0]) | u64(q[1]) << 32;
                        if (is_xyz(addr)) {
                            group.push_back({&q[0], &q[0], true, int(q[0] & 0xFFFF), int(q[0] >> 16), cur_uv});
                            cur_uv = {};
                            note_q();
                        } else if (addr == 0x01u) {
                            q_cur = Bits(q[1]);
                        } else if (addr == 0x03u) {
                            cur_uv = {&q[0], &q[0], true, int(q[0] & 0x3FFFu), int((q[0] >> 16) & 0x3FFFu)};
                        } else if (addr == 0x00u) {
                            flush();
                            prim = u32(val & 0x7FF);
                        } else if (addr == 0x06u || addr == 0x07u) {
                            flush();
                        } else if (addr == 0x18u || addr == 0x19u) {
                            flush();
                            const int c = int(addr - 0x18u);
                            ofx[c] = int(q[0] & 0xFFFF), ofy[c] = int(q[1] & 0xFFFF);
                        } else if ((addr == 0x40u || addr == 0x41u) && scope.draw != Draw::kMarker &&
                                   scope.draw != Draw::kCockpit && !scope.path2_sprites_only) {
                            const u64 placed = PlaceScissor(val, s);
                            q[0] = u32(placed), q[1] = u32(placed >> 32);
                        }
                    } else if (reg == 0x0u) {
                        flush();
                        prim = q[0] & 0x7FF;
                    }
                }
            }
            flush();
        } else {            // REGLIST: two 64-bit registers a quadword
            const u32 entries = nloop * nreg;
            if (qi + (entries + 1) / 2 > qwords) break;
            u32* base = words + qi * 4;
            qi += (entries + 1) / 2;
            for (u32 i = 0; i < entries; ++i) {
                const u32 reg = u32(regs >> (4 * (i % nreg)) & 0xF);
                u32* d = base + i * 2;
                if (is_xyz(reg)) {
                    group.push_back({&d[0], &d[0], true, int(d[0] & 0xFFFF), int(d[0] >> 16), cur_uv});
                    cur_uv = {};
                    note_q();
                } else if (reg == 0x1u) {
                    q_cur = Bits(d[1]);
                } else if (reg == 0x3u) {
                    cur_uv = {&d[0], &d[0], true, int(d[0] & 0x3FFFu), int((d[0] >> 16) & 0x3FFFu)};
                } else if (reg == 0x0u) {
                    flush();
                    prim = d[0] & 0x7FF;
                }
            }
            flush();
        }
    }
    flush();
}

/* Sends [address, +qwc) placed by `scope`, the game's words put back after. */
void SendPlaced(lifted::Context& c, ps2host::GuestFunction original, u32 address, u32 qwc, const Scope& scope) {
    const Scale s = Current();
    u8* raw = s.active() && qwc && qwc <= 0x4000 ? ps2host::GuestMemory().Translate(address, qwc * 16) : nullptr;
    if (!raw) {
        original(c);
        return;
    }
    // The GIF copies the words as they are sent, so the game's buffer is put
    // back after: a packet sent twice is placed once.
    static thread_local std::vector<u32> saved;
    saved.assign(reinterpret_cast<u32*>(raw), reinterpret_cast<u32*>(raw) + qwc * 4);
    Rewrite(reinterpret_cast<u32*>(raw), qwc, s, scope);
    g_sending = true;
    original(c);
    g_sending = false;
    std::memcpy(raw, saved.data(), qwc * 16);
}

}  // namespace

void ViewScreenMatrix(lifted::Context& c, ps2host::GuestFunction original, bool widen) {
    const Scale s = Current();
    if (widen && s.active()) {
        c.f[13] = Bits(Bits(c.f[13]) * s.sx);
        c.f[14] = Bits(Bits(c.f[14]) * s.sy);
        // An off-centre view (a menu's AC preview) moves in with the 2D around it.
        c.f[15] = Bits(2048.0f + (Bits(c.f[15]) - 2048.0f) * s.sx);
        c.f[16] = Bits(2048.0f + (Bits(c.f[16]) - 2048.0f) * s.sy);
    }
    original(c);
}

void CullFrustum(lifted::Context& c, ps2host::GuestFunction original, u32 camera_pointer) {
    const Scale s = Current();
    if (!s.active()) {
        original(c);
        return;
    }
    // shortcut: both of the frustum's sides widen by the larger factor (a few
    // more objects drawn above and below in Hor+), split x and y if it costs.
    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 scrz = u32(mem.Read(camera_pointer, 4)) + 0xEC;
    const u32 saved = u32(mem.Read(scrz, 4));
    mem.Write(scrz, Bits(Bits(saved) * std::min(s.sx, s.sy)), 4);
    original(c);
    mem.Write(scrz, saved, 4);
}

void Movie(lifted::Context& c, ps2host::GuestFunction original) {
    const std::string aspect = ps2host::Setting("aspect", "4:3");
    const bool pillarbox = aspect != "4:3";
    if (pillarbox) {
        ps2host::RunWindowAspect("4:3");
        ps2host::Note("layered widescreen movie", "widescreen: movie shown at 4:3");
    }
    original(c);
    // Put back unless the player chose another aspect meanwhile (F1).
    // shortcut: a 4:3 picked during the movie looks like ours, so the old aspect
    // returns for this run (the settings file keeps 4:3); an engine display-only
    // aspect would fix it.
    if (pillarbox && ps2host::Setting("aspect", "4:3") == "4:3") ps2host::RunWindowAspect(aspect);
}

void Send(lifted::Context& c, ps2host::GuestFunction original) {
    if (g_scope.draw == Draw::kNone || g_scope.draw == Draw::kOffscreen) {
        original(c);
        return;
    }
    SendPlaced(c, original, u32(c.r[4]), u32(c.r[5]), g_scope);
}

void MenuSend(lifted::Context& c, ps2host::GuestFunction original, u32 table, u32 index) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 start = u32(mem.Read(table + 4 * u32(mem.Read(index, 4)), 4));
    const u32 end = u32(c.r[4]);
    SendPlaced(c, original, start, end > start ? (end - start) / 16 : 0, Scope{Draw::kMenu, 0, 0});
}

void MarkerAnchor(u32 anchor) {
    if (g_scope.draw == Draw::kMarker) g_scope.anchor = anchor;
}

void SetHudGame(const std::pair<const char*, Anchor>* defaults, std::size_t count) {
    ps2host::hud::Game game;
    game.defaults = defaults;
    game.default_count = count;
    game.width = 640.0f;
    game.height = 224.0f;
    ps2host::hud::SetGame(game);
}

void Scoped(lifted::Context& c, ps2host::GuestFunction original, Draw draw, u32 object) {
    if (g_scope.draw == Draw::kOffscreen) {
        original(c);
        return;
    }
    const Scope saved = g_scope;
    g_scope = Scope{draw, saved.draw == Draw::kNone ? object : saved.context, object};
    if (saved.draw == Draw::kNone && draw == Draw::kHud) ps2host::hud::EditorInput();
    original(c);
    g_scope = saved;
}

void InlineScoped(lifted::Context& c, ps2host::GuestFunction original, Draw draw, u32 object) {
    static const bool filter = [] {
        ps2host::SetPath3Filter([] { return g_inline && !g_sending && Current().active(); },
                                [](u32* words, u32 count, u32) { Rewrite(words, count / 4, Current(), g_scope); });
        return true;
    }();
    (void)filter;
    const Scope saved_scope = g_scope;
    const bool saved = g_inline;
    g_inline = true;
    // (AC3's briefing draws its blue backdrop as one full-screen sprite)
    g_scope = Scope{draw, saved_scope.draw == Draw::kNone ? object : saved_scope.context, object, 0, true};
    original(c);
    g_scope = saved_scope;
    g_inline = saved;
}

void EnableMenuPath2() {
    static const bool installed = [] {
        ps2host::SetPath2FilterActive([] { return Current().active(); });
        ps2host::SetPath2Filter([](u32* words, u32 count, u32) {
            const Scale s = Current();
            if (!s.active()) return;
            std::lock_guard<std::mutex> lock(g_path2_mutex);
            Rewrite(words, count / 4, s, Scope{Draw::kMenu, 0, 0, 0, false, true}, g_path2_ofx, g_path2_ofy);
        });
        return true;
    }();
    (void)installed;
}

void RewritePacketForTest(u32* words, u32 qwords, float sx, float sy, Draw draw, bool backdrop_art) {
    Scale s{sx, sy};
    if (!s.active()) return;
    Rewrite(words, qwords, s, Scope{draw, 0, 0, 0, backdrop_art, false});
}

void FilterPath2PacketForTest(u32* words, u32 qwords, float sx, float sy, int ofx[2], int ofy[2]) {
    Scale s{sx, sy};
    if (!s.active()) return;
    Rewrite(words, qwords, s, Scope{Draw::kMenu, 0, 0, 0, false, true}, ofx, ofy);
}

}  // namespace widescreen
}  // namespace layered
