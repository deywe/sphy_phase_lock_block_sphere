#!/usr/bin/env python3
# =============================================================================
# AUDITOR PYTHON — SPHY V2 BARE-METAL C99 (ZERO-MATH / SHA-256 + RDTSC)
# =============================================================================
# Lê o dataset CSV gerado por sphy_v2_baremetal.c, verifica a integridade da
# cadeia SHA-256, monotonicidade do atomic_ts_ns, zero-heap (sbrk) e imprime
# o relatório completo de métricas e telemetria no terminal.
#
# Uso:
#   python3 auditar_sphy_v2_baremetal.py
#   python3 auditar_sphy_v2_baremetal.py dataset_sphy_v2.csv
# =============================================================================

import csv
import hashlib
import os
import sys

ARQUIVO_CSV = "dataset_sphy_v2.csv"
GENESIS_HASH = "0" * 64


def auditar_csv(csv_path):
    if not os.path.exists(csv_path):
        print(f"[ERRO] Arquivo não encontrado: {csv_path}")
        sys.exit(1)

    n = 0
    invalidos = []
    ts_regressoes = 0
    prev_hash = GENESIS_HASH
    prev_ts = None

    ts_primeiro = None
    ts_ultimo = None
    t_sim_ultimo = 0.0

    tsc_min = None
    tsc_max = None
    tsc_sum = 0

    R_sum = 0.0
    bit_flips = 0
    zero_heap_vals = set()
    static_mem_bytes = None
    heap_delta_max = 0
    ultimo_hash_csv = ""

    with open(csv_path, "r", encoding="utf-8", newline="") as f:
        leitor = csv.DictReader(f)
        for row in leitor:
            n += 1
            frame = int(row["frame"])
            ts_ns = int(row["atomic_ts_ns"])
            dtsc = int(row["rdtsc_ticks"])
            phi_atacado = float(row["phi_sistema_atacado"])
            phi_agente = float(row["phi_agente"])
            R_val = float(row["coerencia_R"])
            bit_flip = int(row["bit_flip"])
            hash_csv = row["sha256"].strip().lower()

            # 1. Verificação da cadeia SHA-256 (payload idêntico ao C99 — precisão .8f)
            payload = (
                f"{frame}|{phi_atacado:.8f}|{phi_agente:.8f}|"
                f"{R_val:.8f}|{bit_flip}|{prev_hash}"
            )
            hash_esperado = hashlib.sha256(payload.encode()).hexdigest()
            if hash_esperado != hash_csv:
                invalidos.append(frame)
            prev_hash = hash_csv
            ultimo_hash_csv = hash_csv

            # 2. Monotonicidade do relógio atômico (CLOCK_MONOTONIC_RAW)
            if prev_ts is not None and ts_ns < prev_ts:
                ts_regressoes += 1
            prev_ts = ts_ns
            if ts_primeiro is None:
                ts_primeiro = ts_ns
            ts_ultimo = ts_ns

            # 3. Telemetria de execução e coerência
            t_sim_ultimo = float(row["tempo_s"])
            tsc_sum += dtsc
            if tsc_min is None or dtsc < tsc_min:
                tsc_min = dtsc
            if tsc_max is None or dtsc > tsc_max:
                tsc_max = dtsc
            R_sum += R_val
            bit_flips += bit_flip

            # 4. Auditoria de memória (Zero Heap / sbrk)
            if "zero_heap" in row:
                zero_heap_vals.add(int(row["zero_heap"]))
            if "static_mem_bytes" in row and static_mem_bytes is None:
                static_mem_bytes = int(row["static_mem_bytes"])
            if "heap_delta_bytes" in row:
                hd = int(row["heap_delta_bytes"])
                if abs(hd) > abs(heap_delta_max):
                    heap_delta_max = hd

    if n == 0:
        print("[ERRO] CSV vazio.")
        sys.exit(1)

    wall_s = (ts_ultimo - ts_primeiro) * 1e-9 if n > 1 else 0.0
    fps = (n / wall_s) if wall_s > 0 else 0.0
    tsc_avg = tsc_sum / n
    R_avg = R_sum / n
    zero_heap_label = (
        "1 (CONFIRMADO)" if zero_heap_vals == {1}
        else (f"{sorted(zero_heap_vals)}" if zero_heap_vals else "N/A")
    )
    mem_label = f"{static_mem_bytes} bytes" if static_mem_bytes is not None else "N/A"
    chain_status = "VERIFICADA (100%)" if not invalidos else f"INVÁLIDOS: {len(invalidos)}"
    ts_status = "MONOTÔNICO (100%)" if ts_regressoes == 0 else f"REGRESSÕES: {ts_regressoes}"

    print("=" * 60)
    print(" AUDITOR PYTHON — SPHY V2 BARE-METAL C99 (ZERO-MATH)")
    print("=" * 60)
    print(f" Arquivo CSV      : {csv_path}")
    print(f" Frames Totais    : {n} ({t_sim_ultimo:.2f} s simulados)")
    print(f" Bit-Flips        : {bit_flips} ({100.0 * bit_flips / n:.2f} %)")
    print(f" Memória Estática : {mem_label} (ZERO HEAP = {zero_heap_label})")
    print(f" Heap Delta (sbrk): {heap_delta_max} bytes")
    print(f" Tempo Real (Span): {wall_s:.6f} s ({fps:.2f} frames/s)")
    print(f" RDTSC Ticks/Frame: min={tsc_min} | avg={tsc_avg:.2f} | max={tsc_max}")
    print(f" Coerência R avg  : {R_avg:.6f} ({100.0 * R_avg:.4f} %)")
    print(f" Atomic TS Order  : {ts_status}")
    print(f" Cadeia SHA-256   : {chain_status}")
    print(f" SHA-256 Final    : {ultimo_hash_csv}")
    print("=" * 60)

    if invalidos:
        print(f"[ALERTA] Primeiros frames corrompidos: {invalidos[:20]}")


if __name__ == "__main__":
    caminho = sys.argv[1] if len(sys.argv) > 1 else ARQUIVO_CSV
    auditar_csv(caminho)

