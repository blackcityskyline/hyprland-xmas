#include "surfaces.hpp"
#include "curve.hpp"
#include "glints.hpp"
#include "smooth.hpp"
#include "drifts.hpp"
#include "shovel.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <GLES3/gl32.h>
#include <nlohmann/json.hpp>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
#include <hyprland/src/desktop/state/LayerState.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/state/MonitorState.hpp>

using Render::GL::g_pHyprOpenGL;

namespace {

    enum eKind : uint8_t { WALL = 0, LAYER_BOTTOM = 1, LAYER_TOP = 2, SCREEN = 3, SPOTS = 4 };
    constexpr bool isLayer(eKind k) { return k == LAYER_BOTTOM || k == LAYER_TOP; }
    constexpr float kDepCell = 3.F; // logical px per deposit cell

    struct SPatch {
        float x, y, r, target, seed;
    };

    struct SFilm {
        GLuint   depTex = 0, fieldTex = 0;
        int      dw = 0, dh = 0, fw = 0, fh = 0;
        uint32_t depVer = 0, fieldVer = 0;
    };

    struct SField {
        PHLMONITORREF mon;
        int gw = 0, gh = 0;
        float ox = 0, oy = 0, sx = 0, sy = 0;
        std::vector<uint8_t> w;
        std::vector<float>   catchP; // per cell, sums to the branch catch share
    };

    struct SShelf {
        PHLMONITORREF          mon;
        CCurvePile             pile;
        CBox                   box; // reach for damage and quick rejection
        CBox                   geom; // layer box to detect movement
        const void*            owner = nullptr;
        int                    edge  = 0; // 0 top, 1 bottom
        eKind                  kind  = WALL;
        bool                   visible = false;
        bool                   seen    = false;
        bool                   dirty   = false;
        float                  still   = 0;
        float                  spillAcc = 0;
        uint32_t               version = 0;
        uint64_t               glintId = 0;
        std::vector<SPatch>    patches;
        // continuous wallpaper deposit: monitor logical px / kDepCell
        int                    dw = 0, dh = 0;
        float                  dox = 0, doy = 0, dsx = 1, dsy = 1;
        uint32_t               depVer = 0;
        std::vector<uint8_t>   dep;
        std::vector<uint32_t>  hot; // cells that ever got real snow, for glints
        int                    dY0 = 1 << 30, dY1 = -1; // pending upload rows
        std::array<float, 3>   amb{1, 1, 1}; // scene colour around the contour
        std::chrono::steady_clock::time_point ambAt{};
    };

    struct SSeg {
        float x0, y0, nx0, ny0;
        float x1, y1, nx1, ny1;
        float h0, h1;
        float r, g, b;
    };

    struct SPatchGPU {
        float x, y, r, seed;
        float ar, ag, ab;
    };

    struct SAlpha {
        int         w = 0, h = 0;
        const void* tex = nullptr;
        const void* buf = nullptr;
        uint32_t    version = 0;
        bool        valid = false, attempted = false;
        int         threshold = 110;
        std::chrono::steady_clock::time_point sampled{};
        std::vector<uint8_t> px;
        std::vector<std::vector<std::pair<float, float>>> top, bottom, left, right;
    };

    struct {
        SP<Config::Values::CBoolValue>   layerDrifts;
        SP<Config::Values::CFloatValue>  layerRounding;
        SP<Config::Values::CStringValue> wallpaperMode, wallpaperSidecar, layerEdges, layerExclude;
        GLuint                           program = 0, vao = 0, vbo = 0;
        GLuint                           patchProgram = 0, patchVao = 0, patchVbo = 0;
        GLuint                           filmProgram = 0, filmVao = 0, noiseTex = 0;
        std::unordered_map<int64_t, SFilm> films;
        uint32_t                         fieldVersion = 1;
        std::vector<SShelf>              shelves;
        std::string                      loadedPath, lastMode;
        std::filesystem::file_time_type  stamp{};
        bool                             haveStamp = false;
        uint64_t                         layout = 0;
        bool                             lastLayerOn = false;
        std::chrono::steady_clock::time_point lastCheck{};
        Vector2D                         cursor;
        std::unordered_map<const void*, SAlpha> alphas;
        std::vector<SField>                     fields;
    } g;

    GLuint makeNoiseTex() {
        constexpr int      N = 256;
        std::vector<float> a(N * N);
        uint32_t           st = 0x9e3779b9u;
        for (auto& v : a) {
            st = st * 1664525u + 1013904223u;
            v  = (st >> 8) / 16777216.0F;
        }
        std::vector<float> b(N * N);
        for (int pass = 0; pass < 3; ++pass) {
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    float acc = 0;
                    for (int k = -2; k <= 2; ++k)
                        acc += a[y * N + (x + k + N) % N];
                    b[y * N + x] = acc / 5;
                }
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    float acc = 0;
                    for (int k = -2; k <= 2; ++k)
                        acc += b[((y + k + N) % N) * N + x];
                    a[y * N + x] = acc / 5;
                }
        }
        float lo = 1, hi = 0;
        for (const float v : a) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        std::vector<uint8_t> px(N * N);
        for (size_t i = 0; i < a.size(); ++i)
            px[i] = static_cast<uint8_t>(std::clamp((a[i] - lo) / std::max(hi - lo, 1e-6F), 0.F, 1.F) * 255.F);
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, N, N, 0, GL_RED, GL_UNSIGNED_BYTE, px.data());
        return tex;
    }

    std::string expandPath(std::string s) {
        if (!s.empty() && s[0] == '~') {
            const char* home = getenv("HOME");
            if (home)
                s = std::string{home} + s.substr(1);
        }
        return s;
    }

    std::string mode() {
        auto s = g.wallpaperMode ? g.wallpaperMode->value() : std::string{"always"};
        return s == "off" || s == "empty" ? s : std::string{"always"};
    }

    bool excluded(const std::string& ns) {
        const std::string list = g.layerExclude ? g.layerExclude->value() : "";
        size_t            pos  = 0;
        while (pos <= list.size()) {
            const size_t comma = list.find(',', pos);
            std::string  tok   = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            while (!tok.empty() && tok.front() == ' ')
                tok.erase(tok.begin());
            while (!tok.empty() && tok.back() == ' ')
                tok.pop_back();
            if (!tok.empty() && ns.find(tok) != std::string::npos)
                return true;
            if (comma == std::string::npos)
                break;
            pos = comma + 1;
        }
        return false;
    }

    bool monitorBusy(PHLMONITOR mon) {
        for (const auto& w : Desktop::windowState()->windows()) {
            if (!w || !w->mapped() || w->isHidden())
                continue;
            if (mon->m_activeWorkspace && w->m_workspace == mon->m_activeWorkspace)
                return true;
            if (mon->m_activeSpecialWorkspace && w->m_workspace == mon->m_activeSpecialWorkspace)
                return true;
        }
        return false;
    }

    bool coveredByWindow(PHLMONITOR mon, float x, float y) {
        for (const auto& w : Desktop::windowState()->windows()) {
            if (!w || !w->mapped() || w->isHidden())
                continue;
            if (!(mon->m_activeWorkspace && w->m_workspace == mon->m_activeWorkspace) &&
                !(mon->m_activeSpecialWorkspace && w->m_workspace == mon->m_activeSpecialWorkspace))
                continue;
            if (w->presentation().alphaTotal() < 0.05F)
                continue;
            const auto pos  = w->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + w->presentation().renderPresentation().floatingOffset;
            const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            if (x < pos.x || x > pos.x + size.x || y < pos.y || y > pos.y + size.y)
                continue;
            if (!w->presentation().isInCurvedCorner(x - pos.x, y - pos.y))
                return true;
        }
        return false;
    }

    bool wallpaperCanGrow(PHLMONITOR mon) {
        const auto m = mode();
        if (m == "off")
            return false;
        if (m == "empty")
            return !monitorBusy(mon);
        return true;
    }

    void damageShelf(const SShelf& s) {
        if (s.box.w > 0 && s.box.h > 0)
            g_pHyprRenderer->damageBox(s.box);
    }

    // Shelves move around in their vector, so their sparkles go by a number.
    uint64_t glintId(SShelf& s) {
        static uint64_t next = 0;
        if (!s.glintId)
            s.glintId = (1ULL << 63) | ++next;
        return s.glintId;
    }

    void shedShelf(SShelf& s) {
        s.patches.clear();
        Glints::forget(glintId(s));
        std::vector<CCurvePile::SSpill> spills;
        s.pile.shed(spills);
        for (const auto& sp : spills)
            if (sp.h > 0.5F)
                Drifts::spawnLump(sp.x, sp.y, std::min(sp.h, 10.F), static_cast<int>(s.kind) + 1);
        damageShelf(s);
    }

    void damageAll() {
        for (const auto& mon : State::monitorState()->monitors())
            g_pHyprRenderer->damageMonitor(mon);
    }

    CBox boundsOf(const std::vector<std::pair<float, float>>& poly, float maxH) {
        if (poly.empty())
            return {};
        float x1 = 1e9F, y1 = 1e9F, x2 = -1e9F, y2 = -1e9F;
        for (const auto& [x, y] : poly) {
            x1 = std::min(x1, x);
            y1 = std::min(y1, y);
            x2 = std::max(x2, x);
            y2 = std::max(y2, y);
        }
        return {x1 - 12, y1 - maxH - 12, x2 - x1 + 24, y2 - y1 + maxH + 24};
    }

    void roundedEdge(const CBox& b, float r, bool top, std::vector<std::pair<float, float>>& out) {
        constexpr float PI = 3.14159265F;
        const float     rad = std::clamp(r, 0.F, static_cast<float>(std::min(b.w, b.h)) * .5F);
        const float     x1 = b.x, x2 = b.x + b.w;
        const float     y  = top ? b.y : b.y + b.h;
        const float     cy = top ? y + rad : y - rad;
        const int       N  = 10;
        if (rad < .01F) {
            out.push_back({x1, y});
            out.push_back({x2, y});
            return;
        }
        // left rounded corner, then the straight edge, then the right rounded corner
        for (int i = 0; i <= N; ++i) {
            const float t = static_cast<float>(i) / N;
            const float a = top ? PI + t * PI * .5F : PI - t * PI * .5F;
            out.push_back({x1 + rad + std::cos(a) * rad, cy + std::sin(a) * rad});
        }
        out.push_back({x2 - rad, y});
        for (int i = 1; i <= N; ++i) {
            const float t = static_cast<float>(i) / N;
            const float a = top ? PI * 1.5F + t * PI * .5F : PI * .5F - t * PI * .5F;
            out.push_back({x2 - rad + std::cos(a) * rad, cy + std::sin(a) * rad});
        }
    }

    uint64_t layoutHash() {
        uint64_t h = 1469598103934665603ULL;
        for (const auto& mon : State::monitorState()->monitors()) {
            const auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
            mix(mon->m_id);
            mix(static_cast<uint64_t>(mon->m_position.x));
            mix(static_cast<uint64_t>(mon->m_position.y));
            mix(static_cast<uint64_t>(mon->m_size.x));
            mix(static_cast<uint64_t>(mon->m_size.y));
        }
        return h;
    }

    bool sameContours(const std::vector<std::vector<std::pair<float, float>>>& a, const std::vector<std::vector<std::pair<float, float>>>& b) {
        if (a.size() != b.size())
            return false;
        for (size_t r = 0; r < a.size(); ++r) {
            if (a[r].size() != b[r].size())
                return false;
            for (size_t i = 0; i < a[r].size(); ++i)
                if (std::abs(a[r][i].first - b[r][i].first) > .004F || std::abs(a[r][i].second - b[r][i].second) > .004F)
                    return false;
        }
        return true;
    }

    using Contours = std::vector<std::vector<std::pair<float, float>>>;

    int otsuThreshold(const std::vector<uint8_t>& px) {
        int hist[256] = {};
        int total = 0;
        double sum = 0;
        for (uint8_t v : px) {
            ++hist[v];
            ++total;
            sum += v;
        }
        if (!total)
            return 110;
        double sumB = 0;
        int    wB = 0, bestT = 110;
        double best = -1;
        for (int t = 0; t < 256; ++t) {
            wB += hist[t];
            if (!wB)
                continue;
            const int wF = total - wB;
            if (!wF)
                break;
            sumB += static_cast<double>(t) * hist[t];
            const double mB = sumB / wB, mF = (sum - sumB) / wF;
            const double var = static_cast<double>(wB) * wF * (mB - mF) * (mB - mF);
            if (var >= best) { // highest split on ties keeps faint shadows out
                best = var;
                bestT = t;
            }
        }
        return std::clamp(bestT, 8, 235);
    }

    // Runs of opaque columns (top/bottom) or rows (left/right), sampled along the boundary.
    template <typename F>
    void traceRuns(int count, int other, bool rows, int step, F valueAt, Contours& out) {
        int i = 0;
        while (i < count) {
            int start = valueAt(i);
            if (start < 0) {
                ++i;
                continue;
            }
            const int i0 = i;
            while (i < count && valueAt(i) >= 0)
                ++i;
            if (i - i0 < 4)
                continue;
            const int i1 = i;
            std::vector<std::pair<float, float>> pts;
            for (int ii = i0; ii < i1; ii += step) {
                const int v = valueAt(ii);
                if (rows)
                    pts.push_back({(v + 0.5F) / other, (ii + 0.5F) / count});
                else
                    pts.push_back({(ii + 0.5F) / count, (v + 0.5F) / other});
            }
            if (i1 - 1 > i0 && (i1 - 1 - i0) % step) {
                const int v = valueAt(i1 - 1);
                if (rows)
                    pts.push_back({(v + 0.5F) / other, (i1 - 0.5F) / count});
                else
                    pts.push_back({(i1 - 0.5F) / count, (v + 0.5F) / other});
            }
            if (pts.size() >= 2)
                out.push_back(std::move(pts));
        }
    }

    void cutContours(SAlpha& a) {
        const bool empty = a.w < 2 || a.h < 2 || a.px.empty();
        if (empty) {
            if (a.valid) {
                a.valid = false;
                a.top.clear(); a.bottom.clear(); a.left.clear(); a.right.clear();
                ++a.version;
            }
            return;
        }
        const int   w = a.w, h = a.h;
        a.threshold = otsuThreshold(a.px);
        const int   thr = a.threshold;
        std::vector<int> top(w, -1), bot(w, -1), lef(h, -1), rig(h, -1);
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y)
                if (a.px[y * w + x] >= thr) { top[x] = y; break; }
            for (int y = h - 1; y >= 0; --y)
                if (a.px[y * w + x] >= thr) { bot[x] = y; break; }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x)
                if (a.px[y * w + x] >= thr) { lef[y] = x; break; }
            for (int x = w - 1; x >= 0; --x)
                if (a.px[y * w + x] >= thr) { rig[y] = x; break; }
        }
        Contours ntop, nbot, nleft, nright;
        const int stepX = std::max(1, w / 512), stepY = std::max(1, h / 512);
        traceRuns(w, h, false, stepX, [&](int x) { return top[x]; }, ntop);
        traceRuns(w, h, false, stepX, [&](int x) { return bot[x]; }, nbot);
        traceRuns(h, w, true, stepY, [&](int y) { return lef[y]; }, nleft);
        traceRuns(h, w, true, stepY, [&](int y) { return rig[y]; }, nright);
        if (!sameContours(a.top, ntop) || !sameContours(a.bottom, nbot) ||
            !sameContours(a.left, nleft) || !sameContours(a.right, nright)) {
            a.top = std::move(ntop);
            a.bottom = std::move(nbot);
            a.left = std::move(nleft);
            a.right = std::move(nright);
            ++a.version;
        }
        a.valid = !a.top.empty();
    }

    // The surfaces' own alpha is the only honest outline: boxes include shadows and transparent padding.
    void sampleLayers() {
        for (const auto& l : Desktop::layerState()->layers()) {
            if (!l || !l->mapped() || l->m_layer == 0 || excluded(l->m_namespace))
                continue;
            auto ls = l->m_layerSurface.lock();
            auto sf = ls ? ls->m_surface.lock() : nullptr;
            if (!sf || !sf->m_current.texture)
                continue;
            const auto* tex = sf->m_current.texture.get();
            const void* buf = sf->m_current.buffer ? sf->m_current.buffer.m_buffer.get() : nullptr;
            auto&       a   = g.alphas[l.get()];
            const auto now = std::chrono::steady_clock::now();
            if (a.sampled.time_since_epoch().count() && now - a.sampled < std::chrono::milliseconds(200))
                continue;
            const int w = static_cast<int>(std::ceil(sf->m_current.texture->m_size.x));
            const int h = static_cast<int>(std::ceil(sf->m_current.texture->m_size.y));
            if (w < 2 || h < 2 || w * h > 6000000)
                continue;

            GLint prevFbo = 0, prevPack = 4;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
            glGetIntegerv(GL_PACK_ALIGNMENT, &prevPack);
            GLuint fbo = 0;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   sf->m_current.texture->m_type == Render::TEXTURE_EXTERNAL ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D,
                                   sf->m_current.texture->m_texID, 0);
            std::vector<uint8_t> px;
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
                px.resize(static_cast<size_t>(w) * h * 4);
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                glPixelStorei(GL_PACK_ALIGNMENT, prevPack);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            glDeleteFramebuffers(1, &fbo);
            if (px.empty()) {
                a.tex = tex;
                a.buf = buf;
                a.sampled = now;
                continue;
            }
            int sx0 = 0, sy0 = 0, sw = w, sh = h;
            if (sf->m_current.viewport.hasSource) {
                const auto& src = sf->m_current.viewport.source;
                if (src.w > 0 && src.h > 0) {
                    sx0 = std::clamp(static_cast<int>(std::floor(src.x)), 0, w - 1);
                    sy0 = std::clamp(static_cast<int>(std::floor(src.y)), 0, h - 1);
                    sw = std::clamp(static_cast<int>(std::ceil(src.w)), 1, w - sx0);
                    sh = std::clamp(static_cast<int>(std::ceil(src.h)), 1, h - sy0);
                }
            }
            const int tr = static_cast<int>(sf->m_current.transform);
            const bool swap = tr == 1 || tr == 3 || tr == 5 || tr == 7;
            const int ow = swap ? sh : sw, oh = swap ? sw : sh;
            std::vector<uint8_t> alpha(static_cast<size_t>(ow) * oh, 0);
            for (int y = 0; y < sh; ++y) {
                for (int x = 0; x < sw; ++x) {
                    int ox = x, oy = y;
                    switch (tr) {
                        case 1: ox = sh - 1 - y; oy = x; break;
                        case 2: ox = sw - 1 - x; oy = sh - 1 - y; break;
                        case 3: ox = y; oy = sw - 1 - x; break;
                        case 4: ox = sw - 1 - x; oy = y; break;
                        case 5: ox = y; oy = x; break;
                        case 6: ox = x; oy = sh - 1 - y; break;
                        case 7: ox = sh - 1 - y; oy = sw - 1 - x; break;
                        default: break;
                    }
                    alpha[static_cast<size_t>(oy) * ow + ox] = px[(static_cast<size_t>(sy0 + y) * w + sx0 + x) * 4 + 3];
                }
            }
            a.attempted = true;
            a.w = ow;
            a.h = oh;
            a.px = std::move(alpha);
            a.tex = tex;
            a.buf = buf;
            a.sampled = now;
            cutContours(a);
        }
    }

    void loadWallpaper() {
        const std::string path = expandPath(g.wallpaperSidecar ? g.wallpaperSidecar->value() : "");
        for (auto it = g.shelves.begin(); it != g.shelves.end();) {
            if (it->kind == WALL || it->kind == SPOTS) {
                shedShelf(*it);
                it = g.shelves.erase(it);
            } else
                ++it;
        }
        g.fields.clear();
        ++g.fieldVersion;
        g.loadedPath = path;
        g.haveStamp  = false;
        if (path.empty())
            return;
        std::error_code ec;
        const auto      mt = std::filesystem::last_write_time(path, ec);
        if (!ec) {
            g.stamp     = mt;
            g.haveStamp = true;
        }
        std::ifstream f(path);
        if (!f)
            return;
        auto j = nlohmann::json::parse(f, nullptr, false);
        if (j.is_discarded() || !j.is_object())
            return;

        for (const auto& mon : State::monitorState()->monitors()) {
            const float sw = mon->m_size.x, sh = mon->m_size.y;
            if (sw <= 0 || sh <= 0)
                continue;
            const nlohmann::json* jj = &j;
            if (j.contains("outputs") && j["outputs"].is_object() && j["outputs"].contains(mon->m_name))
                jj = &j["outputs"][mon->m_name];
            if (!jj->is_object() || !jj->contains("shelves") || !(*jj)["shelves"].is_array())
                continue;

            float iw = 0, ih = 0;
            const auto readSize = [](const nlohmann::json& obj, float& w, float& h) {
                if (obj.contains("size") && obj["size"].is_array() && obj["size"].size() >= 2) {
                    w = obj["size"][0].get<float>();
                    h = obj["size"][1].get<float>();
                }
            };
            readSize(*jj, iw, ih);
            if (iw <= 0 || ih <= 0)
                readSize(j, iw, ih);

            std::string fit = jj->value("fit", j.value("fit", std::string{"cover"}));
            for (auto& c : fit)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            float sx = sw, sy = sh, ox = 0, oy = 0;
            if (iw > 0 && ih > 0) {
                if (fit == "stretch") {
                    sx = sw; sy = sh; ox = oy = 0;
                } else if (fit == "fit" || fit == "contain") {
                    const float sc = std::min(sw / iw, sh / ih);
                    sx = iw * sc; sy = ih * sc; ox = (sw - sx) * .5F; oy = (sh - sy) * .5F;
                } else if (fit == "center") {
                    sx = iw; sy = ih; ox = (sw - sx) * .5F; oy = (sh - sy) * .5F;
                } else { // cover / fill / span / tile fallback
                    const float sc = std::max(sw / iw, sh / ih);
                    sx = iw * sc; sy = ih * sc; ox = (sw - sx) * .5F; oy = (sh - sy) * .5F;
                }
            }

            for (const auto& js : (*jj)["shelves"]) {
                if (!js.is_object() || !js.contains("points") || !js["points"].is_array() || js["points"].size() < 2)
                    continue;
                std::vector<std::pair<float, float>> poly;
                for (const auto& pt : js["points"])
                    if (pt.is_array() && pt.size() >= 2)
                        poly.push_back({mon->m_position.x + ox + pt[0].get<float>() * sx, mon->m_position.y + oy + pt[1].get<float>() * sy});
                if (poly.size() < 2)
                    continue;
                const float maxH = js.value("max", 0.F) > 0 ? js.value("max", 0.F) : Drifts::maxHeight();
                SShelf s;
                s.mon  = mon;
                s.kind = WALL;
                s.box  = boundsOf(poly, maxH);
                s.pile.build(poly, maxH);
                if (s.pile.valid())
                    g.shelves.push_back(std::move(s));
            }

            if (jj->contains("snow_field") && (*jj)["snow_field"].is_object()) {
                const auto& jf = (*jj)["snow_field"];
                if (jf.contains("w") && jf.contains("h") && jf.contains("data") && jf["data"].is_array()) {
                    SField f;
                    f.mon = mon;
                    f.gw  = jf["w"].get<int>();
                    f.gh  = jf["h"].get<int>();
                    f.ox = ox; f.oy = oy; f.sx = sx; f.sy = sy;
                    if (f.gw > 0 && f.gh > 0 && static_cast<int>(jf["data"].size()) == f.gw * f.gh) {
                        f.w.reserve(f.gw * f.gh);
                        for (const auto& v : jf["data"])
                            f.w.push_back(static_cast<uint8_t>(std::clamp(v.get<int>(), 0, 255)));
                        // per-cell catch sums to one share per branch crossing, spread
                        // along the whole branch: no row is favoured, no stripes
                        f.catchP.assign(f.w.size(), 0.F);
                        for (int cx = 0; cx < f.gw; ++cx)
                            for (int r = 0; r < f.gh;) {
                                if (f.w[r * f.gw + cx] == 0) {
                                    ++r;
                                    continue;
                                }
                                int e = r, sum = 0;
                                for (; e < f.gh && f.w[e * f.gw + cx] > 0; ++e)
                                    sum += f.w[e * f.gw + cx];
                                const float target = std::min(0.5F, 0.16F + 0.40F * (sum / (255.F * (e - r))));
                                for (int q = r; q < e; ++q)
                                    f.catchP[q * f.gw + cx] = target * f.w[q * f.gw + cx] / sum;
                                r = e;
                            }
                        g.fields.push_back(std::move(f));
                        SShelf s;
                        s.mon     = mon;
                        s.owner   = mon.get();
                        s.kind    = SPOTS;
                        s.visible = true;
                        s.box     = {mon->m_position.x, mon->m_position.y, mon->m_size.x, mon->m_size.y};
                        s.dox     = mon->m_position.x;
                        s.doy     = mon->m_position.y;
                        s.dsx     = mon->m_size.x;
                        s.dsy     = mon->m_size.y;
                        s.dw      = std::max(1, static_cast<int>(std::ceil(s.dsx / kDepCell)));
                        s.dh      = std::max(1, static_cast<int>(std::ceil(s.dsy / kDepCell)));
                        s.dep.assign(static_cast<size_t>(s.dw) * s.dh, 0);
                        g.shelves.push_back(std::move(s));
                    }
                }
            }
        }
    }

    void reloadCheck() {
        const auto now = std::chrono::steady_clock::now();
        if (now - g.lastCheck < std::chrono::milliseconds(500))
            return;
        g.lastCheck = now;
        const std::string path = expandPath(g.wallpaperSidecar ? g.wallpaperSidecar->value() : "");
        const uint64_t    lay  = layoutHash();
        bool              want = path != g.loadedPath || lay != g.layout;
        if (!want) {
            std::error_code ec;
            const auto      mt = std::filesystem::last_write_time(path, ec);
            if (path.empty() || ec)
                want = g.haveStamp;
            else
                want = !g.haveStamp || mt != g.stamp;
        }
        if (!want)
            return;
        g.layout = lay;
        loadWallpaper();
        damageAll();
    }

    void makeLayerShelves(float dt, const std::string& edges) {
        const auto hasEdge = [&](const char* e) {
            size_t pos = 0;
            while (pos <= edges.size()) {
                const size_t c = edges.find(',', pos);
                std::string  t = edges.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
                while (!t.empty() && t.front() == ' ') t.erase(t.begin());
                while (!t.empty() && t.back() == ' ') t.pop_back();
                if (t == e || t == "all" || (t == "both" && (std::string{e} == "top" || std::string{e} == "bottom")))
                    return true;
                if (c == std::string::npos)
                    break;
                pos = c + 1;
            }
            return false;
        };
        const bool topOn = hasEdge("top"), botOn = hasEdge("bottom"), leftOn = hasEdge("left"), rightOn = hasEdge("right");
        for (auto& s : g.shelves)
            if (isLayer(s.kind))
                s.seen = false;

        for (const auto& l : Desktop::layerState()->layers()) {
            if (!l || !l->mapped() || l->m_layer == 0 || excluded(l->m_namespace))
                continue;
            auto mon = l->m_monitor.lock();
            if (!mon)
                continue;
            auto lb = l->logicalBox();
            if (!lb)
                continue;
            CBox box = *lb;
            auto ls = l->m_layerSurface.lock();
            auto sf = ls ? ls->m_surface.lock() : nullptr;
            if (!sf)
                continue;
            auto api = g.alphas.find(l.get());
            const bool haveAlpha = api != g.alphas.end() && api->second.attempted;
            if (!haveAlpha) {
                auto in = sf->m_current.effectiveInputRegion();
                if (in.empty())
                    continue;
                auto ie = in.getExtents();
                const float sxs = sf->m_current.size.x > 0 ? static_cast<float>(lb->w) / sf->m_current.size.x : 1.F;
                const float sys = sf->m_current.size.y > 0 ? static_cast<float>(lb->h) / sf->m_current.size.y : 1.F;
                box = {lb->x + ie.x * sxs, lb->y + ie.y * sys, ie.w * sxs, ie.h * sys};
                if (box.w < 8 || box.h < 8)
                    continue;
                if (box.w >= mon->m_size.x * .97F && box.h >= mon->m_size.y * .85F)
                    continue;
            }

            const auto addPoly = [&](int edge, const std::vector<std::pair<float, float>>& norm, uint32_t version) {
                if ((edge < 100 && !topOn) || (edge >= 100 && edge < 200 && !botOn) ||
                    (edge >= 200 && edge < 300 && !leftOn) || (edge >= 300 && !rightOn))
                    return;
                SShelf* sh = nullptr;
                for (auto& s : g.shelves)
                    if (isLayer(s.kind) && s.owner == l.get() && s.edge == edge) {
                        sh = &s;
                        break;
                    }
                const eKind kind  = l->m_layer == 1 ? LAYER_BOTTOM : LAYER_TOP;
                const bool  fresh = !sh;
                if (!sh) {
                    g.shelves.push_back({});
                    sh = &g.shelves.back();
                }
                const bool moved = fresh || sh->version != version || std::abs(sh->geom.x - box.x) > 2 || std::abs(sh->geom.y - box.y) > 2 ||
                    std::abs(sh->geom.w - box.w) > 2 || std::abs(sh->geom.h - box.h) > 2;
                if (moved) {
                    if (!fresh)
                        shedShelf(*sh);
                    sh->mon      = mon;
                    sh->owner    = l.get();
                    sh->edge     = edge;
                    sh->kind     = kind;
                    sh->geom     = box;
                    sh->version  = version;
                    sh->still    = 0;
                    sh->spillAcc = 0;
                    std::vector<std::pair<float, float>> poly;
                    poly.reserve(norm.size());
                    for (const auto& [nx, ny] : norm)
                        poly.push_back({box.x + nx * box.w, box.y + ny * box.h});
                    float hx = 0, hy = -1;
                    if (edge >= 200 && edge < 300) { hx = -1; hy = 0; }
                    else if (edge >= 300) { hx = 1; hy = 0; }
                    sh->pile.build(poly, Drifts::maxHeight(), hx, hy);
                    sh->box = boundsOf(poly, Drifts::maxHeight());
                } else
                    sh->still += dt;
                sh->visible = sh->pile.valid();
                sh->seen    = true;
            };

            if (api != g.alphas.end() && api->second.valid) {
                for (size_t r = 0; r < api->second.top.size(); ++r)
                    addPoly(static_cast<int>(r), api->second.top[r], api->second.version);
                for (size_t r = 0; r < api->second.bottom.size(); ++r)
                    addPoly(100 + static_cast<int>(r), api->second.bottom[r], api->second.version);
                for (size_t r = 0; r < api->second.left.size(); ++r)
                    addPoly(200 + static_cast<int>(r), api->second.left[r], api->second.version);
                for (size_t r = 0; r < api->second.right.size(); ++r)
                    addPoly(300 + static_cast<int>(r), api->second.right[r], api->second.version);
            } else if (api == g.alphas.end() || !api->second.attempted) {
                std::vector<std::pair<float, float>> topPoly, botPoly;
                roundedEdge(box, g.layerRounding->value(), true, topPoly);
                roundedEdge(box, g.layerRounding->value(), false, botPoly);
                for (auto& p : topPoly) {
                    p.first  = (p.first - box.x) / std::max<float>(box.w, 1);
                    p.second = (p.second - box.y) / std::max<float>(box.h, 1);
                }
                for (auto& p : botPoly) {
                    p.first  = (p.first - box.x) / std::max<float>(box.w, 1);
                    p.second = (p.second - box.y) / std::max<float>(box.h, 1);
                }
                addPoly(0, topPoly, 1);
                addPoly(100, botPoly, 1);
            }
        }

        for (auto it = g.shelves.begin(); it != g.shelves.end();) {
            if (isLayer(it->kind) && !it->seen) {
                shedShelf(*it);
                it = g.shelves.erase(it);
            } else
                ++it;
        }
    }

    // Reads a few pixels under and behind the shelf, so the snow can take their light.
    // Only what has just been repainted is read: that is the picture without our snow.
    void sampleAmbient(SShelf& s, PHLMONITOR mon, const CRegion& damage) {
        const auto now = std::chrono::steady_clock::now();
        if (Drifts::ambient() <= 0 || now - s.ambAt < std::chrono::seconds(10))
            return;
        const auto& p = s.pile.points();
        GLint       drawFb = 0, readFb = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFb);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, drawFb);
        while (glGetError() != GL_NO_ERROR) {}

        std::array<float, 3> sum{};
        int                  count = 0;
        const size_t         step  = std::max<size_t>(1, p.size() / 8);
        for (size_t i = step / 2; i < p.size(); i += step) {
            for (const float off : {-6.F, s.pile.maxHeight() + 4}) {
                const Vector2D at{std::floor((p[i].x + p[i].nx * off - mon->m_position.x) * mon->m_scale),
                                  std::floor((p[i].y + p[i].ny * off - mon->m_position.y) * mon->m_scale)};
                if (at.x < 0 || at.y < 0 || at.x >= mon->m_pixelSize.x || at.y >= mon->m_pixelSize.y || !damage.containsPoint(at))
                    continue;
                uint8_t px[4] = {};
                glReadPixels(at.x, at.y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                if (glGetError() != GL_NO_ERROR)
                    continue;
                for (int c = 0; c < 3; ++c)
                    sum[c] += px[c] / 255.F;
                ++count;
            }
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFb);
        if (count < 4)
            return;
        for (int c = 0; c < 3; ++c)
            s.amb[c] = sum[c] / count;
        s.ambAt = now;
    }

    // One pass over the whole monitor: thin film on the prepared field plus the
    // accumulated deposit, composited in a single shader instead of stacked blobs.
    void drawFilm(Render::CRenderContext& ctx, PHLMONITOR mon) {
        if (!g.filmProgram)
            return;
        SShelf* shelf = nullptr;
        for (auto& s : g.shelves)
            if (s.kind == SPOTS && s.owner == mon.get() && s.visible && s.dw > 0) {
                shelf = &s;
                break;
            }
        if (!shelf)
            return;
        SField* field = nullptr;
        for (auto& f : g.fields)
            if (f.mon.lock().get() == mon.get()) {
                field = &f;
                break;
            }
        const bool hasField = field && field->gw > 0;

        auto& film = g.films[mon->m_id];
        GLint prevProgram = 0, prevVao = 0, prevTex = 0, prevActive = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        if (!film.depTex || film.dw != shelf->dw || film.dh != shelf->dh) {
            if (film.depTex)
                glDeleteTextures(1, &film.depTex);
            glGenTextures(1, &film.depTex);
            glBindTexture(GL_TEXTURE_2D, film.depTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, shelf->dw, shelf->dh, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
            film.dw = shelf->dw;
            film.dh = shelf->dh;
            film.depVer = ~0u;
            shelf->dY0 = 0;
            shelf->dY1 = shelf->dh - 1;
        }
        glBindTexture(GL_TEXTURE_2D, film.depTex);
        if (film.depVer != shelf->depVer) {
            if (shelf->dY1 >= shelf->dY0) {
                const int y0 = std::clamp(shelf->dY0, 0, shelf->dh - 1), y1 = std::clamp(shelf->dY1, 0, shelf->dh - 1);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, shelf->dw, y1 - y0 + 1, GL_RED, GL_UNSIGNED_BYTE,
                                shelf->dep.data() + static_cast<size_t>(y0) * shelf->dw);
            }
            shelf->dY0 = 1 << 30;
            shelf->dY1 = -1;
            film.depVer = shelf->depVer;
        }
        if (hasField) {
            if (!film.fieldTex || film.fw != field->gw || film.fh != field->gh) {
                if (film.fieldTex)
                    glDeleteTextures(1, &film.fieldTex);
                glGenTextures(1, &film.fieldTex);
                glBindTexture(GL_TEXTURE_2D, film.fieldTex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, field->gw, field->gh, 0, GL_RED, GL_UNSIGNED_BYTE, field->w.data());
                film.fw = field->gw;
                film.fh = field->gh;
                film.fieldVer = g.fieldVersion;
            } else if (film.fieldVer != g.fieldVersion) {
                glBindTexture(GL_TEXTURE_2D, film.fieldTex);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, field->gw, field->gh, GL_RED, GL_UNSIGNED_BYTE, field->w.data());
                film.fieldVer = g.fieldVersion;
            }
        }

        g_pHyprOpenGL->blend(true);
        glUseProgram(g.filmProgram);
        glBindVertexArray(g.filmVao);
        glUniform1i(glGetUniformLocation(g.filmProgram, "uDep"), 0);
        glUniform2f(glGetUniformLocation(g.filmProgram, "uDepGrid"), shelf->dw, shelf->dh);
        glUniform2f(glGetUniformLocation(g.filmProgram, "uSize"), mon->m_size.x, mon->m_size.y);
        glUniform2f(glGetUniformLocation(g.filmProgram, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
        glUniform1f(glGetUniformLocation(g.filmProgram, "uScale"), mon->m_scale);
        const auto snow  = Drifts::snowColor();
        const auto shade = Drifts::shadeColor();
        glUniform4fv(glGetUniformLocation(g.filmProgram, "uSnow"), 1, snow.data());
        glUniform3fv(glGetUniformLocation(g.filmProgram, "uShade"), 1, shade.data());
        glUniform3fv(glGetUniformLocation(g.filmProgram, "uAmb"), 1, shelf->amb.data());
        glUniform1f(glGetUniformLocation(g.filmProgram, "uAmbient"), Drifts::ambient());
        glUniform1f(glGetUniformLocation(g.filmProgram, "uHasField"), hasField ? 1.F : 0.F);
        if (hasField) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, film.fieldTex);
            glUniform1i(glGetUniformLocation(g.filmProgram, "uField"), 1);
            glUniform2f(glGetUniformLocation(g.filmProgram, "uFieldOffset"), field->ox, field->oy);
            glUniform2f(glGetUniformLocation(g.filmProgram, "uFieldSpan"), field->sx, field->sy);
        }
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, g.noiseTex);
        glUniform1i(glGetUniformLocation(g.filmProgram, "uNoise"), 2);
        for (const auto& rect : ctx.m_data.damage.getRects()) {
            g_pHyprOpenGL->scissor(ctx, &rect);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        g_pHyprOpenGL->disableScissor();

        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, prevTex);
        glActiveTexture(prevActive);
        glBindVertexArray(prevVao);
        glUseProgram(prevProgram);

        Glints::draw(ctx, mon, glintId(*shelf));
    }

    class CShelfPassElement : public IPassElement {
      public:
        explicit CShelfPassElement(int stage) : m_stage(stage) {}

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon || !g.program)
                return {};

            if (m_stage == WALL)
                drawFilm(ctx, mon);

            static std::vector<SPatchGPU> patches;
            patches.clear();
            for (auto& s : g.shelves) {
                if (!s.visible || s.patches.empty() || !(s.kind == m_stage || (m_stage == WALL && s.kind == SPOTS)))
                    continue;
                const auto m = s.mon.lock();
                if (!m || m.get() != mon.get())
                    continue;
                if (s.pile.points().size() >= 2)
                    sampleAmbient(s, mon, ctx.m_data.damage);
                for (const auto& p : s.patches)
                    patches.push_back({p.x, p.y, p.r, p.seed, s.amb[0], s.amb[1], s.amb[2]});
            }
            if (patches.empty())
                return {};

            GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g.patchProgram);
            glBindVertexArray(g.patchVao);
            glBindBuffer(GL_ARRAY_BUFFER, g.patchVbo);
            glBufferData(GL_ARRAY_BUFFER, patches.size() * sizeof(SPatchGPU), patches.data(), GL_STREAM_DRAW);
            glUniform2f(glGetUniformLocation(g.patchProgram, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
            glUniform2f(glGetUniformLocation(g.patchProgram, "uOrigin"), mon->m_position.x, mon->m_position.y);
            glUniform1f(glGetUniformLocation(g.patchProgram, "uScale"), mon->m_scale);
            const auto snow = Drifts::snowColor();
            const auto shade = Drifts::shadeColor();
            glUniform4fv(glGetUniformLocation(g.patchProgram, "uSnow"), 1, snow.data());
            glUniform3fv(glGetUniformLocation(g.patchProgram, "uShade"), 1, shade.data());
            glUniform1f(glGetUniformLocation(g.patchProgram, "uAmbient"), Drifts::ambient());
            for (const auto& rect : ctx.m_data.damage.getRects()) {
                g_pHyprOpenGL->scissor(ctx, &rect);
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, patches.size());
            }
            g_pHyprOpenGL->disableScissor();

            glBindVertexArray(prevVao);
            glBindBuffer(GL_ARRAY_BUFFER, prevBuffer);
            glUseProgram(prevProgram);
            for (const auto& s : g.shelves)
                if (s.visible && s.kind == m_stage && s.mon.lock() == mon)
                    Glints::draw(ctx, mon, s.glintId);
            return {};
        }

        bool needsLiveBlur(Render::CRenderContext&) override {
            return false;
        }
        bool needsPrecomputeBlur(Render::CRenderContext&) override {
            return false;
        }
        const char* passName() override {
            return "CXmasShelfPassElement";
        }
        ePassElementType type() override {
            return EK_CUSTOM;
        }
        std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon)
                return std::nullopt;
            return CBox{{}, mon->m_size};
        }

      private:
        int m_stage;
    };
}

namespace Surfaces {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        const auto add = [handle](SP<IValue> v) { HyprlandAPI::addConfigValueV2(handle, v); };
        add(g.wallpaperMode = makeShared<CStringValue>("plugin:xmas:wallpaper_mode", "wallpaper snow: always, empty or off", "always"));
        add(g.wallpaperSidecar = makeShared<CStringValue>("plugin:xmas:wallpaper_sidecar", "wallpaper contours json", "~/.cache/hyprland-xmas/current.json"));
        add(g.layerDrifts = makeShared<CBoolValue>("plugin:xmas:layer_drifts", "snow piles up on wayland layers", false));
        add(g.layerEdges = makeShared<CStringValue>("plugin:xmas:layer_edges", "layer edges: top, bottom or both", "top"));
        add(g.layerRounding = makeShared<CFloatValue>("plugin:xmas:layer_rounding", "layer corner radius, px", 8.F, SFloatValueOptions{.min = 0.F, .max = 60.F}));
        add(g.layerExclude = makeShared<CStringValue>("plugin:xmas:layer_exclude", "comma separated layer namespaces to ignore", "skwd-paper,depthscape:,wallpaper"));
    }

    void initGL(GLuint program, GLuint patchProgram, GLuint filmProgram) {
        g.program      = program;
        g.patchProgram = patchProgram;
        g.filmProgram  = filmProgram;
        GLint prevVao = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao);
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SSeg), reinterpret_cast<void*>(offsetof(SSeg, x0)));
        glVertexAttribDivisor(0, 1);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SSeg), reinterpret_cast<void*>(offsetof(SSeg, x1)));
        glVertexAttribDivisor(1, 1);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(SSeg), reinterpret_cast<void*>(offsetof(SSeg, h0)));
        glVertexAttribDivisor(2, 1);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(SSeg), reinterpret_cast<void*>(offsetof(SSeg, r)));
        glVertexAttribDivisor(3, 1);
        glGenVertexArrays(1, &g.patchVao);
        glGenBuffers(1, &g.patchVbo);
        glBindVertexArray(g.patchVao);
        glBindBuffer(GL_ARRAY_BUFFER, g.patchVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SPatchGPU), reinterpret_cast<void*>(offsetof(SPatchGPU, x)));
        glVertexAttribDivisor(0, 1);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(SPatchGPU), reinterpret_cast<void*>(offsetof(SPatchGPU, ar)));
        glVertexAttribDivisor(1, 1);
        glGenVertexArrays(1, &g.filmVao);
        g.noiseTex = makeNoiseTex();
        glBindVertexArray(prevVao);
    }

    void exitGL() {
        glDeleteProgram(g.program);
        glDeleteProgram(g.patchProgram);
        glDeleteProgram(g.filmProgram);
        glDeleteVertexArrays(1, &g.filmVao);
        glDeleteTextures(1, &g.noiseTex);
        for (auto& [id, f] : g.films) {
            if (f.depTex)
                glDeleteTextures(1, &f.depTex);
            if (f.fieldTex)
                glDeleteTextures(1, &f.fieldTex);
        }
        g.films.clear();
        g.filmProgram = 0;
        g.filmVao = 0;
        g.noiseTex = 0;
        glDeleteVertexArrays(1, &g.vao);
        glDeleteBuffers(1, &g.vbo);
        glDeleteVertexArrays(1, &g.patchVao);
        glDeleteBuffers(1, &g.patchVbo);
        g.program = g.patchProgram = 0;
        g.vao = g.vbo = g.patchVao = g.patchVbo = 0;
        g.shelves.clear();
    }

    void clear() {
        if (g.shelves.empty())
            return;
        g.shelves.clear();
        g.loadedPath.clear();
        g.haveStamp = false;
        g.lastCheck = {};
        damageAll();
    }

    void updateScreenShelves(float dt) {
        const bool on = Drifts::enabled() && Drifts::place() == "screen";
        for (auto& s : g.shelves)
            if (s.kind == SCREEN)
                s.seen = false;
        if (on) {
            for (const auto& mon : State::monitorState()->monitors()) {
                if (!mon || mon->m_size.x <= 0 || mon->m_size.y <= 0)
                    continue;
                SShelf* sh = nullptr;
                for (auto& s : g.shelves)
                    if (s.kind == SCREEN && s.owner == mon.get()) {
                        sh = &s;
                        break;
                    }
                const float maxH = Drifts::maxHeight();
                if (!sh) {
                    std::vector<std::pair<float, float>> poly = {
                        {mon->m_position.x, mon->m_position.y + mon->m_size.y},
                        {mon->m_position.x + mon->m_size.x, mon->m_position.y + mon->m_size.y}};
                    SShelf s;
                    s.mon   = mon;
                    s.owner = mon.get();
                    s.kind  = SCREEN;
                    s.geom  = {mon->m_position.x, mon->m_position.y + mon->m_size.y, mon->m_size.x, 1};
                    s.box   = boundsOf(poly, maxH);
                    s.pile.build(poly, maxH);
                    if (!s.pile.valid())
                        continue;
                    g.shelves.push_back(std::move(s));
                    sh = &g.shelves.back();
                } else if (std::abs(sh->geom.w - mon->m_size.x) > 2 || std::abs(sh->geom.x - mon->m_position.x) > 2 ||
                           std::abs(sh->geom.y - (mon->m_position.y + mon->m_size.y)) > 2) {
                    sh->still = 0;
                    sh->geom  = {mon->m_position.x, mon->m_position.y + mon->m_size.y, mon->m_size.x, 1};
                }
                sh->visible = true;
                sh->seen    = true;
                sh->still += dt;
            }
        }
        for (auto it = g.shelves.begin(); it != g.shelves.end();) {
            if (it->kind == SCREEN && !it->seen) {
                shedShelf(*it);
                it = g.shelves.erase(it);
            } else
                ++it;
        }
    }

    void step(float dt, const Vector2D& cursor) {
        reloadCheck();
        std::erase_if(g.alphas, [](const auto& e) {
            const auto& layers = Desktop::layerState()->layers();
            for (const auto& l : layers)
                if (l && static_cast<const void*>(l.get()) == e.first && l->mapped())
                    return false;
            return true;
        });

        const auto m = mode();
        if (m != g.lastMode) {
            g.lastMode = m;
            damageAll();
        }
        for (auto& s : g.shelves) {
            if (s.kind == SPOTS) {
                s.visible = m != "off";
                continue;
            }
            if (s.kind != WALL)
                continue;
            s.visible = m != "off" && s.pile.valid();
            if (s.visible)
                s.still += dt;
        }

        const bool layerOn = g.layerDrifts && g.layerDrifts->value();
        if (layerOn) {
            const std::string edges = g.layerEdges ? g.layerEdges->value() : "top";
            makeLayerShelves(dt, edges);
        } else if (g.lastLayerOn) {
            for (auto it = g.shelves.begin(); it != g.shelves.end();) {
                if (isLayer(it->kind)) {
                    shedShelf(*it);
                    it = g.shelves.erase(it);
                } else
                    ++it;
            }
        }
        g.lastLayerOn = layerOn;
        updateScreenShelves(dt);

        const auto moved = cursor - g.cursor;
        g.cursor = cursor;
        {
            // the cursor ploughs a shelf the same way it ploughs window drifts
            if (std::abs(moved.x) > 0.5F && std::abs(moved.x) < 250.F) {
                for (auto& s : g.shelves) {
                    if (s.kind != SPOTS || !s.visible || s.dep.empty())
                        continue;
                    const float gx = (cursor.x - s.dox) / s.dsx * s.dw;
                    const float gy = (cursor.y - s.doy) / s.dsy * s.dh;
                    const float scale = Shovel::scale();
                    const float rad = (10.F + std::abs(moved.x) * 0.5F) * scale / kDepCell;
                    const int   R   = static_cast<int>(std::ceil(rad));
                    bool        any = false;
                    float       spill = 0;
                    for (int dy = -R; dy <= R; ++dy)
                        for (int dx = -R; dx <= R; ++dx) {
                            const int xx = static_cast<int>(gx) + dx, yy = static_cast<int>(gy) + dy;
                            if (xx < 0 || yy < 0 || xx >= s.dw || yy >= s.dh)
                                continue;
                            const float d = std::hypot(dx, dy) / rad;
                            if (d >= 1.F)
                                continue;
                            auto& c = s.dep[static_cast<size_t>(yy) * s.dw + xx];
                            const int cut = static_cast<int>(c * 0.9F * (1.F - d));
                            if (cut > 0) {
                                c = static_cast<uint8_t>(c - cut);
                                spill += cut / 255.F * kDepCell;
                                s.dY0 = std::min(s.dY0, yy);
                                s.dY1 = std::max(s.dY1, yy);
                                any = true;
                            }
                        }
                    if (any) {
                        Shovel::hit();
                        ++s.depVer;
                        const float reach = (R + 1) * kDepCell;
                        g_pHyprRenderer->damageBox({cursor.x - reach, cursor.y - reach, reach * 2, reach * 2});
                        Glints::forget(glintId(s), cursor.x, reach);
                        for (; spill >= 1.2F; spill -= 1.2F) // what the cursor scoops falls off, same as on layers
                            Drifts::spawnLump(cursor.x + ((rand() % 200) - 100) / 10.F, cursor.y - (rand() % 12) / 2.F,
                                              std::min(spill, 10.F), 1);
                    }
                }
                for (auto& s : g.shelves) {
                    if (!s.visible || s.pile.points().size() < 2)
                        continue;
                    const auto mon = s.mon.lock();
                    if (!mon || ((s.kind == WALL || s.kind == LAYER_BOTTOM) && coveredByWindow(mon, cursor.x, cursor.y)))
                        continue;
                    if (cursor.x < s.box.x - 10 || cursor.x > s.box.x + s.box.w + 10 || cursor.y < s.box.y - 10 || cursor.y > s.box.y + s.box.h + 10)
                        continue;
                    const int steps = std::max(1, static_cast<int>(std::abs(moved.x) / 8));
                    std::vector<CCurvePile::SSpill> spills;
                    bool changed = false;
                    const float scale = Shovel::scale();
                    for (int i = 1; i <= steps; ++i)
                        changed |= s.pile.shovel(cursor.x - moved.x + moved.x * i / steps, cursor.y, spills, 14.F * scale);
                    if (!changed)
                        continue;
                    Shovel::hit();
                    s.dirty = true;
                    const float sweep = (18.F + std::abs(moved.x) * 0.5F) * scale;
                    std::erase_if(s.patches, [&](const SPatch& p) { return std::hypot(p.x - cursor.x, p.y - cursor.y) < sweep; });
                    Glints::forget(glintId(s), cursor.x, sweep);
                    for (const auto& sp : spills) {
                        s.spillAcc += sp.h;
                        if (s.spillAcc >= 1.2F) {
                            Drifts::spawnLump(sp.x, sp.y, std::min(s.spillAcc, 10.F), static_cast<int>(s.kind) + 1);
                            s.spillAcc = 0;
                        }
                    }
                }
            }
        }

        for (auto& s : g.shelves) {
            if (s.kind == SPOTS) {
                if (s.visible && !s.hot.empty())
                    Glints::sprinkle(glintId(s), 800.F, dt, [&s](float& x, float& y) {
                        for (int tries = 0; tries < 6; ++tries) {
                            const uint32_t i = s.hot[rand() % s.hot.size()];
                            if (i >= s.dep.size() || s.dep[i] < 30)
                                continue;
                            const int cx = i % s.dw, cy = i / s.dw;
                            x = s.dox + (cx + 0.5F) * s.dsx / s.dw;
                            y = s.doy + (cy + 0.5F) * s.dsy / s.dh;
                            return true;
                        }
                        return false;
                    });
                continue;
            }
            for (auto& p : s.patches)
                if (p.r < p.target) {
                    p.r = std::min(p.target, p.r + dt * 0.85F);
                    s.dirty = true;
                }
            if (s.visible && s.pile.area() > 0) {
                const auto& p = s.pile.points();
                const auto& h = s.pile.heights();
                Glints::sprinkle(glintId(s), p.size() * CCurvePile::COL, dt, [&p, &h](float& x, float& y) {
                    const size_t i  = std::min(static_cast<size_t>(rand() % std::max<size_t>(p.size(), 1)), p.size() - 1);
                    const float  in = h[i] * (0.35F + 0.5F * (rand() % 100) / 100.F);
                    x               = p[i].x + p[i].nx * in;
                    y               = p[i].y + p[i].ny * in;
                    return h[i] > 2.5F;
                });
            }
            if (s.dirty) {
                damageShelf(s);
                s.dirty = false;
            }
        }
    }

    void spawnPatches(SShelf& s, int hit, float radius) {
        const auto& p = s.pile.points();
        if (hit < 0 || static_cast<size_t>(hit) >= p.size())
            return;
        const auto& q = p[hit];
        const float tx = -q.ny, ty = q.nx;
        const float h  = s.pile.heights()[hit];
        const int   n  = 1 + rand() % 2;
        for (int k = 0; k < n; ++k) {
            const float rnd  = (rand() % 1000) / 1000.F;
            const float tan  = ((rand() % 1000) / 1000.F - 0.5F) * (7.F + radius * 1.5F);
            const float out  = ((rand() % 1000) / 1000.F) * (2.0F + std::min(h, 12.F) * 0.45F) - 2.5F;
            const float size = (1.8F + std::min(h, 14.F) * 0.22F + radius * 0.35F) * (0.65F + 0.55F * rnd);
            const float x = q.x + tx * tan + q.nx * out, y = q.y + ty * tan + q.ny * out;
            // never drop older snow: a full shelf hardens the nearest pile instead
            if (s.patches.size() >= 600) {
                auto  best = s.patches.begin();
                float bd   = 1e9F;
                for (auto it = s.patches.begin(); it != s.patches.end(); ++it) {
                    const float d = std::hypot(it->x - x, it->y - y);
                    if (d < bd) {
                        bd   = d;
                        best = it;
                    }
                }
                best->target = std::min(10.F, best->target + 0.5F);
                continue;
            }
            s.patches.push_back({x, y, 0.55F, std::clamp(size, 2.0F, 8.5F), rnd});
        }
    }

    // The flake itself lands in the deposit grid, at exactly the point it touched.
    void deposit(SShelf& s, float x, float y, float radius) {
        if (s.dep.empty())
            return;
        const float fx = (x - s.dox) / s.dsx * s.dw;
        const float fy = (y - s.doy) / s.dsy * s.dh;
        const float rc = std::clamp(radius * 0.6F, 1.0F, 2.4F);
        const int   R  = static_cast<int>(std::ceil(rc * 1.8F));
        const int   cx = static_cast<int>(fx), cy = static_cast<int>(fy);
        for (int dy = -R; dy <= R; ++dy) {
            const int yy = cy + dy;
            if (yy < 0 || yy >= s.dh)
                continue;
            for (int dx = -R; dx <= R; ++dx) {
                const int xx = cx + dx;
                if (xx < 0 || xx >= s.dw)
                    continue;
                const float d2 = (dx * dx + dy * dy) / (rc * rc);
                if (d2 > 3.F)
                    continue;
                const size_t idx = static_cast<size_t>(yy) * s.dw + xx;
                auto&        c   = s.dep[idx];
                c = static_cast<uint8_t>(std::min(255, c + static_cast<int>(44.F * std::exp(-d2) + 0.5F)));
                if (c >= 40) {
                    if (s.hot.size() < 4096)
                        s.hot.push_back(idx);
                    else
                        s.hot[rand() % 4096] = idx;
                }
            }
        }
        s.dY0 = std::max(0, std::min(s.dY0, cy - R));
        s.dY1 = std::min(s.dh - 1, std::max(s.dY1, cy + R));
        ++s.depVer;
        const float reach = (R + 1) * kDepCell;
        g_pHyprRenderer->damageBox({x - reach, y - reach, reach * 2, reach * 2});
    }

    bool land(float x, float y0, float y1, float radius) {
        for (const auto& f : g.fields) {
            const auto mon = f.mon.lock();
            if (!mon || !wallpaperCanGrow(mon) || coveredByWindow(mon, x, y1))
                continue;
            const float u = (x - mon->m_position.x - f.ox) / f.sx;
            if (u < 0 || u >= 1)
                continue;
            const float v0 = (y0 - mon->m_position.y - f.oy) / f.sy;
            const float v1 = (y1 - mon->m_position.y - f.oy) / f.sy;
            if (v1 < 0 || v0 >= 1)
                continue;
            const int cx = std::min(f.gw - 1, static_cast<int>(u * f.gw));
            const int r0 = std::clamp(static_cast<int>(std::floor(v0 * f.gh)), 0, f.gh - 1);
            const int r1 = std::clamp(static_cast<int>(std::floor(v1 * f.gh)), 0, f.gh - 1);
            // a bounded share per branch: each row has its own small chance,
            // summing to the branch's catch, and the flake lands where it really is
            const int rStart = v0 < 0 ? 0 : r0 + 1;
            for (int r = rStart; r <= r1; ++r) {
                const float p = f.catchP[r * f.gw + cx];
                if (p <= 0.F || (rand() % 10000) / 10000.F >= p)
                    continue;
                for (auto& s : g.shelves)
                    if (s.kind == SPOTS && s.owner == mon.get()) {
                        deposit(s, x, y1, radius);
                        return true;
                    }
                break;
            }
        }
        for (auto& s : g.shelves) {
            if (!s.visible || s.still < 0.5F || s.pile.points().size() < 2)
                continue;
            const auto mon = s.mon.lock();
            if (!mon)
                continue;
            if (s.kind == WALL && !wallpaperCanGrow(mon))
                continue;
            if (s.kind == WALL && !g.fields.empty())
                continue;
            if ((s.kind == WALL || s.kind == LAYER_BOTTOM) && coveredByWindow(mon, x, y1))
                continue;
            if (x < s.box.x - 4 || x > s.box.x + s.box.w + 4 || y1 < s.box.y - 4 || y0 > s.box.y + s.box.h + 4)
                continue;
            std::vector<CCurvePile::SSpill> spills;
            if (rand() % 5 < 2) // not every flake that could, sticks
                continue;
            int hit = -1;
            if (!s.pile.land(x, y0, y1, radius, Drifts::rate(), spills, &hit))
                continue;
            spawnPatches(s, hit, radius);
            s.dirty = true;
            for (const auto& sp : spills) {
                s.spillAcc += sp.h;
                if (s.spillAcc >= 1.2F) {
                    Drifts::spawnLump(sp.x, sp.y, std::min(s.spillAcc, 10.F), static_cast<int>(s.kind) + 1);
                    s.spillAcc = 0;
                }
            }
            return true;
        }
        return false;
    }




    void onStage(eRenderStage stage, Render::CRenderContext& ctx, PHLMONITOR mon) {
        if (stage == RENDER_BEGIN) {
            sampleLayers();
            return;
        }
        if (!mon || !g.program)
            return;
        int want = -1;
        if (stage == RENDER_POST_WALLPAPER)
            want = WALL;
        else if (stage == RENDER_PRE_WINDOWS)
            want = LAYER_BOTTOM;
        else if (stage == RENDER_LAST_MOMENT)
            want = LAYER_TOP;
        else if (stage == RENDER_POST_WINDOWS)
            want = SCREEN;
        if (want < 0)
            return;

        bool any = false;
        for (const auto& s : g.shelves) {
            if (!s.visible || !(s.kind == want || (want == WALL && s.kind == SPOTS)) || (s.kind != SPOTS && s.pile.area() <= 0 && s.patches.empty()))
                continue;
            const auto m = s.mon.lock();
            if (m && m.get() == mon.get()) {
                any = true;
                break;
            }
        }
        if (any)
            ctx.m_pass.add(makeUnique<CShelfPassElement>(want));
    }
}
