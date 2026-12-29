# SPHY V2 Bare-Metal API — Public Verification Guide

**Harpia Quantum Deep Tech — Black Swan Research**  
Author: **Deywe Okabe**

This repository folder contains the public, zero-math verification path for the hosted SPHY V2 Bare-Metal API:

- **Hosted API:** `https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/`
- **Public auditor:** `audit_sphy_v2_baremetal.py`
- **Token requests:** via LinkedIn DM at **https://www.linkedin.com/in/deywe-okabe-0b53035b/**

The C99 engine source, internal gain schedule, synchronization loop and production configuration are proprietary and remain on the server. Only the hosted interface and the independent auditor are public. The auditor uses Python 3 standard library only and does not recompute the physics model; it verifies the cryptographic chain and execution telemetry.

> **Intellectual Property Notice.** The SPHY V2 Bare-Metal engine, real-time synchronization architecture, internal gains, cryptographic telemetry pipeline and mathematical core are the exclusive intellectual property of Harpia Quantum. This API is a generic verification and audit interface; no proprietary calibration constants or production topology are disclosed.

---

## 1. Request an API token

Tokens are issued on request. Send a direct message on LinkedIn:

**https://www.linkedin.com/in/deywe-okabe-0b53035b/**

Include your name, affiliation (optional), and intended verification purpose. You will receive a private Bearer token with the dedicated scope `sphy_v2_baremetal`.

- Tokens are stored on the server only as SHA-256 hashes.
- Do not share your token publicly.
- A missing, invalid, expired or revoked token returns **HTTP 401**.
- The token is sent on every protected request as:

```http
Authorization: Bearer <TOKEN>
```

---

## 2. Open the API / check service health

Open the hosted API page in a browser:

**https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/**

Check the public health endpoint first:

```bash
curl -sS https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/health
```

The response reports the service status, scope `sphy_v2_baremetal`, zero-heap mode and limits (`max_duracao_s`, `max_frames`).

Verify your token and inspect its scope/expiry:

```bash
export SPHY_V2_TOKEN='sphy2_...'

curl -sS \
  -H "Authorization: Bearer $SPHY_V2_TOKEN" \
  https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/v1/me
```

---

## 3. Generate a certified dataset

The main proof run uses **3000 frames = 60.0 s simulated** with **bit-flip probability 1.0**:

```bash
curl -sS -D headers.txt \
  -H "Authorization: Bearer $SPHY_V2_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"seed":"11400714819323198485","duracao_s":60,"ruido_std":0.35,"prob_bitflip":1.0,"auditor_name":"Your Name"}' \
  https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/generate \
  -o dataset_sphy_v2.csv
```

The response is a certified CSV file. The `headers.txt` file contains the execution summary headers (`X-SPHY-*`), including coherence average, RDTSC average, heap delta, frame count and final SHA-256.

Query-string form (URL-encoded):

```bash
curl -sS \
  -H "Authorization: Bearer $SPHY_V2_TOKEN" \
  "https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/generate?seed=11400714819323198485&duracao_s=60&ruido_std=0.35&prob_bitflip=1.0&auditor_name=Your%20Name" \
  -o dataset_sphy_v2.csv
```

### Accepted parameters

| Parameter | Default | Hard limit |
|---|---|---|
| `seed` | `11400714819323198485` | decimal uint64, `1 .. 18446744073709551615` |
| `duracao_s` | `60.0` | `0.02 .. 120.0` (max 6000 frames) |
| `ruido_std` | `0.35` | `0.0 .. 5.0` rad |
| `prob_bitflip` | `1.0` | `0.0 .. 1.0` |
| `auditor_name` | required | up to 80 chars; whitelist `[A-Za-z0-9 ._-]` |

`auditor_name` is written into every frame and covered by the SHA-256 chain.

### Summary headers returned by `/generate`

- `X-SPHY-Execution-Time-S` — real execution time on the server.
- `X-SPHY-Simulated-Duration-S` — simulated duration (`60.00000000` for 3000 frames).
- `X-SPHY-Frames` — frame count.
- `X-SPHY-Auditor` — auditor name embedded in the dataset.
- `X-SPHY-UTC-Timestamp` — run UTC timestamp.
- `X-SPHY-Zero-Heap` / `X-SPHY-Heap-Delta-Bytes` — zero-heap confirmation (`1` / `0`).
- `X-SPHY-Avg-RDTSC-Ticks` / `X-SPHY-TSC-Min` / `X-SPHY-TSC-Max` — hardware counter telemetry.
- `X-SPHY-Coherence-R-Avg` — average coherence `R`.
- `X-SPHY-Final-SHA256` — final hash of the chained ledger.
- `X-SPHY-Token-Scope` / `X-SPHY-Token-Client` — token identity used for the run.

---

## 4. Validate the proof with the public auditor

Run the auditor on the downloaded CSV:

```bash
python3 audit_sphy_v2_baremetal.py dataset_sphy_v2.csv
```

The auditor verifies, independently and without redoing the model math:

1. **Frame sequence** — sequential frames `1..N`.
2. **Simulated duration** — `60.00 s` for 3000 frames (`dt = 0.02 s`).
3. **Bit-flip rate** — `3000` bit-flips (`100.00 %`) when `prob_bitflip = 1.0`.
4. **Zero-heap contract** — `zero_heap = 1` on every frame, constant static memory, `heap_delta_bytes = 0` via `sbrk(0)`.
5. **Dual timestamps** — valid ISO-8601 UTC timestamps and monotonic `atomic_ts_ns` (`CLOCK_MONOTONIC_RAW`).
6. **Numeric precision** — every floating-point field serialized with `.8f`.
7. **SHA-256 ledger** — each frame hash covers all 28 pre-hash columns + previous hash; recomputes the full chain from the initial `64 × "0"` anchor.
8. **Coherence report** — prints average coherence `R`, RDTSC ticks/frame and final SHA-256.

A valid run ends with:

```text
Heap Delta (sbrk)       : 0 bytes max abs (nonzero_frames=0)
 Heap Audit              : PASS (zero_heap=1 all frames; heap_delta_bytes=0)
 Coherence R avg         : ... (>= 0.996 target for the proof run)
 Atomic TS Order         : MONOTONIC (100%)
 Frame Sequence          : SEQUENTIAL (1..3000)
 Numeric Format (0.8f)   : VALID (all fields)
 SHA-256 Chain           : VERIFIED (100%)
 Overall Verdict         : AUDIT PASSED
```

Exit code `0` means `AUDIT PASSED`; any tampering with the CSV, auditor name, timestamps, telemetry, hash chain or frame order produces `AUDIT FAILED`.

### CSV schema

The certified CSV has 30 columns:

```text
frame,tempo_s,atomic_ts_ns,utc_timestamp,auditor_name,rdtsc_ticks,zero_heap,static_mem_bytes,heap_delta_bytes,phi_sistema_limpo,phi_sistema_atacado,phi_agente,bit_flip,ruido_termico,erro_rad,erro_graus,erro_bruto_graus,u_controle,z_sphy_cos_dphi,coerencia_R,phi_rand,z_rand,x_sis,y_sis,x_sphy,y_sphy,x_rand,y_rand,sha256
```

### SHA-256 ledger payload

For each frame, the hash is computed over all CSV columns except `sha256`, in order, plus the previous frame hash (`prev_hash`), joined by `|`:

```text
frame|tempo_s|atomic_ts_ns|utc_timestamp|auditor_name|rdtsc_ticks|zero_heap|static_mem_bytes|heap_delta_bytes|phi_sistema_limpo|phi_sistema_atacado|phi_agente|bit_flip|ruido_termico|erro_rad|erro_graus|erro_bruto_graus|u_controle|z_sphy_cos_dphi|coerencia_R|phi_rand|z_rand|x_sis|y_sis|x_sphy|y_sphy|x_rand|y_rand|prev_hash
```

Initial anchor (`H_0`) = `"0" * 64`. All floating-point fields in the payload use `.8f`.

---

## 5. Endpoints

| Method | Route | Auth | Purpose |
|---|---|---|---|
| `GET` | `/` or `/panel.html` | none | Hosted verification panel. |
| `GET` | `/health` | none | Service health, scope and limits. |
| `GET` | `/v1/me` | Bearer | Token identity, scope and expiry. |
| `POST` | `/generate` | Bearer | Generate certified CSV from JSON body. |
| `GET` | `/generate?...` | Bearer | Generate certified CSV from query string. |
| `OPTIONS` | `*` | none | CORS preflight. |

Aliases for generation: `/v1/generate`, `/simulate`, `/v1/simulate`, `/api/generate`.

Base URL:

```text
https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal
```

---

## 6. Token requests and support

To request a token, report an issue or ask for a verification run, contact the author directly on LinkedIn:

**Deywe Okabe — https://www.linkedin.com/in/deywe-okabe-0b53035b/**

Please include the auditor name you want embedded in the certified CSV and the intended use of the proof.

---

**Deywe Okabe**  
Harpia Quantum Deep Tech — Black Swan Research  
Exclusive Intellectual Property — All Rights Reserved
