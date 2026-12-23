// ============================================================================
// Cooper Pair Simulator V7 — Real Macroscopic Superconducting Condensate
// Cross-Platform: C++17 + Dear ImGui + SDL2 + OpenGL 3 (English UI + STIX Two)
//
// NO localized wavepackets! Models a REAL uniform superconducting condensate
// Psi(x, y, t) = sqrt(n_s) * exp(i * phi(x, y, t)) filling the entire crystal,
// governed by the 2D Complex Time-Dependent Ginzburg-Landau (TDGL) equation:
//   (gamma + i) dPsi/dt = 0.5 * Lap(Psi) + [ alpha(T) - |Psi|^2 - J_imp ] Psi
// with periodic-X phase twist (persistent supercurrent J_s = Im(Psi* grad Psi)):
//   - Preset 1: Clean Steady Supercurrent (n_s constant forever, straight phase waves!)
//   - Preset 2: Superfluid Flow Around Impurity (phase waves bend cleanly around S↑!)
//   - Preset 3: Vortex Shedding above Critical Current (quantum phase slips!)
//   - Preset 4: Phase Transition T >= Tc (condensate n_s -> 0, coherence vanishes!)
// ============================================================================

#include <SDL.h>
#include <SDL_opengl.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include "bcs_engine.hpp"
#include "video_recorder.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Complex = std::complex<double>;
static constexpr double PI = 3.14159265358979323846;

static constexpr int NX = 96; // crisp 96x48 macroscopic condensate grid
static constexpr int NY = 48;
static constexpr int LAT_COLS = 17;
static constexpr int LAT_ROWS = 7;

struct SimV7 {
    // Physical controls
    float T_over_Tc  = 0.15f; // temperature T / T_c (drives BCS alpha(T) = (Delta(T)/Delta(0))^2)
    float J_imp      = 0.0f;  // impurity / pair-breaking defect at center
    int   winding_n  = 2;     // Eckhaus-stable topological phase winding (k = 2*pi*n/LX < k_c = 0.816)
    float speed      = 0.70f;
    int   active_preset = 1;  // 0..4
    bool  paused     = false;
    bool  show_hud   = true;
    bool  show_lattice = true;
    bool  show_flow    = true;  // show real quantum current J_s = Im(Psi* grad Psi) in 2D!
    bool  visual_phase_rot = true; // optional uniform phase rotation omega_drive (visual aid!)
    bool  view_3d      = true;  // 3D superconducting bar view (default ON!)
    float cam_yaw      = -0.52f;
    float cam_pitch    =  0.34f;
    float cam_zoom     =  0.80f;
    bool  auto_rot     =  true;

    double LX = 24.0;
    double LY = 12.0;
    double dx = 24.0 / NX;
    double dy = 12.0 / NY;
    double sim_t = 0.0;
    uint32_t rng = 0xA5A5F00Du;

    // BCS engine for exact Delta(T)/Delta(0)
    physics::BCSData bcs;

    // Macroscopic condensate field Psi(x, y, t)
    std::vector<Complex> psi, psi_next;
    std::vector<uint8_t> rgba;
    GLuint tex_id = 0;

    // Live physical observables
    float mean_ns = 1.0f;     // average superfluid density <|Psi|^2>
    float mean_Js = 0.0f;     // average supercurrent density <J_sx>
    float phase_coh = 1.0f;   // macroscopic phase coherence

    SimV7() {
        bcs = physics::compute_bcs(0.35, 30.0);
        psi.assign(NX * NY, Complex(1.0, 0.0));
        psi_next.assign(NX * NY, Complex(1.0, 0.0));
        rgba.assign(NX * NY * 4, 0);
        reset_condensate();
    }

    float rand_sym() {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return static_cast<float>(rng & 0xFFFFu) / 32767.5f - 1.0f;
    }

    float eval_bcs_delta_ratio() const {
        if (T_over_Tc >= 1.0f) return 0.0f;
        for (size_t i = 1; i < bcs.t_rel.size(); ++i) {
            if (bcs.t_rel[i] >= T_over_Tc) {
                float t0 = bcs.t_rel[i - 1], t1 = bcs.t_rel[i];
                float d0 = bcs.delta_rel[i - 1], d1 = bcs.delta_rel[i];
                float a = (T_over_Tc - t0) / std::max(1e-5f, t1 - t0);
                return d0 + a * (d1 - d0);
            }
        }
        return 0.0f;
    }

    // Initialize uniform macroscopic superconducting plane wave:
    //   Psi(x, y) = sqrt(n_s0) * exp(i * k_s * x),   k_s = 2*pi*winding_n / LX
    void reset_condensate() {
        sim_t = 0.0;
        double d_rel = eval_bcs_delta_ratio();
        double k_s = (2.0 * PI * winding_n) / LX;
        double alpha = d_rel * d_rel;
        double ns0 = std::max(0.0, alpha - 0.5 * k_s * k_s);
        double amp = (ns0 > 1e-4) ? std::sqrt(ns0) : 0.15;

        for (int j = 0; j < NY; ++j) {
            for (int i = 0; i < NX; ++i) {
                double x = (i + 0.5) * dx;
                double ph = k_s * x;
                // Tiny physical thermal seed breaks exact y-symmetry so Eckhaus instability can nucleate!
                double jit_r = 0.03 * rand_sym();
                double jit_i = 0.03 * rand_sym();
                psi[j * NX + i] = Complex(amp * std::cos(ph) + jit_r, amp * std::sin(ph) + jit_i);
            }
        }
        update_observables_and_texture();
    }

    // Initialize disordered random quantum noise -> spontaneous symmetry breaking quench!
    void quench_from_noise() {
        sim_t = 0.0;
        winding_n = 0;
        J_imp = 0.0f;
        T_over_Tc = 0.15f;
        for (int idx = 0; idx < NX * NY; ++idx) {
            psi[idx] = Complex(0.16 * rand_sym(), 0.16 * rand_sym());
        }
        update_observables_and_texture();
    }

    // 2D Complex Time-Dependent Ginzburg-Landau (TDGL) step:
    //   dPsi/dt = (1 / (gamma + i)) * [ 0.5 * Lap(Psi) + (alpha(T) - |Psi|^2 - J_imp) * Psi ]
    //   + small thermal noise when T > 0
    void step_tdgl(double dt) {
        const double d_rel = eval_bcs_delta_ratio();
        // BCS order parameter driving term: > 0 for T < Tc, < 0 for T >= Tc
        const double alpha = (T_over_Tc < 1.0f) ? (d_rel * d_rel) : (-1.2 * (T_over_Tc - 0.96));
        const double inv_dx2 = 1.0 / (dx * dx);
        const double inv_dy2 = 1.0 / (dy * dy);
        const double imp_x = LX * 0.5, imp_y = LY * 0.5;
        const double imp_sig2 = 2.0 * 0.95 * 0.95;

        // Complex relaxation/phase factor: gamma = 0.35 relaxes amplitude cleanly to equilibrium
        // while imaginary part drives smooth coherent phase wave propagation!
        const Complex pref = Complex(1.0, 0.0) / Complex(0.38, 1.0);
        // Optional uniform phase rotation so stationary phase stripes visibly glide with k_s
        const double k_s = (2.0 * PI * winding_n) / LX;
        const double omega_drive = (visual_phase_rot && T_over_Tc < 1.0f) ? (2.2 * k_s) : 0.0;
        const double noise_amp = 0.08 * T_over_Tc * std::sqrt(dt);

        for (int j = 0; j < NY; ++j) {
            double y = (j + 0.5) * dy;
            int jm = (j > 0) ? (j - 1) : 0;          // Neumann zero-current wall at top/bottom
            int jp = (j + 1 < NY) ? (j + 1) : NY - 1;
            for (int i = 0; i < NX; ++i) {
                double x = (i + 0.5) * dx;
                int im = (i - 1 + NX) % NX;          // Periodic supercurrent ring along X
                int ip = (i + 1) % NX;

                Complex c = psi[j * NX + i];
                Complex lap = (psi[j * NX + im] - 2.0 * c + psi[j * NX + ip]) * inv_dx2
                            + (psi[jm * NX + i] - 2.0 * c + psi[jp * NX + i]) * inv_dy2;

                double v_imp = 0.0;
                if (J_imp > 0.05f) {
                    double mx = x - imp_x, my = y - imp_y;
                    v_imp = (2.8 * J_imp) * std::exp(-(mx * mx + my * my) / imp_sig2);
                }

                // Exact TDGL RHS + coherent chemical-potential phase evolution
                Complex rhs = 0.5 * lap + (alpha - std::norm(c) - v_imp) * c;
                Complex dpsi = pref * rhs - Complex(0.0, omega_drive) * c;

                Complex thermal(noise_amp * rand_sym(), noise_amp * rand_sym());
                Complex nxt = c + dt * dpsi + thermal;
                // Stability guard
                double nrm = std::abs(nxt);
                if (nrm > 1.8) nxt *= (1.8 / nrm);
                psi_next[j * NX + i] = nxt;
            }
        }
        psi.swap(psi_next);
        sim_t += dt;
    }

    void update_observables_and_texture() {
        double sum_ns = 0.0, sum_Js = 0.0;
        for (int j = 0; j < NY; ++j) {
            for (int i = 0; i < NX; ++i) {
                int ip = (i + 1) % NX;
                int im = (i - 1 + NX) % NX;
                Complex c = psi[j * NX + i];
                double ns = std::norm(c);
                sum_ns += ns;
                // Gauge-invariant supercurrent density J_sx = Im(Psi* dPsi/dx)
                Complex dpdx = (psi[j * NX + ip] - psi[j * NX + im]) / (2.0 * dx);
                sum_Js += std::imag(std::conj(c) * dpdx);
            }
        }
        mean_ns = static_cast<float>(sum_ns / (NX * NY));
        mean_Js = static_cast<float>(sum_Js / (NX * NY));

        // Render macroscopic condensate:
        //   Brightness = superfluid density |Psi(x,y)|^2 = n_s (dark hole at vortices/impurity/T>=Tc!)
        //   Crisp luminous wavefront bands = coherent quantum phase cos(phi(x,y,t)) gliding smoothly!
        for (int j = 0; j < NY; ++j) {
            for (int i = 0; i < NX; ++i) {
                Complex c = psi[j * NX + i];
                double ns = std::clamp(std::norm(c), 0.0, 1.15);
                double amp = std::sqrt(ns);
                double phi = std::arg(c);

                // Smooth electric-cyan/emerald phase wave crests gliding with the supercurrent
                double wave = 0.5 + 0.5 * std::cos(phi);
                double crest = std::pow(wave, 2.2); // crisp glowing phase wavefronts!
                double hue_mix = 0.5 + 0.5 * std::sin(phi); // gentle cyan <-> emerald phase hue shift

                double R = 8.0  + amp * (12.0 + 48.0 * crest);
                double G = 13.0 + amp * (52.0 + 135.0 * crest + 30.0 * hue_mix);
                double B = 26.0 + amp * (108.0 + 115.0 * crest - 25.0 * hue_mix);

                int dst = (j * NX + i) * 4;
                rgba[dst + 0] = static_cast<uint8_t>(std::clamp(R, 0.0, 255.0));
                rgba[dst + 1] = static_cast<uint8_t>(std::clamp(G, 0.0, 255.0));
                rgba[dst + 2] = static_cast<uint8_t>(std::clamp(B, 0.0, 255.0));
                rgba[dst + 3] = 255;
            }
        }

        if (tex_id == 0) {
            glGenTextures(1, &tex_id);
            glBindTexture(GL_TEXTURE_2D, tex_id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        } else {
            glBindTexture(GL_TEXTURE_2D, tex_id);
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, NX, NY, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }
};

static SimV7* g_v7 = nullptr;
static ImFont* g_font_ui = nullptr;
static ImFont* g_font_math_reg = nullptr, *g_font_math_ita = nullptr;
static ImFont* g_font_math_sub = nullptr, *g_font_math_sub_reg = nullptr;

struct MathCursor {
    ImDrawList* dl; float x, baseline_y;
    void text(ImFont* f, float sz, const char* s, ImU32 col, float dy = 0.0f) {
        if (!f) f = ImGui::GetFont();
        dl->AddText(f, sz, ImVec2(x, baseline_y - sz * 0.80f + dy), col, s);
        x += f->CalcTextSizeA(sz, FLT_MAX, 0.0f, s).x;
    }
    void var_sub(const char* m, bool mi, const char* sub, bool si, ImU32 col, float sz = 22.0f) {
        text(mi ? g_font_math_ita : g_font_math_reg, sz, m, col, 0.0f);
        if (sub && sub[0]) text(si ? g_font_math_sub : g_font_math_sub_reg, sz * 0.76f, sub, col, sz * 0.24f);
        x += 2.5f;
    }
    void op(const char* s, ImU32 col = IM_COL32(236, 242, 255, 255), float sz = 22.0f) {
        text(g_font_math_reg, sz, s, col, 0.0f);
    }
    void frac_simple(const char* nm, bool ni, const char* ns, bool nsi, ImU32 nc_col,
                     const char* dm, bool di, const char* ds, bool dsi, ImU32 dc_col, float sz = 18.0f) {
        ImFont* fnm = ni ? g_font_math_ita : g_font_math_reg;
        ImFont* fns = nsi ? g_font_math_sub : g_font_math_sub_reg;
        ImFont* fdm = di ? g_font_math_ita : g_font_math_reg;
        ImFont* fds = dsi ? g_font_math_sub : g_font_math_sub_reg;
        if (!fnm) fnm = ImGui::GetFont(); if (!fns) fns = ImGui::GetFont();
        if (!fdm) fdm = ImGui::GetFont(); if (!fds) fds = ImGui::GetFont();
        float ssz = sz * 0.78f;
        float nw = fnm->CalcTextSizeA(sz, FLT_MAX, 0.0f, nm).x + (ns[0] ? fns->CalcTextSizeA(ssz, FLT_MAX, 0.0f, ns).x : 0.0f);
        float dw = fdm->CalcTextSizeA(sz, FLT_MAX, 0.0f, dm).x + (ds[0] ? fds->CalcTextSizeA(ssz, FLT_MAX, 0.0f, ds).x : 0.0f);
        float fw = std::max(nw, dw) + 12.0f;
        float by = baseline_y - 7.0f;
        MathCursor nc{dl, x + (fw - nw) * 0.5f, by - 4.5f}; nc.var_sub(nm, ni, ns, nsi, nc_col, sz);
        dl->AddLine(ImVec2(x + 2, by), ImVec2(x + fw - 2, by), IM_COL32(215, 226, 250, 235), 1.5f);
        MathCursor dc{dl, x + (fw - dw) * 0.5f, by + sz * 0.90f + 2.5f}; dc.var_sub(dm, di, ds, dsi, dc_col, sz);
        x += fw + 4.0f;
    }
};

static void RenderV7UI() {
    auto& s = *g_v7;
    if (ImGui::IsKeyPressed(ImGuiKey_Space)) s.paused = !s.paused;
    if (ImGui::IsKeyPressed(ImGuiKey_R))     s.reset_condensate();
    if (ImGui::IsKeyPressed(ImGuiKey_H))     s.show_hud = !s.show_hud;

    if (!s.paused) {
        // Strictly CFL-safe substep dt = 0.010 (dx = dy = 0.25); speed scales substep count!
        const double sub_dt = 0.010;
        int n_steps = std::max(1, static_cast<int>(std::round(8.0f * s.speed)));
        for (int k = 0; k < n_steps; ++k) s.step_tdgl(sub_dt);
        s.update_observables_and_texture();
    }

    float delta_rel = s.eval_bcs_delta_ratio();
    bool superconducting = (s.T_over_Tc < 1.0f && s.mean_ns > 0.04f);

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    ImGui::Begin("CooperSimV7", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

    if (s.show_hud) {
        ImGui::TextColored(ImVec4(0.22f, 0.74f, 0.97f, 1.0f),
                           "COOPER PAIR V7 — REAL MACROSCOPIC SUPERCONDUCTING CONDENSATE Ψ(x, y, t) = √n_s e^{iφ}");
        ImGui::SameLine();
        ImGui::TextDisabled("  |  %.0f FPS  |  [Space] Pause  [R] Reset  [H] Hide HUD", io.Framerate);
        ImGui::Separator();
        ImGui::Spacing();

        auto preset_btn = [&](const char* label, int id) -> bool {
            bool active = (s.active_preset == id);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.14f, 0.52f, 0.85f, 1.00f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.62f, 0.95f, 1.00f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.10f, 0.45f, 0.78f, 1.00f));
                ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
            }
            bool clicked = ImGui::Button(label);
            if (active) ImGui::PopStyleColor(4);
            return clicked;
        };

        if (preset_btn("0: Quench Noise", 0)) {
            s.active_preset = 0; s.view_3d = false; s.show_flow = false;
            s.quench_from_noise();
        }
        ImGui::SameLine();
        if (preset_btn("1: Stable Current (n=2)", 1)) {
            s.active_preset = 1; s.T_over_Tc = 0.15f; s.J_imp = 0.0f; s.winding_n = 2;
            s.reset_condensate();
        }
        ImGui::SameLine();
        if (preset_btn("2: Defect (S↑)", 2)) {
            s.active_preset = 2; s.T_over_Tc = 0.15f; s.J_imp = 2.8f; s.winding_n = 2;
            s.reset_condensate();
        }
        ImGui::SameLine();
        if (preset_btn("3: Vortices (n=6, J_imp=0)", 3)) {
            s.active_preset = 3; s.T_over_Tc = 0.35f; s.J_imp = 0.0f; s.winding_n = 6;
            s.view_3d = false;
            s.reset_condensate();
        }
        ImGui::SameLine();
        if (preset_btn("4: Normal (T>=Tc)", 4)) {
            s.active_preset = 4; s.T_over_Tc = 1.12f; s.J_imp = 0.0f; s.winding_n = 2;
        }
        ImGui::SameLine();
        if (ImGui::Button(s.view_3d ? "Switch to 2D" : "Switch to 3D")) s.view_3d = !s.view_3d;
        ImGui::SameLine();
        ImGui::Checkbox("Lattice (+)", &s.show_lattice);
        if (s.view_3d) {
            ImGui::SameLine();
            ImGui::Checkbox("Auto-Rotate", &s.auto_rot);
        } else {
            ImGui::SameLine();
            ImGui::Checkbox("Flow J_s", &s.show_flow);
        }
        ImGui::SameLine();
        ImGui::Checkbox("Phase Glide", &s.visual_phase_rot);

        ImGui::PushItemWidth(145);
        if (ImGui::SliderFloat("Temp", &s.T_over_Tc, 0.00f, 1.15f, "%.2f Tc")) s.active_preset = 0;
        ImGui::SameLine();
        if (ImGui::SliderFloat("Impurity", &s.J_imp, 0.0f, 4.0f, "%.2f")) s.active_preset = 0;
        ImGui::SameLine();
        if (ImGui::SliderInt("Winding (Current)", &s.winding_n, 0, 6)) { s.active_preset = 0; s.reset_condensate(); }
        ImGui::SameLine();
        ImGui::PushItemWidth(100);
        ImGui::SliderFloat("Speed", &s.speed, 0.15f, 1.6f, "%.2fx");
        ImGui::PopItemWidth();
        ImGui::PopItemWidth();
        ImGui::SameLine();
        if (ImGui::Button(s.paused ? "▶ Play" : "⏸ Pause")) s.paused = !s.paused;
        ImGui::SameLine();
        if (ImGui::Button("Reset [R]")) s.reset_condensate();

        // STIX Two macroscopic condensate math bar
        ImGui::Spacing();
        ImVec2 fp0 = ImGui::GetCursorScreenPos();
        float fw = ImGui::GetContentRegionAvail().x, fh = 56.0f;
        ImDrawList* fdl = ImGui::GetWindowDrawList();
        fdl->AddRectFilled(fp0, ImVec2(fp0.x + fw, fp0.y + fh), IM_COL32(10, 14, 28, 240), 7.0f);
        fdl->AddRect(fp0, ImVec2(fp0.x + fw, fp0.y + fh), IM_COL32(42, 58, 104, 210), 7.0f);

        const ImU32 cWhite  = IM_COL32(236, 242, 255, 255);
        const ImU32 cBlue   = IM_COL32(96, 165, 250, 255);
        const ImU32 cGreen  = IM_COL32(52, 211, 153, 255);
        const ImU32 cOrange = IM_COL32(251, 146, 60, 255);
        const ImU32 cYellow = IM_COL32(253, 224, 71, 255);
        const ImU32 cRed    = IM_COL32(251, 113, 133, 255);

        MathCursor mc{fdl, fp0.x + 18.0f, fp0.y + 35.0f};
        char buf[64];

        mc.var_sub("n", true, "s", true, cBlue);
        std::snprintf(buf, sizeof(buf), " = %.3f", s.mean_ns);
        mc.op(buf, superconducting ? cBlue : cRed);

        mc.x += 28.0f;
        mc.var_sub("J", true, "s", true, cGreen);
        std::snprintf(buf, sizeof(buf), " = %.3f", s.mean_Js);
        mc.op(buf, superconducting ? cGreen : cRed);

        mc.x += 28.0f;
        mc.frac_simple("Δ(T)", false, "", false, cYellow, "Δ", false, "0", false, cOrange);
        std::snprintf(buf, sizeof(buf), " = %.2f", delta_rel);
        mc.op(buf, superconducting ? cYellow : cRed);

        mc.x += 26.0f;
        mc.frac_simple("T", true, "", false, cWhite, "T", true, "c", true, cOrange);
        std::snprintf(buf, sizeof(buf), " = %.2f", s.T_over_Tc);
        mc.op(buf, superconducting ? cWhite : cRed);

        mc.x += 28.0f;
        mc.var_sub("t", true, "", false, cYellow);
        std::snprintf(buf, sizeof(buf), " = %.2f", s.sim_t);
        mc.op(buf, cYellow);

        mc.x += 26.0f;
        mc.op(superconducting ? "Uniform coherent condensate (steady supercurrent!)" : "T >= Tc: Condensate vanishes (n_s -> 0)",
              superconducting ? cGreen : cRed, 17.0f);

        ImGui::Dummy(ImVec2(fw, fh + 4.0f));
    }

    // ========================================================================
    // MAIN CANVAS: 3D SUPERCONDUCTING BAR OR 2D VIEW
    // ========================================================================
    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImGui::BeginChild("v7_canvas", avail, true, ImGuiWindowFlags_NoScrollbar);
    ImVec2 ca = ImGui::GetContentRegionAvail();
    ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + ca.x, p0.y + ca.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (s.view_3d) {
        if (!s.paused && s.auto_rot) s.cam_yaw += 0.0032f;

        ImGui::InvisibleButton("v7_3d_orbit", ca);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            s.auto_rot = false;
            s.cam_yaw   += io.MouseDelta.x * 0.008f;
            s.cam_pitch = std::clamp(s.cam_pitch + io.MouseDelta.y * 0.008f, -1.15f, 1.15f);
        }
        if (ImGui::IsItemHovered() && std::fabs(io.MouseWheel) > 0.01f) {
            s.cam_zoom = std::clamp(s.cam_zoom + io.MouseWheel * 0.06f, 0.65f, 1.85f);
        }

        dl->AddRectFilled(p0, p1, IM_COL32(6, 10, 20, 255), 8.0f);
        dl->PushClipRect(p0, p1, true);

        float cx = p0.x + ca.x * 0.5f, cy = p0.y + ca.y * 0.52f;
        float scale = std::min(ca.x * 0.34f, ca.y * 0.58f) * s.cam_zoom;
        float cyaw = std::cos(s.cam_yaw), syaw = std::sin(s.cam_yaw);
        float cp = std::cos(s.cam_pitch), sp = std::sin(s.cam_pitch);

        // 3D superconducting bar dimensions: X in [-1.55, +1.55], Y in [-0.62, +0.62], Z in [-0.62, +0.62]
        const float HX = 1.55f, HY = 0.62f, HZ = 0.62f;

        struct P3 { float sx, sy, z; };
        auto proj = [&](float x, float y, float z) -> P3 {
            float x1 = x * cyaw - z * syaw;
            float z1 = x * syaw + z * cyaw;
            float y2 = y * cp - z1 * sp;
            float z2 = y * sp + z1 * cp;
            float persp = 4.6f / (4.6f - z2 * 0.65f);
            return {cx + x1 * scale * persp, cy - y2 * scale * persp, z2};
        };

        // 1. Subtle 3D bounding wireframe of the superconducting wire/bar
        P3 b[8] = {
            proj(-HX, -HY, -HZ), proj(HX, -HY, -HZ), proj(HX, HY, -HZ), proj(-HX, HY, -HZ),
            proj(-HX, -HY,  HZ), proj(HX, -HY,  HZ), proj(HX, HY,  HZ), proj(-HX, HY,  HZ)
        };
        const int edges[12][2] = {
            {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
        };
        for (auto& e : edges) {
            dl->AddLine(ImVec2(b[e[0]].sx, b[e[0]].sy), ImVec2(b[e[1]].sx, b[e[1]].sy), IM_COL32(70, 95, 148, 95), 1.3f);
        }

        // Helper: sample live TDGL Psi(x, y, z) by axisymmetric mapping around the wire axis
        // (exact for Preset 1 uniform plane waves, and smoothly wraps around the 3D impurity sphere in Preset 2/3!)
        auto sample_psi_3d = [&](float x3, float y3, float z3) -> Complex {
            float u = (x3 + HX) / (2.0f * HX); // [0, 1]
            int ix = std::clamp(static_cast<int>(u * (NX - 1)), 0, NX - 1);
            // Radial distance from wire axis maps to Y offset from center of 2D TDGL slice
            float r_perp = std::hypot(y3, z3);
            float v = 0.5f + 0.5f * std::clamp(r_perp / HY, 0.0f, 0.96f);
            int iy = std::clamp(static_cast<int>(v * (NY - 1)), 0, NY - 1);
            return s.psi[iy * NX + ix];
        };

        // Collect all 3D primitives (volumetric wavefront slices + crystal ions + center impurity) for back-to-front sort!
        struct Item3D {
            enum Kind { WaveTile, IonPt, ImpurityCore } kind;
            float depth;
            ImVec2 q[4];
            ImU32 col;
            float rad;
        };
        std::vector<Item3D> items;
        items.reserve(2600);

        // 2. Volumetric 3D Phase Wavefront Sheets sampled directly from live TDGL Psi(x, y, t)!
        //    Along X: 44 cross-sectional slices; each slice subdivided into 6x6 tiles so tiles
        //    near the impurity fade out cleanly (dark core) while surrounding tiles glow!
        const int SX = 44, SY = 6, SZ = 6;
        for (int ix = 0; ix < SX; ++ix) {
            float x3 = -HX + (ix + 0.5f) * (2.0f * HX / SX);
            for (int iy = 0; iy < SY; ++iy) {
                float y0 = -HY + iy * (2.0f * HY / SY);
                float y1 = -HY + (iy + 1) * (2.0f * HY / SY);
                float ym = 0.5f * (y0 + y1);
                for (int iz = 0; iz < SZ; ++iz) {
                    float z0 = -HZ + iz * (2.0f * HZ / SZ);
                    float z1 = -HZ + (iz + 1) * (2.0f * HZ / SZ);
                    float zm = 0.5f * (z0 + z1);

                    Complex c = sample_psi_3d(x3, ym, zm);
                    double ns = std::clamp(std::norm(c), 0.0, 1.1);
                    if (ns < 0.04) continue;
                    double phi = std::arg(c);
                    double wave = 0.5 + 0.5 * std::cos(phi);
                    // Only draw luminous wavefront crests (makes the 3D parallel sheets crisp & airy!)
                    double crest = std::pow(wave, 4.2);
                    if (crest < 0.14) continue;

                    double amp = std::sqrt(ns);
                    double hue = 0.5 + 0.5 * std::sin(phi);
                    int alpha = static_cast<int>(amp * crest * 68.0);
                    if (alpha < 6) continue;

                    P3 pA = proj(x3, y0, z0), pB = proj(x3, y1, z0);
                    P3 pC = proj(x3, y1, z1), pD = proj(x3, y0, z1);
                    float avg_z = 0.25f * (pA.z + pB.z + pC.z + pD.z);

                    uint8_t R = static_cast<uint8_t>(std::clamp(22.0 + 75.0 * crest, 0.0, 255.0));
                    uint8_t G = static_cast<uint8_t>(std::clamp(165.0 + 82.0 * crest + 18.0 * hue, 0.0, 255.0));
                    uint8_t B = static_cast<uint8_t>(std::clamp(245.0 - 35.0 * hue, 0.0, 255.0));
                    items.push_back({Item3D::WaveTile, avg_z,
                                     {ImVec2(pA.sx, pA.sy), ImVec2(pB.sx, pB.sy), ImVec2(pC.sx, pC.sy), ImVec2(pD.sx, pD.sy)},
                                     IM_COL32(R, G, B, alpha), 0.0f});
                }
            }
        }

        // 3. 3D Cubic Crystal Lattice (9 x 3 x 3 positive ions '+' inside the superconducting bar!)
        if (s.show_lattice) {
            const int LXN = 9, LYN = 3, LZN = 3;
            std::vector<P3> lp(LXN * LYN * LZN);
            auto lid = [&](int ix, int iy, int iz) { return (iz * LYN + iy) * LXN + ix; };

            for (int iz = 0; iz < LZN; ++iz) {
                float z0 = -HZ * 0.72f + iz * (1.44f * HZ / (LZN - 1));
                for (int iy = 0; iy < LYN; ++iy) {
                    float y0 = -HY * 0.72f + iy * (1.44f * HY / (LYN - 1));
                    for (int ix = 0; ix < LXN; ++ix) {
                        float x0 = -HX * 0.86f + ix * (1.72f * HX / (LXN - 1));
                        bool is_imp = (s.J_imp > 0.05f && ix == LXN / 2 && iy == LYN / 2 && iz == LZN / 2);
                        float jit = s.T_over_Tc * 0.055f;
                        float dxj = jit * std::sin(static_cast<float>(s.sim_t) * 14.0f + ix * 2.1f + iy * 3.3f + iz * 1.7f);
                        float dyj = jit * std::cos(static_cast<float>(s.sim_t) * 13.0f + ix * 3.1f + iy * 1.9f + iz * 2.9f);
                        P3 pt = proj(x0 + dxj, y0 + dyj, z0);
                        lp[lid(ix, iy, iz)] = pt;

                        if (is_imp) {
                            items.push_back({Item3D::ImpurityCore, pt.z, {ImVec2(pt.sx, pt.sy)},
                                             IM_COL32(251, 113, 133, 255), 11.5f});
                        } else {
                            float dk = std::clamp(0.45f + 0.55f * ((pt.z + 2.0f) / 4.0f), 0.25f, 1.0f);
                            items.push_back({Item3D::IonPt, pt.z, {ImVec2(pt.sx, pt.sy)},
                                             IM_COL32(220, 232, 255, static_cast<int>(175 * dk)), 5.0f * (0.7f + 0.3f * dk)});
                        }
                    }
                }
            }

            // Crisp 3D crystal bonds
            for (int iz = 0; iz < LZN; ++iz) {
                for (int iy = 0; iy < LYN; ++iy) {
                    for (int ix = 0; ix < LXN; ++ix) {
                        const P3& pA = lp[lid(ix, iy, iz)];
                        auto edge3 = [&](int nx, int ny, int nz) {
                            if (nx >= LXN || ny >= LYN || nz >= LZN) return;
                            const P3& pB = lp[lid(nx, ny, nz)];
                            dl->AddLine(ImVec2(pA.sx, pA.sy), ImVec2(pB.sx, pB.sy), IM_COL32(120, 148, 200, 48), 1.0f);
                        };
                        edge3(ix + 1, iy, iz);
                        edge3(ix, iy + 1, iz);
                        edge3(ix, iy, iz + 1);
                    }
                }
            }
        }

        // Unified back-to-front 3D painter sort
        std::sort(items.begin(), items.end(), [](const Item3D& a, const Item3D& b) { return a.depth < b.depth; });
        for (const auto& it : items) {
            if (it.kind == Item3D::WaveTile) {
                dl->AddQuadFilled(it.q[0], it.q[1], it.q[2], it.q[3], it.col);
            } else if (it.kind == Item3D::ImpurityCore) {
                dl->AddCircleFilled(it.q[0], it.rad + 14.0f, IM_COL32(251, 113, 133, 80));
                dl->AddCircleFilled(it.q[0], it.rad + 2.5f, it.col);
                dl->AddCircle(it.q[0], it.rad + 2.5f, IM_COL32(255, 240, 245, 240), 24, 2.0f);
                dl->AddText(ImVec2(it.q[0].x - 7.5f, it.q[0].y - 8.0f), IM_COL32(15, 10, 20, 255), "S↑");
            } else {
                dl->AddCircleFilled(it.q[0], it.rad, it.col);
                if (it.rad > 4.4f) {
                    dl->AddText(ImVec2(it.q[0].x - 3.2f, it.q[0].y - 7.5f), IM_COL32(10, 14, 26, 210), "+");
                }
            }
        }

        if (s.show_hud) {
            dl->AddText(ImVec2(p0.x + 14, p1.y - 26), IM_COL32(170, 195, 240, 210),
                        "3D View: Parallel glowing planes = coherent phase wavefronts gliding through the 3D crystal (Drag to rotate, Scroll to zoom)");
        }
        dl->PopClipRect();
        dl->AddRect(p0, p1, IM_COL32(42, 58, 104, 255), 8.0f);
    } else {
        dl->PushClipRect(p0, p1, true);

        // 1. Macroscopic condensate texture (brightness = n_s, glowing crests = coherent phase phi!)
        if (s.tex_id != 0) {
            dl->AddImage((ImTextureID)(intptr_t)s.tex_id, p0, p1);
        }

        // 2. Supercurrent flow field arrows J_s = Im(Psi* grad Psi) showing flow bending around impurity!
        if (s.show_flow) {
            const int step_x = 6, step_y = 6;
            for (int j = 3; j < NY - 2; j += step_y) {
                for (int i = 3; i < NX - 2; i += step_x) {
                    int ip = (i + 1) % NX, im = (i - 1 + NX) % NX;
                    Complex c = s.psi[j * NX + i];
                    Complex dpdx = (s.psi[j * NX + ip] - s.psi[j * NX + im]) / (2.0 * s.dx);
                    Complex dpdy = (s.psi[(j + 1) * NX + i] - s.psi[(j - 1) * NX + i]) / (2.0 * s.dy);
                    float jx = static_cast<float>(std::imag(std::conj(c) * dpdx));
                    float jy = static_cast<float>(std::imag(std::conj(c) * dpdy));
                    float mag = std::hypot(jx, jy);
                    if (mag < 0.04f) continue;

                    float ux = jx / mag, uy = jy / mag;
                    float len = std::clamp(mag * 26.0f, 8.0f, 28.0f);
                    ImVec2 a(p0.x + ((i + 0.5f) / NX) * ca.x - ux * len * 0.45f,
                             p0.y + ((j + 0.5f) / NY) * ca.y - uy * len * 0.45f);
                    ImVec2 b(a.x + ux * len, a.y + uy * len);
                    int alpha = static_cast<int>(std::clamp(mag * 190.0f, 50.0f, 185.0f));
                    dl->AddLine(a, b, IM_COL32(255, 255, 255, alpha), 1.5f);
                    ImVec2 h1(b.x - 5.0f * ux + 2.4f * uy, b.y - 5.0f * uy - 2.4f * ux);
                    ImVec2 h2(b.x - 5.0f * ux - 2.4f * uy, b.y - 5.0f * uy + 2.4f * ux);
                    dl->AddTriangleFilled(b, h1, h2, IM_COL32(255, 255, 255, alpha));
                }
            }
        }

        // 3. Crystal lattice (+) gently vibrating with thermal agitation T / Tc
        if (s.show_lattice) {
            const float gx = ca.x / (LAT_COLS + 1);
            const float gy = ca.y / (LAT_ROWS + 1);
            for (int r = 0; r < LAT_ROWS; ++r) {
                for (int c = 0; c < LAT_COLS; ++c) {
                    bool is_imp = (s.J_imp > 0.05f && c == LAT_COLS / 2 && r == LAT_ROWS / 2);
                    float jitter = s.T_over_Tc * 6.5f;
                    float jx = jitter * std::sin(static_cast<float>(s.sim_t) * 14.0f + c * 2.3f + r * 3.1f);
                    float jy = jitter * std::cos(static_cast<float>(s.sim_t) * 13.0f + c * 3.7f + r * 1.9f);
                    ImVec2 ip(p0.x + (c + 1) * gx + jx, p0.y + (r + 1) * gy + jy);
                    if (is_imp) {
                        dl->AddCircleFilled(ip, 18.0f + s.J_imp * 4.5f, IM_COL32(251, 113, 133, 55));
                        dl->AddCircleFilled(ip, 12.0f, IM_COL32(251, 113, 133, 250));
                        dl->AddText(ImVec2(ip.x - 7.5f, ip.y - 8.0f), IM_COL32(15, 10, 20, 255), "S↑");
                    } else {
                        dl->AddCircleFilled(ip, 6.2f, IM_COL32(215, 228, 250, 125));
                        dl->AddText(ImVec2(ip.x - 3.3f, ip.y - 7.8f), IM_COL32(10, 14, 26, 200), "+");
                    }
                }
            }
        }

        dl->PopClipRect();
        dl->AddRect(p0, p1, IM_COL32(42, 58, 104, 255), 8.0f);
        ImGui::Dummy(ca);
    }
    ImGui::EndChild();
    ImGui::End();
}

static std::string FindFirstExisting(const std::vector<std::string>& cands) {
    for (const auto& p : cands) if (!p.empty() && fs::exists(p)) return p;
    return "";
}

static void LoadFonts(ImGuiIO& io) {
    static const ImWchar ranges[] = {
        0x0020, 0x00FF, 0x0390, 0x03CE, 0x2013, 0x2014, 0x2190, 0x2194,
        0x2212, 0x221E, 0x221A, 0x221A, 0x23F8, 0x23F8, 0x25B6, 0x25B6, 0
    };
    std::string base_dir;
    if (char* bp = SDL_GetBasePath()) { base_dir = bp; SDL_free(bp); }
    std::string sr = FindFirstExisting({"fonts/STIXTwoText.ttf", base_dir + "fonts/STIXTwoText.ttf", "/System/Library/Fonts/Supplemental/STIXTwoText.ttf"});
    std::string si = FindFirstExisting({"fonts/STIXTwoText-Italic.ttf", base_dir + "fonts/STIXTwoText-Italic.ttf", "/System/Library/Fonts/Supplemental/STIXTwoText-Italic.ttf"});
    std::string ui = FindFirstExisting({"/System/Library/Fonts/Supplemental/Arial.ttf", "C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", sr});
    if (!ui.empty()) g_font_ui = io.Fonts->AddFontFromFileTTF(ui.c_str(), 15.5f, nullptr, ranges);
    if (!g_font_ui) g_font_ui = io.Fonts->AddFontDefault();
    if (!sr.empty()) {
        g_font_math_reg     = io.Fonts->AddFontFromFileTTF(sr.c_str(), 22.0f, nullptr, ranges);
        g_font_math_sub_reg = io.Fonts->AddFontFromFileTTF(sr.c_str(), 16.5f, nullptr, ranges);
    }
    if (!si.empty()) {
        g_font_math_ita = io.Fonts->AddFontFromFileTTF(si.c_str(), 22.0f, nullptr, ranges);
        g_font_math_sub = io.Fonts->AddFontFromFileTTF(si.c_str(), 16.5f, nullptr, ranges);
    }
}

int main(int argc, char** argv) {
    RecordConfig rec_cfg = parse_record_args(argc, argv);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) return 1;
#if defined(__APPLE__)
    const char* glsl_version = "#version 150";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    const char* glsl_version = "#version 130";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    Uint32 win_flags = SDL_WINDOW_OPENGL | (rec_cfg.enabled ? SDL_WINDOW_HIDDEN : (SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
    int win_w = rec_cfg.enabled ? rec_cfg.width : 1280;
    int win_h = rec_cfg.enabled ? rec_cfg.height : 800;
    SDL_Window* window = SDL_CreateWindow(
        "Cooper Pair V7 — Real Macroscopic Superconducting Condensate (2D TDGL)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, win_flags);
    if (!window) return 1;
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, ctx);
    SDL_GL_SetSwapInterval(rec_cfg.enabled ? 0 : 1);

    OffscreenRecorder recorder;
    if (rec_cfg.enabled && !recorder.init(rec_cfg)) return 1;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    LoadFonts(io);

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0.0f; st.FrameRounding = 5.0f; st.GrabRounding = 5.0f;
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.078f, 0.155f, 1.00f);
    st.Colors[ImGuiCol_ChildBg]  = ImVec4(0.075f, 0.105f, 0.205f, 1.00f);
    st.Colors[ImGuiCol_FrameBg]  = ImVec4(0.11f, 0.16f, 0.30f, 1.00f);

    ImGui_ImplSDL2_InitForOpenGL(window, ctx);
    ImGui_ImplOpenGL3_Init(glsl_version);

    g_v7 = new SimV7();
    if (rec_cfg.enabled) {
        g_v7->show_hud = false;
        g_v7->show_flow = false;
        if (rec_cfg.scene == 10) {
            // Scene 10: Spontaneous Symmetry Breaking — Quench from Random Noise!
            g_v7->view_3d = false;
            g_v7->show_lattice = true;
            g_v7->visual_phase_rot = false;
            g_v7->speed = 1.6f;
            g_v7->quench_from_noise();
        } else if (rec_cfg.scene == 11) {
            // Scene 11: Stable Supercurrent (n = 2) with real J_s flow arrows
            // Starts with stationary stripes (visual_phase_rot = false), turns on at t1!
            g_v7->view_3d = false;
            g_v7->show_flow = true;
            g_v7->visual_phase_rot = (rec_cfg.t_switch <= 0.0f);
            g_v7->T_over_Tc = 0.15f; g_v7->winding_n = 2; g_v7->J_imp = 0.0f;
            g_v7->reset_condensate();
        } else if (rec_cfg.scene == 12) {
            // Scene 12: Pure Supercritical Vortices (n = 6, J_imp = 0 — ZERO impurity!)
            g_v7->view_3d = false;
            g_v7->show_flow = false;
            g_v7->visual_phase_rot = true;
            g_v7->speed = 1.4f;
            g_v7->T_over_Tc = 0.35f; g_v7->winding_n = 6; g_v7->J_imp = 0.0f;
            g_v7->reset_condensate();
        } else if (rec_cfg.scene == 1) {
            // 2D Preset 1 (n=2) -> switch to 3D View at t1
            g_v7->view_3d = false;
            g_v7->auto_rot = true;
            g_v7->T_over_Tc = 0.15f; g_v7->winding_n = 2; g_v7->J_imp = 0.0f;
            g_v7->reset_condensate();
        } else if (rec_cfg.scene == 2) {
            // 3D Defect (n=2) -> t1 Vortices (n=5, J_imp=0) -> t2 Normal Metal (T >= Tc)
            g_v7->view_3d = true;
            g_v7->auto_rot = true;
            g_v7->T_over_Tc = 0.15f; g_v7->winding_n = 2; g_v7->J_imp = 2.8f;
            g_v7->reset_condensate();
        } else {
            // 3D Stable n=2 gliding smoothly
            g_v7->view_3d = true;
            g_v7->auto_rot = true;
            g_v7->T_over_Tc = 0.15f; g_v7->winding_n = 2; g_v7->J_imp = 0.0f;
            g_v7->reset_condensate();
        }
    }
    const int total_rec_frames = rec_cfg.enabled ? (int)std::ceil(rec_cfg.duration * rec_cfg.fps) : 0;
    bool sw1 = false, sw2 = false;

    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT) running = false;
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) running = false;
        }
        if (rec_cfg.enabled) {
            float cur_t = (float)recorder.frames() / (float)rec_cfg.fps;
            if (rec_cfg.scene == 11 && rec_cfg.t_switch > 0.0f && !sw1 && cur_t >= rec_cfg.t_switch) {
                g_v7->visual_phase_rot = true;
                sw1 = true;
            }
            if (rec_cfg.scene == 1 && rec_cfg.t_switch > 0.0f && !sw1 && cur_t >= rec_cfg.t_switch) {
                g_v7->view_3d = true;
                sw1 = true;
            }
            if (rec_cfg.scene == 2 && rec_cfg.t_switch > 0.0f && !sw1 && cur_t >= rec_cfg.t_switch) {
                g_v7->T_over_Tc = 0.25f; g_v7->winding_n = 5; g_v7->J_imp = 0.0f;
                g_v7->view_3d = false; // Crisp 2D view of pure current-driven vortices!
                g_v7->reset_condensate();
                sw1 = true;
            }
            if (rec_cfg.scene == 2 && rec_cfg.t_switch2 > 0.0f && !sw2 && cur_t >= rec_cfg.t_switch2) {
                g_v7->T_over_Tc = 1.12f; g_v7->winding_n = 2; g_v7->J_imp = 0.0f;
                g_v7->view_3d = true;
                g_v7->reset_condensate();
                sw2 = true;
            }
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        if (rec_cfg.enabled) {
            io.DisplaySize = ImVec2((float)rec_cfg.width, (float)rec_cfg.height);
            io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
            io.DeltaTime = 1.0f / (float)rec_cfg.fps;
        }
        ImGui::NewFrame();
        RenderV7UI();
        ImGui::Render();
        if (rec_cfg.enabled) {
            recorder.bind();
            glClearColor(0.055f, 0.078f, 0.155f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            recorder.capture_frame();
            if (recorder.frames() >= total_rec_frames) running = false;
        } else {
            glViewport(0, 0, static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x),
                       static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y));
            glClearColor(0.055f, 0.078f, 0.155f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            SDL_GL_SwapWindow(window);
        }
    }
    if (rec_cfg.enabled) recorder.finish();

    if (g_v7->tex_id) glDeleteTextures(1, &g_v7->tex_id);
    delete g_v7;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
