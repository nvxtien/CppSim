# Superconductor TDGL Simulator (C++17 + SDL2 + OpenGL 3)

A real-time **2D Time-Dependent Ginzburg–Landau (TDGL)** superconductor simulation written in C++17 with Dear ImGui, SDL2, and OpenGL 3.

Instead of tracking individual classical marbles, the engine simulates the macroscopic complex superconducting order parameter on a `96 × 48` grid:

$$\Psi(x, y, t) = \sqrt{n_s(x, y, t)}\, e^{i\phi(x, y, t)}$$

governed by:

$$\left(\gamma + i\right)\frac{\partial\Psi}{\partial t} = \frac{1}{2}\nabla^2\Psi + \left(\alpha(T) - |\Psi|^2 - V_{\text{imp}}(\mathbf{r})\right)\Psi$$

where $\alpha(T) = \left(\Delta(T)/\Delta(0)\right)^2$ is coupled directly to a self-consistent **BCS gap equation** solver (`src/bcs_engine.hpp`).

## Built-in Physics Presets

| Preset | Physics Demonstrated |
|---|---|
| **0. Quench from Random Noise** | Spontaneous symmetry breaking from disordered complex noise into phase domains, vortex–antivortex annihilation, and a macroscopic condensate |
| **1. Stable Supercurrent (`n = 2`)** | Eckhaus-stable topological phase winding ($k < k_c = \sqrt{2\alpha/3}$) with live quantum supercurrent vectors $\mathbf{J}_s = \operatorname{Im}(\Psi^*\nabla\Psi)$ |
| **2. Pair-Breaking Defect (`S↑`)** | Local condensate suppression forcing phase wavefronts to hollow out and bend cleanly around the obstacle |
| **3. Supercritical Vortices (`n = 5`, `J_imp = 0`)** | Pure current-driven phase-slip instability — dark $|\Psi| = 0$ quantum vortices nucleate with zero hard-coded vortex logic |
| **4. Above $T_c$ (Normal Metal)** | $\alpha(T) \le 0$ — the condensate evaporates back to zero |

## Build (macOS / Linux / Windows)

Requires **CMake ≥ 3.16**, a **C++17** compiler, **SDL2**, and **OpenGL**. Dear ImGui is fetched automatically via CMake `FetchContent`.

```bash
cd superconductor_tdgl
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/superconductor_tdgl
```

## Controls
- **Left-drag (3D View):** Orbit 360° | **Scroll:** Zoom
- **`Space`:** Pause / Resume | **`R`:** Reset | **`H`:** Toggle HUD
- **`Visual Phase Rotation` toggle:** Turns the uniform `omega_drive` visual rotation ON/OFF (in a steady supercurrent, phase stripes are stationary while the real current lives in the phase gradient $\mathbf{J}_s = \operatorname{Im}(\Psi^*\nabla\Psi)$).

## References
- V. L. Ginzburg & L. D. Landau, *Zh. Eksp. Teor. Fiz.* **20**, 1064 (1950).
- J. Bardeen, L. N. Cooper & J. R. Schrieffer, *Phys. Rev.* **108**, 1175 (1957).
- L. P. Gor'kov, *Sov. Phys. JETP* **9**, 1364 (1959).
- J. S. Langer & V. Ambegaokar, *Phys. Rev.* **164**, 498 (1967).
