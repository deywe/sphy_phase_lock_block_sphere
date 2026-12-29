#!/usr/bin/env python3
# =============================================================================
# PARTE 2 — REPRODUTOR VALIDADOR (SEM MATEMÁTICA DE SIMULAÇÃO)
# =============================================================================
# Lê o dataset CSV gerado pela Parte 1 (simulador_math_csv.py), reproduz os
# quatro painéis em animação e valida a cadeia SHA-256 encadeada em tempo real.
#
# Este arquivo NÃO contém o core matemático: não há PI, Kuramoto, SPHY, ruído,
# controle, integração nem qualquer função trigonométrica/estatística de
# plotagem. Todas as coordenadas e valores já vêm prontos do CSV. O único
# processamento é leitura de colunas, plotagem com matplotlib e verificação
# criptográfica SHA-256 do ledger.
#
# Execução:
#   python reprodutor_validador.py [caminho_csv]
# =============================================================================

import hashlib
import csv
import sys
import os

import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation
from matplotlib.patches import Circle

ARQUIVO_CSV = "dataset_sphy.csv"
JANELA_TEMPO = 200      # pontos visíveis nas séries temporais
GENESIS_HASH = "0" * 64


def carregar_dataset(caminho):
    """Lê o CSV gravado pelo simulador. Só leitura de colunas prontas."""
    if not os.path.exists(caminho):
        raise FileNotFoundError(f"CSV não encontrado: {caminho}")

    dados = {
        "frame": [], "tempo": [], "phi_sistema": [], "phi_agente": [],
        "erro_rad": [], "erro_graus": [], "z_sphy": [], "R": [],
        "phi_rand": [], "z_rand": [],
        "x_sis": [], "y_sis": [], "x_sphy": [], "y_sphy": [],
        "x_rand": [], "y_rand": [],
        "sha256": [],
    }
    with open(caminho, newline="", encoding="utf-8") as f:
        leitor = csv.DictReader(f)
        for linha in leitor:
            dados["frame"].append(int(linha["frame"]))
            dados["tempo"].append(float(linha["tempo_s"]))
            dados["phi_sistema"].append(float(linha["phi_sistema"]))
            dados["phi_agente"].append(float(linha["phi_agente"]))
            dados["erro_rad"].append(float(linha["erro_rad"]))
            dados["erro_graus"].append(float(linha["erro_graus"]))
            dados["z_sphy"].append(float(linha["z_sphy_cos_dphi"]))
            dados["R"].append(float(linha["coerencia_R"]))
            dados["phi_rand"].append(float(linha["phi_rand"]))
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
    """Recomputa a cadeia SHA-256 gravada e retorna os quadros com hash inválido.

    Semântica de ledger: cada quadro referencia o hash gravado do quadro
    anterior. Um quadro é inválido se seu hash recomputado não confere com o
    armazenado.
    """
    invalidos = []
    prev_hash = GENESIS_HASH
    for i in range(len(dados["frame"])):
        payload = (f"{dados['frame'][i]}|"
                   f"{dados['phi_sistema'][i]:.5f}|"
                   f"{dados['phi_agente'][i]:.5f}|"
                   f"{dados['R'][i]:.5f}|"
                   f"{prev_hash}")
        esperado = hashlib.sha256(payload.encode()).hexdigest()
        if esperado != dados["sha256"][i]:
            invalidos.append(dados["frame"][i])
        prev_hash = dados["sha256"][i]  # avança com o hash gravado (ledger)
    return invalidos


class ReprodutorValidador:
    def __init__(self, caminho_csv):
        self.dados = carregar_dataset(caminho_csv)
        self.total = len(self.dados["frame"])
        self.invalidos = set(validar_cadeia_sha256(self.dados))
        self.idx = 0
        self.anim = None

        # -------- Interface (mesmo layout 2x2 do simulador original) --------
        self.fig = plt.figure(figsize=(12, 8))
        self.fig.suptitle(
            "Reprodução e Validação SHA-256 — Dataset SPHY (sem core matemático)",
            fontsize=13, fontweight="bold",
        )

        gs = self.fig.add_gridspec(2, 2, height_ratios=[1.15, 0.95],
                                   width_ratios=[1, 1.15],
                                   hspace=0.35, wspace=0.25)

        # Painel 1 — Círculo unitário (coordenadas prontas do CSV)
        self.ax_circ = self.fig.add_subplot(gs[0, 0])
        self.ax_circ.set_xlim(-1.25, 1.25)
        self.ax_circ.set_ylim(-1.25, 1.25)
        self.ax_circ.set_aspect("equal")
        self.ax_circ.grid(alpha=0.3)
        self.ax_circ.set_title("1. Fase no Círculo Unitário (reprodução)")
        # Contorno do círculo como patch do matplotlib (sem np.linspace)
        self.ax_circ.add_patch(Circle((0, 0), 1.0, fill=False,
                                      color="gray", lw=1, ls="--", alpha=0.5))
        self.linha_sis, = self.ax_circ.plot([], [], "ro-", lw=2, markersize=6,
                                            label="Sistema Real")
        self.linha_sphy, = self.ax_circ.plot([], [], "go-", lw=2, markersize=5,
                                             label="SPHY (Phase-Lock)")
        self.ponto_rand, = self.ax_circ.plot([], [], "bs", markersize=7,
                                             alpha=0.8, label="Shot Aleatório")
        self.ax_circ.legend(loc="lower left", fontsize=8)

        # Painel 2 — Distribuição dos shots aleatórios (apenas plota coluna pronta)
        self.ax_hist = self.fig.add_subplot(gs[0, 1])
        self.ax_hist.set_xlim(-1.05, 1.05)
        self.ax_hist.set_ylim(0, 2.5)
        self.ax_hist.set_xlabel("Projeção z")
        self.ax_hist.set_ylabel("Densidade")
        self.ax_hist.set_title("2. Distribuição dos Shots Aleatórios (z)")
        self.ax_hist.grid(alpha=0.3)
        self.z_random_buf = []
        # Barra de referência vazia preenchida à medida que os dados chegam
        self.barras = self.ax_hist.bar(
            [], [], width=0.06, alpha=0.6, color="#4C72B0",
        )

        # Painel 3 — Coerência vs. Shot Aleatório (série temporal com janela)
        self.ax_coh = self.fig.add_subplot(gs[1, 0])
        self.ax_coh.set_ylim(-1.1, 1.1)
        self.ax_coh.set_xlabel("Tempo (s)")
        self.ax_coh.set_ylabel("Coerência / Projeção z")
        self.ax_coh.set_title("3. Estabilidade SPHY vs. Shot Aleatório")
        self.ax_coh.grid(alpha=0.3)
        self.linha_rand, = self.ax_coh.plot([], [], color="#4C72B0", lw=0.9,
                                            alpha=0.65, label="Shot Aleatório z(t)")
        self.linha_R, = self.ax_coh.plot([], [], color="#C44E52", lw=2.0,
                                         label="Coerência R(t)")
        self.linha_z, = self.ax_coh.plot([], [], color="#55A868", lw=1.3,
                                         ls="--", label="cos(ΔΦ)")
        self.ax_coh.legend(loc="lower left", fontsize=8)
        self.t_buf, self.R_buf, self.z_sphy_buf, self.z_rand_tempo_buf = (
            [], [], [], [],
        )

        # Painel 4 — Telemetria + validação SHA-256 em tempo real (sem eixos)
        self.ax_info = self.fig.add_subplot(gs[1, 1])
        self.ax_info.axis("off")
        self.texto_info = self.ax_info.text(
            0.08, 0.5, "", transform=self.ax_info.transAxes,
            va="center", ha="left", fontsize=11, family="monospace",
            linespacing=1.9,
        )

        self.fig.canvas.mpl_connect("close_event", lambda _: sys.exit(0))

    def update(self, _frame):
        """Reproduz um quadro do CSV e valida seu SHA-256 em tempo real."""
        if self.idx >= self.total:
            self.anim.event_source.stop()
            return []

        d = self.dados
        i = self.idx
        frame = d["frame"][i]
        t = d["tempo"][i]
        x_sis = d["x_sis"][i]
        y_sis = d["y_sis"][i]
        x_sphy = d["x_sphy"][i]
        y_sphy = d["y_sphy"][i]
        x_rand = d["x_rand"][i]
        y_rand = d["y_rand"][i]
        erro_graus = d["erro_graus"][i]
        z_s = d["z_sphy"][i]
        R_val = d["R"][i]
        z_rand = d["z_rand"][i]
        sha = d["sha256"][i]

        # Validação do quadro em tempo real: confere se o hash está correto
        # (nenhuma matemática de simulação é executada aqui).
        valido = frame not in self.invalidos
        self.z_random_buf.append(z_rand)

        # ---- Painel 1: círculo unitário com coordenadas prontas ----
        self.linha_sis.set_data([0, x_sis], [0, y_sis])
        self.linha_sphy.set_data([0, x_sphy], [0, y_sphy])
        self.ponto_rand.set_data([x_rand], [y_rand])

        # ---- Painel 2: histograma acumulativo (apenas plota dados brutos) ----
        if len(self.z_random_buf) > 5:
            # Recria as barras com os dados acumulados (matplotlib faz a contagem)
            for rect in self.barras:
                rect.remove()
            self.barras = self.ax_hist.hist(
                self.z_random_buf, bins=30, range=(-1, 1),
                density=True, alpha=0.6, color="#4C72B0",
            )[2]

        # ---- Painel 3: séries temporais com janela deslizante ----
        self.t_buf.append(t)
        self.R_buf.append(R_val)
        self.z_sphy_buf.append(z_s)
        self.z_rand_tempo_buf.append(z_rand)
        if len(self.t_buf) > JANELA_TEMPO:
            self.t_buf.pop(0)
            self.R_buf.pop(0)
            self.z_sphy_buf.pop(0)
            self.z_rand_tempo_buf.pop(0)

        self.ax_coh.set_xlim(self.t_buf[0],
                             max(self.t_buf[-1], self.t_buf[0] + 1.0))
        self.linha_rand.set_data(self.t_buf, self.z_rand_tempo_buf)
        self.linha_R.set_data(self.t_buf, self.R_buf)
        self.linha_z.set_data(self.t_buf, self.z_sphy_buf)

        # ---- Painel 4: telemetria + status SHA-256 em tempo real ----
        n_invalidos = len(self.invalidos)
        status = "VÁLIDO" if valido else "CORROMPIDO"
        self.texto_info.set_text(
            f"REPRODUÇÃO + VALIDAÇÃO SHA-256\n"
            f"────────────────────────────────\n"
            f"Frame:    {frame:05d} / {self.total:05d}\n"
            f"Tempo:    {t:6.2f} s\n"
            f"R(t):     {R_val * 100:6.2f} %\n"
            f"ΔΦ:       {erro_graus:+6.2f} °\n"
            f"cos(ΔΦ):  {z_s:+6.3f}\n"
            f"Shot z:   {z_rand:+6.3f}\n"
            f"SHA-256:  {sha[:18]}...\n"
            f"Quadro:   {status}\n"
            f"Inválidos: {n_invalidos}"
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

        # Relatório final de validação criptográfica
        print("\n" + "=" * 58)
        print("RELATÓRIO FINAL DE VALIDAÇÃO SHA-256")
        print("=" * 58)
        print(f"Quadros totais  : {self.total}")
        print(f"Quadros inválidos: {len(self.invalidos)}")
        if self.invalidos:
            print("Quadros corrompidos:", sorted(self.invalidos)[:20], "...")
        else:
            print("TODOS OS HASHES SHA-256 CONFEREM. Ledger íntegro.")
        print("=" * 58)


if __name__ == "__main__":
    caminho = sys.argv[1] if len(sys.argv) > 1 else ARQUIVO_CSV
    ReprodutorValidador(caminho).rodar()
