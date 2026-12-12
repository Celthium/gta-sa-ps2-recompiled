// [sa] See sa_padicons.h.
#include "game/sa_padicons.h"
#include "game/sa_mods.h"
#include "game/sa_teximage.h"
#include "runtime/gs/gs_hw.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::padicons
{
    namespace
    {
        using glyphs::Device;
        constexpr const char *kDictionary = "MODELS/PS2BTNS.TXD"; // loose file of the disc (USA 1.03)
        constexpr uint64_t kKeyTag = 0xF2F4ull << 48 | 0xB7ull << 40; // host texture keys: "full" replacements, apart from sa_texmod's serials

        std::atomic<bool> g_on{true};
        std::atomic<int> g_shown{-1}; // the Device whose icons the renderer has, -1: the game's pictures
        std::atomic<bool> g_unavailable{false};

        // ---- drawing: signed distances in "screen" units (the icon is 1 high), one texel of soft edge ----
        struct V
        {
            float x, y;
        };
        struct Colour
        {
            float r, g, b;
        };
        constexpr Colour kWhite{1.0f, 1.0f, 1.0f}, kInk{0.10f, 0.10f, 0.11f}, kPlate{0.84f, 0.85f, 0.87f}, kRim{0.05f, 0.05f, 0.06f};
        // the PS2 frame's pixels are 448 x (4/3) / 640 as wide as they are high: discs are drawn round for the screen
        constexpr float kPixelAspect = 448.0f * 4.0f / 3.0f / 640.0f;

        using Line = std::vector<V>;

        float segment(V p, V a, V b)
        {
            const float px = p.x - a.x, py = p.y - a.y, dx = b.x - a.x, dy = b.y - a.y;
            const float len = dx * dx + dy * dy;
            const float t = len > 0.0f ? std::clamp((px * dx + py * dy) / len, 0.0f, 1.0f) : 0.0f;
            return std::hypot(px - dx * t, py - dy * t);
        }
        void appendArc(Line &l, float cx, float cy, float rx, float ry, float from, float to) // degrees, clockwise on screen from +x
        {
            for (int i = 0; i <= 12; ++i)
            {
                const float a = (from + (to - from) * static_cast<float>(i) / 12.0f) * 3.14159265f / 180.0f;
                l.push_back({cx + rx * std::cos(a), cy + ry * std::sin(a)});
            }
        }
        // A character's strokes in a box 1 high (y down); returns its width
        float strokes(char c, std::vector<Line> &out)
        {
            Line l;
            switch (c)
            {
            case 'A': out = {{{0.0f, 1.0f}, {0.4f, 0.0f}, {0.8f, 1.0f}}, {{0.14f, 0.67f}, {0.66f, 0.67f}}}; return 0.8f;
            case 'B':
                l = {{0.0f, 0.47f}, {0.0f, 0.0f}, {0.35f, 0.0f}};
                appendArc(l, 0.35f, 0.235f, 0.25f, 0.235f, -90.0f, 90.0f);
                l.push_back({0.0f, 0.47f});
                l.push_back({0.0f, 1.0f});
                l.push_back({0.38f, 1.0f});
                appendArc(l, 0.38f, 0.735f, 0.27f, 0.265f, 90.0f, -90.0f);
                out = {l};
                return 0.65f;
            case 'X': out = {{{0.0f, 0.0f}, {0.72f, 1.0f}}, {{0.72f, 0.0f}, {0.0f, 1.0f}}}; return 0.72f;
            case 'Y': out = {{{0.0f, 0.0f}, {0.37f, 0.52f}, {0.74f, 0.0f}}, {{0.37f, 0.52f}, {0.37f, 1.0f}}}; return 0.74f;
            case 'L': out = {{{0.0f, 0.0f}, {0.0f, 1.0f}, {0.52f, 1.0f}}}; return 0.52f;
            case 'R':
                l = {{0.0f, 1.0f}, {0.0f, 0.0f}, {0.33f, 0.0f}};
                appendArc(l, 0.33f, 0.27f, 0.27f, 0.27f, -90.0f, 90.0f);
                l.push_back({0.0f, 0.54f});
                out = {l, {{0.3f, 0.54f}, {0.63f, 1.0f}}};
                return 0.63f;
            case 'T': out = {{{0.0f, 0.0f}, {0.66f, 0.0f}}, {{0.33f, 0.0f}, {0.33f, 1.0f}}}; return 0.66f;
            case 'S':
                appendArc(l, 0.3f, 0.245f, 0.28f, 0.245f, -25.0f, -270.0f);
                appendArc(l, 0.3f, 0.745f, 0.3f, 0.255f, -90.0f, 155.0f);
                out = {l};
                return 0.6f;
            case 'Z': out = {{{0.0f, 0.0f}, {0.64f, 0.0f}, {0.0f, 1.0f}, {0.64f, 1.0f}}}; return 0.64f;
            default: out.clear(); return 0.0f;
            }
        }

        class Canvas
        {
        public:
            Canvas(uint32_t w, uint32_t h) : m_w(w), m_h(h), m_px(size_t(w) * h * 4u, 0.0f) {}
            float width() const { return static_cast<float>(m_w) / static_cast<float>(m_h) * kPixelAspect; }

            // `distance`: < 0 inside
            template <class F> void fill(const Colour &c, F distance)
            {
                const float texel = 1.0f / static_cast<float>(m_h);
                for (uint32_t y = 0; y < m_h; ++y)
                    for (uint32_t x = 0; x < m_w; ++x)
                    {
                        const V p{(static_cast<float>(x) + 0.5f) * texel * kPixelAspect, (static_cast<float>(y) + 0.5f) * texel};
                        const float a = std::clamp(0.5f - distance(p) / texel, 0.0f, 1.0f);
                        float *o = &m_px[(size_t(y) * m_w + x) * 4u];
                        o[0] = o[0] * (1.0f - a) + c.r * a; // premultiplied
                        o[1] = o[1] * (1.0f - a) + c.g * a;
                        o[2] = o[2] * (1.0f - a) + c.b * a;
                        o[3] = o[3] * (1.0f - a) + a;
                    }
            }
            void disc(const Colour &c, V at, float r)
            {
                fill(c, [=](V p) { return std::hypot(p.x - at.x, p.y - at.y) - r; });
            }
            // a box with its own radius for each upper corner, and one for the lower ones
            void box(const Colour &c, float l, float t, float r, float b, float topLeft, float topRight, float bottom)
            {
                fill(c, [=](V p) {
                    const float cx = 0.5f * (l + r), cy = 0.5f * (t + b);
                    const float k = p.y > cy ? bottom : p.x < cx ? topLeft : topRight;
                    const float qx = std::fabs(p.x - cx) - 0.5f * (r - l) + k, qy = std::fabs(p.y - cy) - 0.5f * (b - t) + k;
                    return std::min(std::max(qx, qy), 0.0f) + std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) - k;
                });
            }
            void text(const Colour &c, const char *s, V middle, float height, float weight)
            {
                std::vector<Line> lines;
                float x = 0.0f;
                const float gap = 0.24f + weight / height;
                for (const char *p = s; *p; ++p)
                {
                    std::vector<Line> one;
                    const float w = strokes(*p, one);
                    for (Line &l : one)
                    {
                        for (V &v : l)
                            v.x += x;
                        lines.push_back(std::move(l));
                    }
                    x += w + (p[1] ? gap : 0.0f);
                }
                for (Line &l : lines)
                    for (V &v : l)
                        v = {middle.x + (v.x - 0.5f * x) * height, middle.y + (v.y - 0.5f) * height};
                fill(c, [&](V p) {
                    float d = 1e9f;
                    for (const Line &l : lines)
                        for (size_t i = 1; i < l.size(); ++i)
                            d = std::min(d, segment(p, l[i - 1], l[i]));
                    return d - 0.5f * weight;
                });
            }
            // RGBA8, straight alpha in the PS2's 0..128; clear texels carry the rim's colour (no light fringe when filtered)
            std::shared_ptr<std::vector<uint32_t>> pixels() const
            {
                auto out = std::make_shared<std::vector<uint32_t>>(size_t(m_w) * m_h);
                for (size_t i = 0; i < out->size(); ++i)
                {
                    const float *p = &m_px[i * 4u];
                    const float a = p[3];
                    const Colour c = a > 0.002f ? Colour{p[0] / a, p[1] / a, p[2] / a} : kRim;
                    auto byte = [](float v, float top) { return static_cast<uint32_t>(std::clamp(v * top + 0.5f, 0.0f, top)); };
                    (*out)[i] = byte(c.r, 255.0f) | byte(c.g, 255.0f) << 8 | byte(c.b, 255.0f) << 16 | byte(a, 128.0f) << 24;
                }
                return out;
            }

        private:
            uint32_t m_w, m_h;
            std::vector<float> m_px;
        };

        // ---- the icons ----
        enum class Shape
        {
            Face,    // a disc with a letter
            Bumper,  // LB / RB: a low tab
            Trigger, // LT / RT: higher, its outer shoulder rounded off
            Stick,   // LS / RS
        };
        struct Icon
        {
            const char *texture; // lowercase name in the dictionary
            Shape shape;
            bool left;
            const char *xbox;
            Colour xboxColour; // faces only
            const char *nintendo;
        };
        constexpr Colour kNone{0.0f, 0.0f, 0.0f};
        constexpr Colour kNintendoFace{0.36f, 0.37f, 0.40f};
        constexpr Icon kIcons[] = {
            {"cross", Shape::Face, false, "A", {0.22f, 0.62f, 0.20f}, "B"},
            {"circle", Shape::Face, false, "B", {0.80f, 0.16f, 0.14f}, "A"},
            {"square", Shape::Face, false, "X", {0.10f, 0.40f, 0.80f}, "Y"},
            {"triangle", Shape::Face, false, "Y", {0.90f, 0.63f, 0.06f}, "X"},
            {"l1", Shape::Bumper, true, "LB", kNone, "L"},
            {"r1", Shape::Bumper, false, "RB", kNone, "R"},
            {"l2", Shape::Trigger, true, "LT", kNone, "ZL"},
            {"r2", Shape::Trigger, false, "RT", kNone, "ZR"},
            {"l3", Shape::Stick, true, "LS", kNone, "LS"},
            {"r3", Shape::Stick, false, "RS", kNone, "RS"},
        };
        constexpr size_t kIconCount = sizeof kIcons / sizeof kIcons[0];

        std::shared_ptr<std::vector<uint32_t>> draw(const Icon &icon, Device d, uint32_t &w, uint32_t &h)
        {
            const char *label = d == Device::Nintendo ? icon.nintendo : icon.xbox;
            const bool wide = icon.shape == Shape::Bumper || icon.shape == Shape::Trigger; // sprites of 2:1
            w = wide ? 256u : 128u;
            h = 128u;
            Canvas c(w, h);
            const float right = c.width();
            const V mid{0.5f * right, 0.5f};
            switch (icon.shape)
            {
            case Shape::Face:
                c.disc(kRim, mid, 0.46f);
                c.disc(d == Device::Nintendo ? kNintendoFace : icon.xboxColour, mid, 0.415f);
                c.text(kWhite, label, mid, 0.44f, 0.115f);
                break;
            case Shape::Bumper:
            case Shape::Trigger:
            {
                const bool low = icon.shape == Shape::Bumper;
                const float top = low ? 0.15f : 0.04f, bottom = low ? 0.87f : 0.96f, edge = 0.045f;
                const float outer = low ? 0.26f : 0.46f, inner = low ? 0.12f : 0.16f, foot = low ? 0.12f : 0.14f;
                const float tl = icon.left ? outer : inner, tr = icon.left ? inner : outer;
                c.box(kRim, 0.06f, top, right - 0.06f, bottom, tl, tr, foot);
                c.box(kPlate, 0.06f + edge, top + edge, right - 0.06f - edge, bottom - edge, tl - edge, tr - edge, foot - edge);
                c.text(kInk, label, {mid.x, 0.5f * (top + bottom) + (low ? 0.0f : 0.03f)}, 0.42f, 0.11f);
                break;
            }
            case Shape::Stick:
                c.disc(kRim, mid, 0.46f);
                c.disc(kPlate, mid, 0.415f);
                c.disc(kRim, mid, 0.39f);
                c.disc(kPlate, mid, 0.365f);
                c.text(kInk, label, mid, 0.30f, 0.085f);
                break;
            }
            return c.pixels();
        }

        // ---- the disc's pictures ----
        using Hashes = std::array<std::pair<uint64_t, uint64_t>, kIconCount>;
        bool readHashes(Hashes &out)
        {
            const mods::ModDisc *disc = mods::current();
            std::vector<uint8_t> bytes;
            std::vector<sa::teximage::Ps2Texture> list;
            if (!disc || !disc->discLooseFile(kDictionary, bytes) || !sa::teximage::listPs2Txd(bytes.data(), bytes.size(), list))
                return false;
            for (size_t i = 0; i < kIconCount; ++i)
            {
                const auto t = std::find_if(list.begin(), list.end(), [&](const sa::teximage::Ps2Texture &x) { return x.name == kIcons[i].texture; });
                if (t == list.end() || !t->pixelBytes)
                    return false;
                gsHwUploadHashes(bytes.data() + t->pixelOffset, static_cast<uint32_t>(t->pixelBytes), out[i].first, out[i].second);
            }
            return true;
        }

        bool useIcons(Device d) // main thread
        {
            static Hashes hashes;
            static const bool known = readHashes(hashes);
            if (!known)
            {
                if (!g_unavailable.exchange(true))
                    std::fprintf(stderr, "[sa-glyphs] %s not readable: button names in the text instead of icons\n", kDictionary);
                return false;
            }
            static bool made[2] = {};
            const bool nintendo = d == Device::Nintendo;
            const uint64_t base = kKeyTag | (nintendo ? 0x100u : 0u);
            auto table = std::make_shared<GSHwTexReplaceTable>();
            for (size_t i = 0; i < kIconCount; ++i)
            {
                const uint64_t key = base + i;
                if (!made[nintendo])
                {
                    uint32_t w = 0, h = 0;
                    const auto px = draw(kIcons[i], d, w, h);
                    auto mips = std::make_shared<std::vector<uint32_t>>();
                    gsHwBuildMipChain(*px, w, h, *mips);
                    gsHwRegisterHostTextureMips(key, w, h, px, mips);
                }
                const GSHwTexReplacement r{static_cast<uint32_t>(i), key, key, 0u};
                table->byUpload[hashes[i].first] = {r};
                table->byUpload[hashes[i].second] = {r};
            }
            made[nintendo] = true;
            gsHwSetIconReplacements(std::move(table));
            return true;
        }
    }

    void setOn(bool on) { g_on = on; }

    void frame(Device d)
    {
        const bool want = g_on.load(std::memory_order_relaxed) && (d == Device::Xbox || d == Device::Nintendo);
        const int now = want ? static_cast<int>(d) : -1;
        if (now == g_shown.load(std::memory_order_relaxed) || (want && g_unavailable.load(std::memory_order_relaxed)))
            return;
        if (!want)
            gsHwSetIconReplacements(nullptr);
        else if (!useIcons(d))
            return;
        g_shown = now;
    }

    bool showing(Device d) { return g_shown.load(std::memory_order_relaxed) == static_cast<int>(d); }

    const char *iconState()
    {
        if (!g_on.load(std::memory_order_relaxed))
            return "off";
        if (g_unavailable.load(std::memory_order_relaxed))
            return "unavailable";
        const int d = g_shown.load(std::memory_order_relaxed);
        return d < 0 ? "game" : glyphs::deviceName(static_cast<Device>(d));
    }
}
