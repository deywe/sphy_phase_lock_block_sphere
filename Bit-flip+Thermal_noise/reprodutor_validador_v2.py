#!/usr/bin/env python3
# =============================================================================
# PARTE 2 — REPRODUTOR VALIDADOR V2 (SEM MATEMÁTICA DE SIMULAÇÃO)
# =============================================================================
# Lê o dataset CSV gerado por simulador_math_csv_v2.py, reproduz os quatro
# painéis mostrando o esforço de feedback (u_controle) lutando contra o
# ruído térmico + bit-flip (p=1.0) e valida a cadeia SHA-256 em tempo real.
#
# Execução:
#   python3 reprodutor_validador_v2.py [caminho_csv]
# =============================================================================

import csv
import hashlib
import os
import sys

import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation
from matplotlib.patches import Circle

ARQUIVO_CSV = "dataset_sphy_v2.csv"
JANELA_TEMPO = 200
GENESIS_HASH = "0" * 64


def carregar_dataset(caminho):
    if not os.path.exists(caminho):
        raise FileNotFoundError(f"CSV não encontrado: {caminho}")

    dados = {
        "frame": [], "tempo": [], "phi_sistema_atacado": [], "phi_agente": [],
        "bit_flip": [], "ruido_termico": [],
        "erro_graus": [], "erro_bruto_graus": [], "u_controle": [],
        "z_sphy": [], "R": [], "z_rand": [],
        "x_sis": [], "y_sis": [], "x_sphy": [], "y_sphy": [],
        "x_rand": [], "y_rand": [],
        "sha256": [],
    }
    with open(caminho, newline="", encoding="utf-8") as f:
        leitor = csv.DictReader(f)
        for linha in leitor:
            dados["frame"].append(int(linha["frame"]))
            dados["tempo"].append(float(linha["tempo_s"]))
            dados["phi_sistema_atacado"].append(float(linha["phi_sistema_atacado"]))
            dados["phi_agente"].append(float(linha["phi_agente"]))
            dados["bit_flip"].append(int(linha["bit_flip"]))
            dados["ruido_termico"].append(float(linha["ruido_termico"]))
            dados["erro_graus"].append(float(linha["erro_graus"]))
            dados["erro_bruto_graus"].append(float(linha["erro_bruto_graus"]))
            dados["u_controle"].append(float(linha["u_controle"]))
            dados["z_sphy"].append(float(linha["z_sphy_cos_dphi"]))
            dados["R"].append(float(linha["coerencia_R"]))
            dados["z_rand"].append(float(linha["z_rand"]))
            dados["x_sis"].append(float(linha["x_sis"]))
            dados["y_sis"].append(float(linha["y_sis"]))
            dados["x_sphy"].append(float(linha["x_sphy"]))
            dados["y_sphy"].append(float(linha["y_sphy"]))
            dados["x_rand"].append(float(linha["x_rand"]))
            dados["y_rand"].append(float(linha["y_rand"]))
            dados["sha256"].append(linha["sha256"])
    return dados


def validar_cadeia_sha256(dados):
    invalidos = []
    prev_hash = GENESIS_HASH
    for i in range(len(dados["frame"])):
        payload = (
            f"{dados['frame'][i]}|"
            f"{dados['phi_sistema_atacado'][i]:.5f}|"
            f"{dados['phi_agente'][i]:.5f}|"
            f"{dados['R'][i]:.5f}|"
            f"{dados['bit_flip'][i]}|"
            f"{prev_hash}"
        )
        esperado = hashlib.sha256(payload.encode()).hexdigest()
        if esperado != dados["sha256"][i]:
            invalidos.append(dados["frame"][i])
        prev_hash = dados["sha256"][i]
    return invalidos


class ReprodutorValidadorV2:
    def __init__(self, caminho_csv):
        self.dados = carregar_dataset(caminho_csv)
        self.total = len(self.dados["frame"])
        self.invalidos = set(validar_cadeia_sha256(self.dados))
        self.idx = 0
        self.anim = None

        self.fig = plt.figure(figsize=(12, 8))
        self.fig.suptitle(
            "SPHY V2 — Phase-Lock vs. Ruído Térmico + Bit-Flip (p=1.0) | Validação SHA-256",
            fontsize=13, fontweight="bold",
        )

        gs = self.fig.add_gridspec(
            2, 2, height_ratios=[1.15, 0.95], width_ratios=[1, 1.15],
            hspace=0.35, wspace=0.25,
        )

        # Painel 1 — Círculo unitário
        self.ax_circ = self.fig.add_subplot(gs[0, 0])
        self.ax_circ.set_xlim(-1.25, 1.25)
        self.ax_circ.set_ylim(-1.25, 1.25)
        self.ax_circ.set_aspect("equal")
        self.ax_circ.grid(alpha=0.3)
        self.ax_circ.set_title("1. Fase no Círculo (Feedback Ativo)")
        self.ax_circ.add_patch(Circle((0, 0), 1.0, fill=False,
                                      color="gray", lw=1, ls="--", alpha=0.5))
        self.linha_sis, = self.ax_circ.plot([], [], "ro-", lw=2, markersize=6,
                                            label="Alvo (c/ Ruído)")
        self.linha_sphy, = self.ax_circ.plot([], [], "go-", lw=2, markersize=5,
                                             label="SPHY (Feedback)")
        self.ponto_rand, = self.ax_circ.plot([], [], "bs", markersize=7,
                                             alpha=0.8, label="Shot Aleatório")
        self.ax_circ.legend(loc="lower left", fontsize=8)

        # Painel 2 — Histograma dos shots aleatórios
        self.ax_hist = self.fig.add_subplot(gs[0, 1])
        self.ax_hist.set_xlim(-1.05, 1.05)
        self.ax_hist.set_ylim(0, 2.5)
        self.ax_hist.set_xlabel("Projeção z")
        self.ax_hist.set_ylabel("Densidade")
        self.ax_hist.set_title("2. Distribuição Sem Phase-Lock (Arcseno)")
        self.ax_hist.grid(alpha=0.3)
        self.z_random_buf = []
        self.barras = self.ax_hist.bar([], [], width=0.06, alpha=0.6, color="#4C72B0")

        # Painel 3 — Série temporal: Coerência vs. Shot Aleatório
        self.ax_coh = self.fig.add_subplot(gs[1, 0])
        self.ax_coh.set_ylim(-1.1, 1.1)
        self.ax_coh.set_xlabel("Tempo (s)")
        self.ax_coh.set_ylabel("Coerência / Projeção z")
        self.ax_coh.set_title("3. Feedback Vencendo Ruído + Bit-Flip (p=1.0)")
        self.ax_coh.grid(alpha=0.3)
        self.linha_rand, = self.ax_coh.plot([], [], color="#4C72B0", lw=0.9,
                                            alpha=0.55, label="Shot Aleatório z(t)")
        self.linha_R, = self.ax_coh.plot([], [], color="#C44E52", lw=2.0,
                                         label="Coerência R(t)")
        self.linha_z, = self.ax_coh.plot([], [], color="#55A868", lw=1.3,
                                         ls="--", label="cos(ΔΦ)")
        self.ax_coh.legend(loc="lower left", fontsize=8)
        self.t_buf, self.R_buf, self.z_sphy_buf, self.z_rand_tempo_buf = [], [], [], []

        # Painel 4 — Telemetria + esforço de feedback + status SHA-256
        self.ax_info = self.fig.add_subplot(gs[1, 1])
        self.ax_info.axis("off")
        self.texto_info = self.ax_info.text(
            0.06, 0.5, "", transform=self.ax_info.transAxes,
            va="center", ha="left", fontsize=10.5, family="monospace",
            linespacing=1.75,
        )

        self.fig.canvas.mpl_connect("close_event", lambda _: sys.exit(0))

    def update(self, _frame):
        if self.idx >= self.total:
            self.anim.event_source.stop()
            return []

        d = self.dados
        i = self.idx
        frame = d["frame"][i]
        t = d["tempo"][i]
        valido = frame not in self.invalidos
        self.z_random_buf.append(d["z_rand"][i])

        # Painel 1
        self.linha_sis.set_data([0, d["x_sis"][i]], [0, d["y_sis"][i]])
        self.linha_sphy.set_data([0, d["x_sphy"][i]], [0, d["y_sphy"][i]])
        self.ponto_rand.set_data([d["x_rand"][i]], [d["y_rand"][i]])

        # Painel 2
        if len(self.z_random_buf) > 5:
            for rect in self.barras:
                rect.remove()
            self.barras = self.ax_hist.hist(
                self.z_random_buf, bins=30, range=(-1, 1),
                density=True, alpha=0.6, color="#4C72B0",
            )[2]

        # Painel 3
        self.t_buf.append(t)
        self.R_buf.append(d["R"][i])
        self.z_sphy_buf.append(d["z_sphy"][i])
        self.z_rand_tempo_buf.append(d["z_rand"][i])
        if len(self.t_buf) > JANELA_TEMPO:
            self.t_buf.pop(0)
            self.R_buf.pop(0)
            self.z_sphy_buf.pop(0)
            self.z_rand_tempo_buf.pop(0)

        self.ax_coh.set_xlim(self.t_buf[0], max(self.t_buf[-1], self.t_buf[0] + 1.0))
        self.linha_rand.set_data(self.t_buf, self.z_rand_tempo_buf)
        self.linha_R.set_data(self.t_buf, self.R_buf)
        self.linha_z.set_data(self.t_buf, self.z_sphy_buf)

        # Painel 4
        status = "VÁLIDO" if valido else "CORROMPIDO"
        self.texto_info.set_text(
            f"TELEMETRIA + VALIDAÇÃO SHA-256 (V2)\n"
            f"───────────────────────────────────\n"
            f"Frame:        {frame:05d} / {self.total:05d}\n"
            f"Tempo:        {t:6.2f} s\n"
            f"Bit-Flip:     {'ATIVO (180°)' if d['bit_flip'][i] == 1 else 'OFF'}\n"
            f"Ruído Térm.:  {d['ruido_termico'][i]:+6.3f} rad\n"
            f"Esforço u(t): {d['u_controle'][i]:+6.2f} rad/s\n"
            f"R(t):         {d['R'][i] * 100:6.2f} %\n"
            f"ΔΦ (pós-fb):  {d['erro_graus'][i]:+6.2f} °\n"
            f"SHA-256:      {d['sha256'][i][:18]}...\n"
            f"Quadro:       {status} | Inválidos: {len(self.invalidos)}"
        )

        self.idx += 1
        return (self.linha_sis, self.linha_sphy, self.ponto_rand,
                self.linha_rand, self.linha_R, self.linha_z,
                self.texto_info, *self.barras)

    def rodar(self):
        self.anim = FuncAnimation(self.fig, self.update, interval=30,
                                  cache_frame_data=False)
        plt.subplots_adjust(left=0.06, right=0.96, top=0.90, bottom=0.08)
        plt.show()

        print("\n" + "=" * 58)
        print("RELATÓRIO FINAL DE VALIDAÇÃO SHA-256 (V2)")
        print("=" * 58)
        print(f"Quadros totais   : {self.total}")
        print(f"Bit-flips (p=1.0): {sum(self.dados['bit_flip'])}")
        print(f"Quadros inválidos: {len(self.invalidos)}")
        if self.invalidos:
            print("Quadros corrompidos:", sorted(self.invalidos)[:20], "...")
        else:
            print("TODOS OS HASHES SHA-256 CONFEREM. Ledger íntegro.")
        print("=" * 58)


if __name__ == "__main__":
    caminho = sys.argv[1] if len(sys.argv) > 1 else ARQUIVO_CSV
    ReprodutorValidadorV2(caminho).rodar()
