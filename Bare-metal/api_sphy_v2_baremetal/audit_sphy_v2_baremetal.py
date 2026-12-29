#!/usr/bin/env python3
# =============================================================================
# PYTHON AUDITOR — SPHY V2 BARE-METAL API (ZERO-MATH / SHA-256 + RDTSC)
# =============================================================================
# Copyright (c) 2026 Harpia Quantum Deep Tech — Black Swan Research.
# Author: Deywe Okabe
#
# INTELLECTUAL PROPERTY NOTICE: the SPHY V2 bare-metal core, internal gains
# and execution pipeline are exclusive intellectual property of Harpia Quantum.
# This zero-math auditor only reads the exported CSV and independently verifies:
#   - SHA-256 chain over every CSV column + previous hash (all floats .8f);
#   - auditor_name presence, format and per-run consistency;
#   - ISO-8601 UTC utc_timestamp validity;
#   - CLOCK_MONOTONIC_RAW atomic_ts_ns monotonicity;
#   - zero_heap flag and heap_delta_bytes (sbrk) invariance;
#   - frame sequencing, bit-flip counts and coherence/RDTSC telemetry.
#
# Usage:
#   python3 audit_sphy_v2_baremetal.py
#   python3 audit_sphy_v2_baremetal.py dataset_sphy_v2.csv
# =============================================================================

import csv
import hashlib
import math
import os
import re
import sys
from datetime import datetime, timezone

CSV_FILE = "dataset_sphy_v2.csv"
GENESIS_HASH = "0" * 64
TOKEN_SCOPE = "sphy_v2_baremetal"

CSV_COLUMNS = [
    "frame", "tempo_s", "atomic_ts_ns", "utc_timestamp", "auditor_name",
    "rdtsc_ticks", "zero_heap", "static_mem_bytes", "heap_delta_bytes",
    "phi_sistema_limpo", "phi_sistema_atacado", "phi_agente", "bit_flip",
    "ruido_termico", "erro_rad", "erro_graus", "erro_bruto_graus",
    "u_controle", "z_sphy_cos_dphi", "coerencia_R", "phi_rand", "z_rand",
    "x_sis", "y_sis", "x_sphy", "y_sphy", "x_rand", "y_rand", "sha256",
]

INT_FIELDS = {
    "frame", "atomic_ts_ns", "rdtsc_ticks", "zero_heap",
    "static_mem_bytes", "heap_delta_bytes", "bit_flip",
}

FLOAT_FIELDS = {
    "tempo_s", "phi_sistema_limpo", "phi_sistema_atacado", "phi_agente",
    "ruido_termico", "erro_rad", "erro_graus", "erro_bruto_graus",
    "u_controle", "z_sphy_cos_dphi", "coerencia_R", "phi_rand", "z_rand",
    "x_sis", "y_sis", "x_sphy", "y_sphy", "x_rand", "y_rand",
}

STRING_FIELDS = {"utc_timestamp", "auditor_name"}
PAYLOAD_FIELDS = CSV_COLUMNS[:-1]

INT_RE = re.compile(r"^(0|[1-9][0-9]*)$")
FLOAT_RE = re.compile(r"^-?(?:0|[1-9][0-9]*)\.[0-9]{8}$")
HEX64_RE = re.compile(r"^[0-9a-f]{64}$")
AUDITOR_RE = re.compile(r"^[A-Za-z0-9 ._-]+$")
UTC_RE = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$")


def fail(msg):
    print(f"[ERROR] {msg}")
    sys.exit(1)


def audit_csv(csv_path):
    if not os.path.exists(csv_path):
        fail(f"File not found: {csv_path}")

    n = 0
    invalid_chain = []
    format_errors = []
    frame_errors = []
    utc_errors = []
    auditor_errors = []
    heap_errors = []
    ts_regressions = []

    prev_hash = GENESIS_HASH
    prev_ts = None
    ts_first = None
    ts_last = None
    utc_first = None
    utc_last = None
    utc_first_dt = None
    utc_last_dt = None
    t_sim_last = 0.0

    tsc_min = None
    tsc_max = None
    tsc_sum = 0
    R_sum = 0.0
    bit_flips = 0

    zero_heap_vals = set()
    static_mem_bytes = None
    heap_delta_max_abs = 0
    heap_delta_nonzero = 0

    auditors_seen = set()
    last_hash_csv = ""

    with open(csv_path, "r", encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        if reader.fieldnames != CSV_COLUMNS:
            missing = [c for c in CSV_COLUMNS if c not in (reader.fieldnames or [])]
            extra = [c for c in (reader.fieldnames or []) if c not in CSV_COLUMNS]
            fail(
                "CSV header does not match the SPHY V2 Bare-Metal API schema. "
                f"missing={missing} extra={extra}"
            )

        for row in reader:
            n += 1
            raw = {}
            row_ok = True
            for col in CSV_COLUMNS:
                val = row.get(col)
                if val is None or val == "":
                    format_errors.append(n)
                    row_ok = False
                    raw[col] = ""
                else:
                    raw[col] = val

            # --- Numeric canonical format verification ------------------------
            canonical = {}
            for col in INT_FIELDS:
                s = raw[col]
                if not INT_RE.match(s):
                    format_errors.append(n)
                    row_ok = False
                    canonical[col] = s
                else:
                    canonical[col] = str(int(s))

            for col in FLOAT_FIELDS:
                s = raw[col]
                if not FLOAT_RE.match(s):
                    format_errors.append(n)
                    row_ok = False
                    canonical[col] = s
                    continue
                v = float(s)
                if not math.isfinite(v):
                    format_errors.append(n)
                    row_ok = False
                    canonical[col] = s
                    continue
                fmt = f"{v:.8f}"
                if fmt != s:
                    format_errors.append(n)
                    row_ok = False
                canonical[col] = fmt

            for col in STRING_FIELDS:
                canonical[col] = raw[col]

            if not row_ok:
                # Keep processing to report totals, but flag the row.
                pass

            # --- Auditor certificate -----------------------------------------
            auditor = raw["auditor_name"]
            if (not AUDITOR_RE.match(auditor)) or len(auditor) > 80:
                auditor_errors.append(n)
            else:
                auditors_seen.add(auditor)

            # --- Dual timestamp certificate ----------------------------------
            utc_raw = raw["utc_timestamp"]
            if not UTC_RE.match(utc_raw):
                utc_errors.append(n)
            else:
                try:
                    utc_dt = datetime.strptime(
                        utc_raw, "%Y-%m-%dT%H:%M:%S.%fZ"
                    ).replace(tzinfo=timezone.utc)
                    if utc_first is None:
                        utc_first = utc_raw
                        utc_first_dt = utc_dt
                    utc_last = utc_raw
                    utc_last_dt = utc_dt
                except ValueError:
                    utc_errors.append(n)

            try:
                frame = int(raw["frame"])
                ts_ns = int(raw["atomic_ts_ns"])
                dtsc = int(raw["rdtsc_ticks"])
                zero_heap = int(raw["zero_heap"])
                static_mem = int(raw["static_mem_bytes"])
                heap_delta = int(raw["heap_delta_bytes"])
                bit_flip = int(raw["bit_flip"])
                R_val = float(raw["coerencia_R"])
                tempo_s = float(raw["tempo_s"])
            except ValueError:
                format_errors.append(n)
                prev_hash = raw["sha256"]
                continue

            if frame != n:
                frame_errors.append(n)

            # --- SHA-256 chain (payload identical to C99, floats .8f) --------
            payload_fields = []
            for col in PAYLOAD_FIELDS:
                payload_fields.append(canonical[col])
            payload_fields.append(prev_hash)
            payload = "|".join(payload_fields)
            expected_hash = hashlib.sha256(payload.encode("utf-8")).hexdigest()
            hash_csv = raw["sha256"].strip().lower()
            if not HEX64_RE.match(hash_csv):
                format_errors.append(n)
            if expected_hash != hash_csv:
                invalid_chain.append(frame)
            prev_hash = hash_csv
            last_hash_csv = hash_csv

            # --- CLOCK_MONOTONIC_RAW monotonicity -----------------------------
            if prev_ts is not None and ts_ns < prev_ts:
                ts_regressions.append(frame)
            prev_ts = ts_ns
            if ts_first is None:
                ts_first = ts_ns
            ts_last = ts_ns

            # --- Memory / zero-heap audit -------------------------------------
            zero_heap_vals.add(zero_heap)
            if zero_heap != 1:
                heap_errors.append(n)
            if static_mem_bytes is None:
                static_mem_bytes = static_mem
            elif static_mem != static_mem_bytes:
                heap_errors.append(n)
            if heap_delta != 0:
                heap_delta_nonzero += 1
                heap_errors.append(n)
            if abs(heap_delta) > heap_delta_max_abs:
                heap_delta_max_abs = abs(heap_delta)

            # --- Telemetry -----------------------------------------------------
            t_sim_last = tempo_s
            tsc_sum += dtsc
            if tsc_min is None or dtsc < tsc_min:
                tsc_min = dtsc
            if tsc_max is None or dtsc > tsc_max:
                tsc_max = dtsc
            R_sum += R_val
            bit_flips += bit_flip

    if n == 0:
        fail("Empty CSV.")

    wall_s = (ts_last - ts_first) * 1e-9 if n > 1 else 0.0
    fps = (n / wall_s) if wall_s > 0 else 0.0
    tsc_avg = tsc_sum / n
    R_avg = R_sum / n

    zero_heap_ok = (zero_heap_vals == {1})
    zero_heap_label = "1 (CONFIRMED)" if zero_heap_ok else f"{sorted(zero_heap_vals)}"
    heap_ok = zero_heap_ok and len(heap_errors) == 0
    heap_label = (
        "PASS (zero_heap=1 all frames; heap_delta_bytes=0)"
        if heap_ok else
        f"FAIL (zero_heap={zero_heap_label}; heap_delta_violations={len(heap_errors)})"
    )
    mem_label = f"{static_mem_bytes} bytes" if static_mem_bytes is not None else "N/A"

    chain_ok = len(invalid_chain) == 0 and len(format_errors) == 0
    chain_status = (
        "VERIFIED (100%)" if chain_ok else
        f"INVALID (hash_failures={len(invalid_chain)}, format_errors={len(format_errors)})"
    )
    ts_status = (
        "MONOTONIC (100%)" if not ts_regressions else
        f"REGRESSIONS: {len(ts_regressions)}"
    )
    utc_status = (
        "VALID ISO-8601 UTC (100%)" if not utc_errors else
        f"INVALID: {len(utc_errors)}"
    )
    auditor_status = (
        "OK (single auditor_name across all frames)"
        if (len(auditors_seen) == 1 and not auditor_errors) else
        f"FAIL (unique={sorted(auditors_seen)}, invalid_rows={len(auditor_errors)})"
    )
    frame_status = (
        f"SEQUENTIAL (1..{n})" if not frame_errors else
        f"INVALID: {len(frame_errors)}"
    )

    passed = (
        chain_ok and not ts_regressions and not utc_errors and
        not auditor_errors and len(auditors_seen) == 1 and
        not frame_errors and heap_ok
    )
    verdict = "AUDIT PASSED" if passed else "AUDIT FAILED"

    print("=" * 78)
    print(" PYTHON AUDITOR — SPHY V2 BARE-METAL API (ZERO-MATH / SHA-256 + RDTSC)")
    print("=" * 78)
    print(f" CSV File                : {csv_path}")
    print(f" Token Scope             : {TOKEN_SCOPE}")
    print(f" Total Frames            : {n} ({t_sim_last:.2f} s simulated)")
    print(f" Auditor Name            : {', '.join(sorted(auditors_seen)) if auditors_seen else 'N/A'}")
    print(f" Auditor Consistency     : {auditor_status}")
    print(f" UTC Timestamp Range     : {utc_first or 'N/A'} -> {utc_last or 'N/A'}")
    print(f" UTC Anchor Validation   : {utc_status}")
    print(f" Bit-Flips               : {bit_flips} ({100.0 * bit_flips / n:.2f} %)")
    print(f" Static Memory           : {mem_label} (ZERO HEAP = {zero_heap_label})")
    print(f" Heap Delta (sbrk)       : {heap_delta_max_abs} bytes max abs "
          f"(nonzero_frames={heap_delta_nonzero})")
    print(f" Heap Audit              : {heap_label}")
    print(f" Wall Time (Span)        : {wall_s:.6f} s ({fps:.2f} frames/s)")
    print(f" RDTSC Ticks/Frame       : min={tsc_min} | avg={tsc_avg:.2f} | max={tsc_max}")
    print(f" Coherence R avg         : {R_avg:.8f} ({100.0 * R_avg:.4f} %)")
    print(f" Atomic TS Order         : {ts_status}")
    print(f" Frame Sequence          : {frame_status}")
    print(f" Numeric Format (0.8f)   : {'VALID (all fields)' if not format_errors else f'INVALID rows={len(format_errors)}'}")
    print(f" SHA-256 Chain           : {chain_status}")
    print(f" Final SHA-256           : {last_hash_csv}")
    print(f" Overall Verdict         : {verdict}")
    print("=" * 78)

    if invalid_chain:
        print(f"[ALERT] First corrupted chain frames: {invalid_chain[:20]}")
    if format_errors:
        print(f"[ALERT] First numeric/format error rows: {format_errors[:20]}")
    if utc_errors:
        print(f"[ALERT] First UTC timestamp errors: {utc_errors[:20]}")
    if ts_regressions:
        print(f"[ALERT] First atomic_ts_ns regressions: {ts_regressions[:20]}")
    if auditor_errors:
        print(f"[ALERT] First auditor_name errors: {auditor_errors[:20]}")
    if heap_errors:
        print(f"[ALERT] First zero_heap/heap_delta errors: {heap_errors[:20]}")
    if frame_errors:
        print(f"[ALERT] First frame sequence errors: {frame_errors[:20]}")

    sys.exit(0 if passed else 1)


if __name__ == "__main__":
    if len(sys.argv) > 2 or (len(sys.argv) == 2 and sys.argv[1] in ("-h", "--help")):
        print("Usage: python3 audit_sphy_v2_baremetal.py [dataset_sphy_v2.csv]")
        sys.exit(0 if len(sys.argv) == 2 and sys.argv[1] in ("-h", "--help") else 2)
    path = sys.argv[1] if len(sys.argv) > 1 else CSV_FILE
    audit_csv(path)
