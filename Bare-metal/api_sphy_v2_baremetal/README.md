# SPHY V2 Bare-Metal API (C99 · porta 9012)

**Harpia Quantum Deep Tech — Black Swan Research**  
Autor: **Deywe Okabe**

API cliente-servidor fechada para execução remota do motor **SPHY V2 Bare-Metal C99** (zero-heap, RDTSC/RDTSCP, SHA-256 FIPS 180-4 próprio). O núcleo matemático e os ganhos internos permanecem integralmente no servidor; o avaliador externo apenas configura parâmetros, recebe o CSV certificado e valida a cadeia criptográfica localmente com um auditor zero-math.

> **Aviso de Propriedade Intelectual.** O código-fonte C99 bare-metal, a arquitetura de sincronização em tempo real, os ganhos internos, o pipeline de telemetria criptográfica e o núcleo matemático do motor SPHY V2 são propriedade intelectual exclusiva da Harpia Quantum. Esta API é uma interface genérica de verificação e auditoria; nenhum parâmetro proprietário de calibração ou topologia de produção é exposto.

---

## Arquivos

| Arquivo | Função |
|---|---|
| `sphy_v2_baremetal_server.c` | Servidor HTTP mínimo em C99/POSIX, autenticação Bearer com SHA-256 em tempo constante, motor SPHY V2 zero-heap e emissão do CSV certificado. |
| `sphy_v2_baremetal_panel.html` | Painel web local em arquivo único (HTML/CSS/JS sem frameworks) para configurar parâmetros, informar token/auditor e baixar o CSV. |
| `audit_sphy_v2_baremetal.py` | Auditor Python zero-math: valida cadeia SHA-256 (`.8f`), `auditor_name`, `utc_timestamp`, monotonicidade de `atomic_ts_ns`, `zero_heap`/`heap_delta_bytes` e imprime o relatório completo. Usa apenas biblioteca padrão. |
| `admin.py` | Administrador local de tokens (criar/listar/revogar) via HTTPS usando `X-Admin-Key`, sem necessidade de SSH ao servidor. |
| `sphy_v2_baremetal.service` | Unit systemd de produção. |
| `manage_sphy_v2_baremetal` | Gerenciador de serviço e tokens (start/stop/restart/status/logs, emitir/listar/revogar tokens). |
| `README.md` | Esta documentação. |

Não há dependências externas de compilação além de `-lm`. O servidor não usa OpenSSL, SQLite, JSON externo, pthreads ou alocação dinâmica no núcleo.

---

## Compilação e execução

```bash
gcc -std=c99 -O2 -Wall -Wextra sphy_v2_baremetal_server.c -lm \
    -o sphy_v2_baremetal_server

./sphy_v2_baremetal_server \
    --host 0.0.0.0 --port 9012 \
    --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv \
    --panel sphy_v2_baremetal_panel.html
```

Variáveis de ambiente equivalentes: `SPHY_V2_BAREMETAL_HOST`, `SPHY_V2_BAREMETAL_PORT`, `SPHY_V2_BAREMETAL_TOKEN_FILE`, `SPHY_V2_BAREMETAL_PANEL`.

### Produção (systemd)

```bash
sudo cp sphy_v2_baremetal.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now sphy_v2_baremetal.service
sudo systemctl status sphy_v2_baremetal.service
```

Instalação de referência: `/home/ubuntu/api/api_sphy_v2_baremetal`, token registry em `/var/lib/sphy/sphy_v2_baremetal_tokens.tsv` (modo `600`, somente hashes SHA-256), proxy HTTPS nginx em `/api/sphy_v2_baremetal/`.

---

## Tokens (escopo dedicado `sphy_v2_baremetal`)

O servidor valida `Authorization: Bearer <TOKEN>` calculando o SHA-256 do token recebido e comparando em tempo constante contra todos os hashes do escopo `sphy_v2_baremetal`. Tokens de outros escopos/outros gerenciadores são ignorados, permitindo convivência sem conflito (o `/var/lib/sphy/tokens.db` de outro serviço não é tocado).

Registro em texto (uma linha por token, somente hash):

```text
# scope|client_id|token_sha256|created_epoch|expires_epoch|revoked
sphy_v2_baremetal|cliente|64_hex_sha256|created|expires|0
```

O servidor recarrega o arquivo automaticamente quando detecta alteração de `mtime`/tamanho/inode. Tokens expirados ou revogados retornam **HTTP 401**.

```bash
# Emitir (o token em claro aparece uma única vez)
./sphy_v2_baremetal_server --issue-token --client-id avaliador \
    --ttl-hours 24 --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv

./sphy_v2_baremetal_server --list-tokens \
    --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv

./sphy_v2_baremetal_server --revoke-client --client-id avaliador \
    --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv

./sphy_v2_baremetal_server --revoke-token --token "sphy2_..." \
    --token-file /var/lib/sphy/sphy_v2_baremetal_tokens.tsv
```

Pelo gerenciador: `./manage_sphy_v2_baremetal issue-token avaliador 24`.

### Administração remota pelo `admin.py` (PC local)

O servidor aceita rotas administrativas protegidas pelo cabeçalho `X-Admin-Key`, comparado em tempo constante contra o SHA-256 armazenado em `/var/lib/sphy/sphy_v2_baremetal_admin.sha256` (modo `600`). A chave em claro fica apenas no PC local (`~/.config/sphy_v2_baremetal/admin.key`, modo `600`).

```bash
python3 admin.py                         # menu interativo
python3 admin.py issue --client-id avaliador --ttl-hours 24
python3 admin.py list
python3 admin.py revoke --client-id avaliador
python3 admin.py revoke --token sphy2_...
python3 admin.py health
```

A URL padrão é `https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal`; pode ser alterada com `--url` ou `SPHY_V2_API_URL`. A chave administrativa pode ser passada por `--admin-key`, `SPHY_V2_ADMIN_KEY` ou arquivo (`--admin-key-file` / `SPHY_V2_ADMIN_KEY_FILE`).

Para provisionar no servidor (somente o hash é gravado):

```bash
# no PC local: gere a chave e guarde em ~/.config/sphy_v2_baremetal/admin.key (chmod 600)
python3 -c 'import secrets; print("sphyadm_" + secrets.token_hex(32))'

# no servidor: grave apenas o SHA-256 da chave
printf '%s' 'CHAVE_ADMIN' | sha256sum | cut -d' ' -f1 \
  | sudo tee /var/lib/sphy/sphy_v2_baremetal_admin.sha256 >/dev/null
sudo chmod 600 /var/lib/sphy/sphy_v2_baremetal_admin.sha256
```

---

## Endpoints

| Método | Rota | Token | Descrição |
|---|---|---|---|
| `GET` | `/` ou `/panel.html` | não | Painel HTML/JS local. |
| `GET` | `/health` | não | Saúde do serviço, escopo e limites. |
| `GET` | `/v1/me` | sim | Identidade do token (`client_id`, escopo, expiração). |
| `POST` | `/generate` | sim | Gera dataset via corpo JSON e retorna CSV. |
| `GET` | `/generate?...` | sim | Gera dataset via query string e retorna CSV. |
| `POST` | `/admin/issue` | `X-Admin-Key` | Cria token (`client_id`, `ttl_hours`) e retorna o token uma única vez. |
| `GET` | `/admin/list` | `X-Admin-Key` | Lista tokens (sem expor hashes completos). |
| `POST` | `/admin/revoke` | `X-Admin-Key` | Revoga por `client_id` ou `token`. |
| `OPTIONS` | `*` | não | Preflight CORS para uso do painel local. |

Aliases de geração: `/v1/generate`, `/simulate`, `/v1/simulate`, `/api/generate`.

### Parâmetros aceitos

| Parâmetro | Default | Limite rígido |
|---|---|---|
| `seed` | `11400714819323198485` | inteiro decimal uint64, `1 .. 18446744073709551615` |
| `duracao_s` | `60.0` | `0.02 .. 120.0` (máx. 6000 frames) |
| `ruido_std` | `0.35` | `0.0 .. 5.0` rad |
| `prob_bitflip` | `1.0` | `0.0 .. 1.0` |
| `auditor_name` | obrigatório | até 80 caracteres; whitelist `[A-Za-z0-9 ._-]`; vírgulas, CR/LF e demais especiais são removidos |

Exemplo JSON:

```bash
curl -sS -D headers.txt \
  -H "Authorization: Bearer $SPHY_V2_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"seed":"11400714819323198485","duracao_s":60,"ruido_std":0.35,"prob_bitflip":1.0,"auditor_name":"avaliador_externo"}' \
  "https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/generate" \
  -o dataset_sphy_v2.csv
```

Exemplo query (valores URL-encoded):

```bash
curl -sS -H "Authorization: Bearer $SPHY_V2_TOKEN" \
  "https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/generate?seed=42&duracao_s=1.0&ruido_std=0.35&prob_bitflip=1.0&auditor_name=avaliador_externo" \
  -o dataset_sphy_v2.csv
```

---

## Saída CSV e certificado de execução

Cabeçalho do CSV (30 colunas):

```text
frame,tempo_s,atomic_ts_ns,utc_timestamp,auditor_name,rdtsc_ticks,zero_heap,static_mem_bytes,heap_delta_bytes,phi_sistema_limpo,phi_sistema_atacado,phi_agente,bit_flip,ruido_termico,erro_rad,erro_graus,erro_bruto_graus,u_controle,z_sphy_cos_dphi,coerencia_R,phi_rand,z_rand,x_sis,y_sis,x_sphy,y_sphy,x_rand,y_rand,sha256
```

- Todos os campos de ponto flutuante são serializados em `.8f`.
- `atomic_ts_ns` usa `CLOCK_MONOTONIC_RAW` por frame (monotonicidade e duração real em ns).
- `utc_timestamp` é ISO-8601 UTC por frame (`YYYY-MM-DDTHH:MM:SS.mmmZ`).
- `auditor_name` é gravado em cada linha.
- `zero_heap = 1` e `heap_delta_bytes = 0` (medição via `sbrk(0)` no núcleo).
- `rdtsc_ticks` usa `lfence + rdtsc` na entrada e `rdtscp + lfence` na saída, com fixação de CPU via `sched_setaffinity`.

### Payload do ledger SHA-256

O hash de cada frame cobre **todas as colunas do CSV em ordem, exceto `sha256`, mais o hash do frame anterior**, unidos por `|`:

```text
frame|tempo_s|atomic_ts_ns|utc_timestamp|auditor_name|rdtsc_ticks|zero_heap|static_mem_bytes|heap_delta_bytes|phi_sistema_limpo|phi_sistema_atacado|phi_agente|bit_flip|ruido_termico|erro_rad|erro_graus|erro_bruto_graus|u_controle|z_sphy_cos_dphi|coerencia_R|phi_rand|z_rand|x_sis|y_sis|x_sphy|y_sphy|x_rand|y_rand|prev_hash
```

`prev_hash` inicial (`H_0`) = `"0" * 64`. Qualquer alteração retroativa em auditor, timestamp, coordenadas, telemetria, hash ou ordem de frames invalida a cadeia.

### Cabeçalhos HTTP de resumo

`Content-Type: text/csv; charset=utf-8`, `Content-Disposition: attachment; filename="..."` e:

- `X-SPHY-Execution-Time-S` — tempo real da execução no servidor (s).
- `X-SPHY-Avg-RDTSC-Ticks` — média de ticks RDTSC por frame.
- `X-SPHY-Heap-Delta-Bytes` — delta de heap via `sbrk(0)`.
- `X-SPHY-Final-SHA256` — hash final do ledger.
- `X-SPHY-Frames`, `X-SPHY-Simulated-Duration-S`, `X-SPHY-Auditor`, `X-SPHY-UTC-Timestamp`, `X-SPHY-Zero-Heap`, `X-SPHY-Token-Scope`, `X-SPHY-Token-Client`, `X-SPHY-Coherence-R-Avg`, `X-SPHY-TSC-Min`, `X-SPHY-TSC-Max`.

Todos os cabeçalhos `X-SPHY-*` e `Content-Disposition` estão expostos via CORS para o painel local.

---

## Painel local

`sphy_v2_baremetal_panel.html` é um único arquivo: pode ser aberto diretamente do disco ou acessado em `https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal/`.

- Quando aberto pelo domínio público, detecta automaticamente a base `/api/sphy_v2_baremetal`.
- Quando aberto localmente (`file://`), usa por padrão a rota pública HTTPS; o campo **URL do servidor** pode ser alterado para `http://127.0.0.1:9012` (por exemplo, com túnel SSH `ssh -L 9012:127.0.0.1:9012 ubuntu@137.131.3.24`).
- Campos: URL, token Bearer, nome do auditor, seed, duração, ruído térmico e probabilidade de bit-flip.
- Botões: **Testar conexão / token** (`/health` + `/v1/me`) e **Gerar e baixar CSV auditável** (`POST /generate`), exibindo os resumos do certificado.

O servidor escuta em `0.0.0.0:9012`; no ambiente de produção o firewall externo pode liberar apenas 80/443, por isso a rota pública HTTPS via nginx é o caminho recomendado (o proxy encaminha para `127.0.0.1:9012`).

---

## Auditoria local (zero-math)

Requer apenas Python 3 com biblioteca padrão (`csv`, `hashlib`, `math`, `os`, `re`, `sys`, `datetime`).

```bash
python3 audit_sphy_v2_baremetal.py dataset_sphy_v2.csv
```

O auditor verifica e reporta:

- cadeia SHA-256 com payload idêntico ao C99 (todos os campos e `.8f`);
- `auditor_name` presente, válido e consistente em todos os frames;
- `utc_timestamp` ISO-8601 UTC válido;
- monotonicidade de `atomic_ts_ns`;
- `zero_heap == 1`, `static_mem_bytes` constante e `heap_delta_bytes == 0`;
- sequência de frames, bit-flips, coerência média, RDTSC e hash final.

Código de saída `0` = `AUDIT PASSED`; código diferente de zero = `AUDIT FAILED` com alertas dos primeiros frames/linhas afetados.

---

## Gerenciamento no servidor

```bash
./manage_sphy_v2_baremetal              # menu interativo
./manage_sphy_v2_baremetal status
./manage_sphy_v2_baremetal restart
./manage_sphy_v2_baremetal logs
./manage_sphy_v2_baremetal issue-token avaliador 24
./manage_sphy_v2_baremetal list-tokens
./manage_sphy_v2_baremetal revoke-client avaliador
```

---

**Deywe Okabe**  
Harpia Quantum Deep Tech — Black Swan Research  
Propriedade Intelectual Exclusiva — Todos os Direitos Reservados
