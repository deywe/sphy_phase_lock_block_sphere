# Deterministic Phase-Lock vs. Probabilistic Sampling (SPHY)

**Generic Industrial Formulation and Cryptographic Auditing of the SPHY Paradigm**

**Deywe Okabe**  
Harpia Quantum Black Swan Research  
December 2026

---

## Abstract

In a deterministic universe, hidden variables are not secret pieces of nature — they are simply the name given to the probabilistic guesses that theory has to invent when it does not read the continuous state directly, not out of incompetence or malice, only because the right ruler, silicon, was being used upside down.

---

## 1. Introduction and Industrial Positioning

This document describes, at the level of a generic technical specification protected with respect to intellectual property (IP), the comparative architecture between two measurement regimes operating on a continuous oscillator subject to thermal perturbation:

- **Probabilistic Regime (Unsynchronized):** discrete reading without a common phase reference, in which the projection of the continuous state reduces to independent statistical sampling.
- **Deterministic Regime (SPHY / Phase-Lock):** continuous reading via closed-loop phase feedback, in which the control agent tracks the angular evolution of the system in real time, with cryptographic traceability per frame.

No proprietary parameters, internal calibration constants, or specific production coupling topologies are disclosed in this specification; all equations below employ generic operators and gains.

---

## Live API Access (SPHY V2 Bare-Metal)

The hosted verification API is available at:

**https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/**

To request an API token for testing, send a direct message on LinkedIn:

**https://www.linkedin.com/in/deywe-okabe-0b53035b/**

The token is issued with the dedicated scope `sphy_v2_baremetal` and must be sent as `Authorization: Bearer <TOKEN>` on protected endpoints. The public zero-math auditor and the full verification instructions are available in [`Bare-metal/api_sphy_v2_baremetal/`](Bare-metal/api_sphy_v2_baremetal/).

---

## 2. Generic Dynamic Model

### 2.1 Continuous Plant Under Perturbation

Consider a continuous phase system $\varphi_s(t) \in [0, 2\pi)$ evolving with nominal angular frequency $\omega_0 > 0$ under an additive perturbation $\xi(t)$ of zero mean and finite variance $\sigma^2$:

$$
\varphi_s(t) = \omega_0 t + \xi(t) \quad (\mathrm{mod}\ 2\pi).
$$

The observable linear projection onto the reference axis is given by $z_s(t) = \cos(\varphi_s(t)) \in [-1, 1]$.

### 2.2 Regime A: Random Sampling (Without Phase-Lock)

When measurement occurs at random instants or phases $\varphi_r \sim U[0, 2\pi)$, decoupled from $\varphi_s(t)$, the observed variable $z_r = \cos(\varphi_r)$ carries neither memory nor phase coherence with the plant. The stationary probability density converges to the arcsine distribution:

$$
p(z_r) = \frac{1}{\pi\sqrt{1 - z_r^2}}, \quad z_r \in (-1, 1).
$$

From this perspective, the extreme dispersion around $z_r = \pm 1$ arises exclusively from the lack of synchronization between the instrument and the continuous phase of the system, rather than from any intrinsic indeterminacy of the plant.

### 2.3 Regime B: Deterministic Closed-Loop Control (SPHY)

In the deterministic regime, a phase estimator $\varphi_a(t)$ operates coupled to the observed signal through an angular error bounded to the interval $(-\pi, \pi]$:

$$
e(t) = \mathrm{atan2}(\sin(\varphi_s(t) - \varphi_a(t)),\ \cos(\varphi_s(t) - \varphi_a(t))).
$$

The generic update law combines a nonlinear synchronization coupling term with a proportional-integral (PI) compensator parameterized by protected design constants $K_c$, $K_p$, and $K_i$:

$$
u(t) = K_c \sin(e(t)) + K_p e(t) + K_i \int_{0}^{t} e(\tau)\,d\tau.
$$

$$
\dot{\varphi}_a(t) = \omega_0 + u(t).
$$

The instantaneous quality of synchronization is quantified by the normalized order parameter $R(t) \in [0, 1]$ and the alignment projection $z_{\mathrm{SPHY}}(t)$:

$$
R(t) = \frac{1}{2} | e^{i\varphi_s(t)} + e^{i\varphi_a(t)} |, \quad z_{\mathrm{SPHY}}(t) = \cos(e(t)).
$$

---

## 3. Integrity and Auditing Protocol (SHA-256 Ledger)

To guarantee reproducibility and auditability on deterministic hardware, each discrete iteration $k$ records a telemetry block cryptographically chained to the previous state:

$$
H_k = \mathrm{SHA256}(k \Vert \varphi_s(t_k) \Vert \varphi_a(t_k) \Vert R(t_k) \Vert H_{k-1}),
$$

with initial seed $H_0 = 0^{256}$ and serialized concatenation operator $\Vert$. Any retroactive alteration to phase, coherence, or temporal order invalidates the entire subsequent chain.

---

## 4. Structural Comparison

| Criterion | Probabilistic Regime | Deterministic Regime (SPHY) |
|---|---|---|
| Phase reference | None (random instants) | Closed loop (phase-lock) |
| Distribution of $z$ | Arcsine $p(z) = 1 / (\pi\sqrt{1 - z^2})$ | Concentrated near $z \approx +1$ |
| Coherence $R(t)$ | Undefined / unstable | Locked at a high steady state |
| Origin of apparent noise | Sampling desynchronization | Thermal perturbation filtered by the loop |
| Auditability | A posteriori statistics | Deterministic SHA-256 chain |

---

## 5. Conclusion

This formal comparison demonstrates that the U-shaped statistical behavior (arcsine distribution) emerges naturally when a continuous signal is observed without phase synchronization. By replacing independent sampling with continuous closed-loop reading backed by a chained cryptographic record, the system preserves high coherence even under thermal noise, eliminating the need to postulate hidden variables to compensate for the instrument's lack of synchronization.

---

## Repository Contents

This repository contains only the reproducibility and validation package for the specification above:

| File | Description |
|---|---|
| `Deterministic Phase-Lock vs Probabilistic Sampling (SPHY) - EN.pdf` | English version of the technical specification. |
| `Deterministic Phase-Lock vs Probabilistic Sampling (SPHY).pdf` | Portuguese version of the technical specification. |
| `reprodutor_validador.py` | Validator/reproducer script. It contains **no simulation mathematics**: it only reads the precomputed CSV columns, animates the four panels with Matplotlib, and recomputes/validates the chained SHA-256 ledger in real time. |
| `dataset_sphy.csv` | Precomputed telemetry dataset with 1500 frames, from $t = 0.02$ s to $t = 30.00$ s: frame, time, system phase, agent phase, angular error, SPHY projection, coherence $R$, random shot values, unit-circle coordinates (`x_*`, `y_*`), and per-frame SHA-256 hash. |
| `README.md` | This documentation. |

### Dataset and Ledger

- Frames: **1500** (`frame` 1 to 1500, step 0.02 s).
- The bundled `dataset_sphy.csv` passes the SHA-256 chain validation with **0 invalid frames**.
- The hash payload recomputed by the validator is:

```text
frame|phi_sistema|phi_agente|coerencia_R|previous_sha256
```

with phases and coherence formatted to 5 decimal places, starting from genesis hash `"0" * 64`.

---

## Python Requirements

The script was tested with **Python 3.10.12** and **Matplotlib 3.10.9**.

**Requirements list:**

- Python **3.8+**
- `matplotlib >= 3.5` (provides `matplotlib.pyplot`, `matplotlib.animation.FuncAnimation`, `matplotlib.patches.Circle`; installs its own dependencies such as NumPy)
- Python standard library only: `hashlib`, `csv`, `sys`, `os`

No direct dependency on NumPy, SciPy, or Pandas is required by the script.

Install the dependency:

```bash
python3 -m pip install --user "matplotlib>=3.5"
```

On minimal Linux installations without a GUI backend, install Tk support as well, for example:

```bash
sudo apt install python3-tk
```

Equivalent `requirements.txt` content:

```text
matplotlib>=3.5
```

---

## Usage

Run the validator/reproducer from this directory:

```bash
python3 reprodutor_validador.py
```

Or pass a custom CSV path:

```bash
python3 reprodutor_validador.py dataset_sphy.csv
```

A Matplotlib animation window opens with four panels:

1. **Unit circle:** system phase, SPHY phase-lock agent, and random shot using coordinates already present in the CSV.
2. **Random-shot distribution:** accumulated histogram of $z_r$, reproducing the U-shaped arcsine density.
3. **SPHY stability vs. random shot:** sliding 200-point time series of coherence $R(t)$, $\cos(\Delta\Phi)$, and random shot $z(t)$.
4. **Telemetry and SHA-256 validation:** live frame number, time, $R(t)$, angular error, projections, hash prefix, and validity status.

When the animation finishes, the console prints the final SHA-256 validation report (total frames, invalid frames, and whether the ledger is intact). Closing the window exits cleanly.

---

**Deywe Okabe**  
Harpia Quantum Black Swan Research
