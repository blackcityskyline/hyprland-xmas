#include "surfaces.hpp"
#include "curve.hpp"
#include "glints.hpp"
#include "smooth.hpp"
#include "drifts.hpp"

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

    enum eKind : uint8_t { WALL = 0, LAYER_BOTTOM = 1, LAYER_TOP = 2 };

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
        std::array<float, 3>   amb{1, 1, 1}; // scene colour around the contour
        std::chrono::steady_clock::time_point ambAt{};
    };

    struct SSeg {
        float x0, y0, nx0, ny0;
        float x1, y1, nx1, ny1;
        float h0, h1;
        float r, g, b;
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
        std::vector<SShelf>              shelves;
        std::string                      loadedPath, lastMode;
        std::filesystem::file_time_type  stamp{};
        bool                             haveStamp = false;
        uint64_t                         layout = 0;
        bool                             lastLayerOn = false;
        std::chrono::steady_clock::time_point lastCheck{};
        Vector2D                         cursor;
        std::unordered_map<const void*, SAlpha> alphas;
    } g;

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
        return {x1 - 4, y1 - maxH - 4, x2 - x1 + 8, y2 - y1 + maxH + 10};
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
            if (a.tex == tex && a.buf == buf && (a.valid || (a.w > 0 && a.h > 0)))
                continue;
            const auto now = std::chrono::steady_clock::now();
            if (a.sampled.time_since_epoch().count() && now - a.sampled < std::chrono::milliseconds(250))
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
            if (it->kind == WALL) {
                shedShelf(*it);
                it = g.shelves.erase(it);
            } else
                ++it;
        }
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
            if (s.kind != WALL)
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
            if (api == g.alphas.end() || !api->second.attempted) {
                auto in = sf->m_current.effectiveInputRegion();
                if (in.empty())
                    continue;
                auto ie = in.getExtents();
                const float sxs = sf->m_current.size.x > 0 ? static_cast<float>(lb->w) / sf->m_current.size.x : 1.F;
                const float sys = sf->m_current.size.y > 0 ? static_cast<float>(lb->h) / sf->m_current.size.y : 1.F;
                box = {lb->x + ie.x * sxs, lb->y + ie.y * sys, ie.w * sxs, ie.h * sys};
                if (box.w < 8 || box.h < 8)
                    continue;
            }
            if (box.w >= mon->m_size.x * .97F && box.h >= mon->m_size.y * .85F)
                continue;

            const auto addPoly = [&](int edge, const std::vector<std::pair<float, float>>& norm, uint32_t version) {
                if ((edge < 100 && !topOn) || (edge >= 100 && edge < 200 && !botOn) ||
                    (edge >= 200 && edge < 300 && !leftOn) || (edge >= 300 && !rightOn))
                    return;
                SShelf* sh = nullptr;
                for (auto& s : g.shelves)
                    if (s.kind != WALL && s.owner == l.get() && s.edge == edge) {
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
            if (it->kind != WALL && !it->seen) {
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

    class CShelfPassElement : public IPassElement {
      public:
        explicit CShelfPassElement(int stage) : m_stage(stage) {}

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon || !g.program)
                return {};

            static std::vector<SSeg> segs;
            segs.clear();
            for (auto& s : g.shelves) {
                if (!s.visible || s.kind != m_stage || s.pile.empty())
                    continue;
                const auto m = s.mon.lock();
                if (!m || m.get() != mon.get())
                    continue;
                sampleAmbient(s, mon, ctx.m_data.damage);
                const auto& p = s.pile.points();
                const auto  h = smoothed(s.pile.heights());
                for (size_t i = 0; i + 1 < p.size(); ++i) {
                    if (h[i] < .05F && h[i + 1] < .05F)
                        continue;
                    segs.push_back({p[i].x, p[i].y, p[i].nx, p[i].ny, p[i + 1].x, p[i + 1].y, p[i + 1].nx, p[i + 1].ny, h[i], h[i + 1], s.amb[0], s.amb[1], s.amb[2]});
                }
            }
            if (segs.empty())
                return {};

            GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g.program);
            glBindVertexArray(g.vao);
            glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
            glBufferData(GL_ARRAY_BUFFER, segs.size() * sizeof(SSeg), segs.data(), GL_STREAM_DRAW);
            glUniform2f(glGetUniformLocation(g.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
            glUniform2f(glGetUniformLocation(g.program, "uOrigin"), mon->m_position.x, mon->m_position.y);
            glUniform1f(glGetUniformLocation(g.program, "uScale"), mon->m_scale);
            const auto snow = Drifts::snowColor();
            const auto shade = Drifts::shadeColor();
            glUniform4fv(glGetUniformLocation(g.program, "uSnow"), 1, snow.data());
            glUniform3fv(glGetUniformLocation(g.program, "uShade"), 1, shade.data());
            glUniform1f(glGetUniformLocation(g.program, "uAmbient"), Drifts::ambient());

            for (const auto& rect : ctx.m_data.damage.getRects()) {
                g_pHyprOpenGL->scissor(ctx, &rect);
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, segs.size());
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

    void initGL(GLuint program) {
        g.program     = program;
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
        glBindVertexArray(prevVao);
    }

    void exitGL() {
        glDeleteProgram(g.program);
        glDeleteVertexArrays(1, &g.vao);
        glDeleteBuffers(1, &g.vbo);
        g.program = 0;
        g.vao = g.vbo = 0;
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
                if (it->kind != WALL) {
                    shedShelf(*it);
                    it = g.shelves.erase(it);
                } else
                    ++it;
            }
        }
        g.lastLayerOn = layerOn;

        const auto moved = cursor - g.cursor;
        g.cursor = cursor;
        {
            // the cursor ploughs a shelf the same way it ploughs window drifts
            if (std::abs(moved.x) > 0.5F && std::abs(moved.x) < 250.F) {
                for (auto& s : g.shelves) {
                    if (!s.visible || s.pile.points().size() < 2)
                        continue;
                    const auto mon = s.mon.lock();
                    if (!mon || (s.kind != LAYER_TOP && coveredByWindow(mon, cursor.x, cursor.y)))
                        continue;
                    if (cursor.x < s.box.x - 10 || cursor.x > s.box.x + s.box.w + 10 || cursor.y < s.box.y - 10 || cursor.y > s.box.y + s.box.h + 10)
                        continue;
                    const int steps = std::max(1, static_cast<int>(std::abs(moved.x) / 8));
                    std::vector<CCurvePile::SSpill> spills;
                    bool changed = false;
                    for (int i = 1; i <= steps; ++i)
                        changed |= s.pile.shovel(cursor.x - moved.x + moved.x * i / steps, cursor.y, spills);
                    if (!changed)
                        continue;
                    s.dirty = true;
                    Glints::forget(glintId(s), cursor.x, 18 + std::abs(moved.x));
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

    bool land(float x, float y0, float y1, float radius) {
        for (auto& s : g.shelves) {
            if (!s.visible || s.still < 0.5F || s.pile.points().size() < 2)
                continue;
            const auto mon = s.mon.lock();
            if (!mon)
                continue;
            if (s.kind == WALL && !wallpaperCanGrow(mon))
                continue;
            if (s.kind != LAYER_TOP && coveredByWindow(mon, x, y1))
                continue;
            if (x < s.box.x - 4 || x > s.box.x + s.box.w + 4 || y1 < s.box.y - 4 || y0 > s.box.y + s.box.h + 4)
                continue;
            std::vector<CCurvePile::SSpill> spills;
            if (rand() % 5 < 2) // not every flake that could, sticks
                continue;
            if (!s.pile.land(x, y0, y1, radius, Drifts::rate(), spills))
                continue;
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
        if (want < 0)
            return;

        bool any = false;
        for (const auto& s : g.shelves) {
            if (!s.visible || s.kind != want || s.pile.area() <= 0)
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
