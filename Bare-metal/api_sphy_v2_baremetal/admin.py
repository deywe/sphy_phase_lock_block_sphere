#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SPHY V2 Bare-Metal API — Administrador local de tokens (escopo sphy_v2_baremetal)

Uso:
    python3 admin.py                          # menu interativo
    python3 admin.py issue --client-id NOME --ttl-hours 24
    python3 admin.py list
    python3 admin.py revoke --client-id NOME
    python3 admin.py revoke --token sphy2_...
    python3 admin.py health

A chave administrativa é lida, nesta ordem:
  1) --admin-key
  2) variável de ambiente SPHY_V2_ADMIN_KEY
  3) arquivo em --admin-key-file / SPHY_V2_ADMIN_KEY_FILE
  4) ~/.config/sphy_v2_baremetal/admin.key
O servidor guarda apenas o SHA-256 da chave em /var/lib/sphy/sphy_v2_baremetal_admin.sha256.
"""
import argparse
import getpass
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

DEFAULT_URL = "https://harpiaq.cloud-ip.cc/api/sphy_v2_baremetal"
DEFAULT_ADMIN_KEY_FILE = Path.home() / ".config" / "sphy_v2_baremetal" / "admin.key"


def load_admin_key(args, prompt=False):
    key = getattr(args, "admin_key", None)
    if key:
        return key.strip()
    env_key = os.environ.get("SPHY_V2_ADMIN_KEY", "").strip()
    if env_key:
        return env_key
    path_str = getattr(args, "admin_key_file", None) or os.environ.get("SPHY_V2_ADMIN_KEY_FILE", "")
    path = Path(path_str).expanduser() if path_str else DEFAULT_ADMIN_KEY_FILE
    try:
        value = path.read_text(encoding="utf-8").strip()
        if value:
            return value
    except OSError:
        pass
    if prompt:
        return getpass.getpass("Chave administrativa (X-Admin-Key): ").strip()
    return ""


def call_api(base_url, method, path, *, admin_key=None, token=None, payload=None, timeout=30):
    url = base_url.rstrip("/") + "/" + path.lstrip("/")
    headers = {"Accept": "application/json"}
    data = None
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    if admin_key:
        headers["X-Admin-Key"] = admin_key
    if token:
        headers["Authorization"] = "Bearer " + token
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8")
            return json.loads(raw) if raw.strip() else {"status": "ok"}
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", errors="replace")
        try:
            body = json.loads(raw)
        except json.JSONDecodeError:
            body = {"error": raw.strip() or exc.reason}
        message = body.get("message") or body.get("error") or str(exc)
        raise RuntimeError("HTTP %s: %s" % (exc.code, message)) from None
    except urllib.error.URLError as exc:
        raise RuntimeError("Falha de conexão: %s" % exc.reason) from None


def cmd_health(args):
    data = call_api(args.url, "GET", "/health", timeout=args.timeout)
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        print("Serviço : %s" % data.get("service", "?"))
        print("Status  : %s" % data.get("status", "?"))
        print("Escopo  : %s" % data.get("scope", "?"))
        print("Porta   : %s" % data.get("port", "?"))
        print("Zero-heap: %s" % data.get("zero_heap", "?"))
    return 0


def cmd_me(args):
    token = args.token or os.environ.get("SPHY_V2_TOKEN", "").strip()
    if not token:
        token = getpass.getpass("Token do usuário (Bearer): ").strip()
    data = call_api(args.url, "GET", "/v1/me", token=token, timeout=args.timeout)
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        print("client_id : %s" % data.get("client_id", "?"))
        print("escopo    : %s" % data.get("scope", "?"))
        print("expira UTC: %s" % data.get("expires_utc", "?"))
        print("autorizado: %s" % data.get("authorized", "?"))
    return 0


def cmd_issue(args):
    admin_key = load_admin_key(args, prompt=args.interactive)
    if not admin_key:
        raise RuntimeError("Chave administrativa não encontrada. Use --admin-key ou crie %s." % DEFAULT_ADMIN_KEY_FILE)
    payload = {"client_id": args.client_id, "ttl_hours": int(args.ttl_hours)}
    data = call_api(args.url, "POST", "/admin/issue", admin_key=admin_key,
                    payload=payload, timeout=args.timeout)
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        print("Token criado com sucesso (guarde o valor; ele não será exibido novamente).")
        print("  client_id  : %s" % data.get("client_id", "?"))
        print("  escopo     : %s" % data.get("scope", "?"))
        print("  ttl_hours  : %s" % data.get("ttl_hours", "?"))
        print("  expira UTC : %s" % data.get("expires_utc", "?"))
        print("  TOKEN      : %s" % data.get("token", "?"))
    return 0


def cmd_list(args):
    admin_key = load_admin_key(args, prompt=args.interactive)
    if not admin_key:
        raise RuntimeError("Chave administrativa não encontrada. Use --admin-key ou crie %s." % DEFAULT_ADMIN_KEY_FILE)
    data = call_api(args.url, "GET", "/admin/list", admin_key=admin_key, timeout=args.timeout)
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        tokens = data.get("tokens", [])
        print("Escopo: %s | tokens: %d" % (data.get("scope", "?"), len(tokens)))
        if tokens:
            print("%-24s %-20s %-20s %-8s %s" % ("CLIENT_ID", "CRIADO_UTC", "EXPIRA_UTC", "REVOGADO", "HASH_PREFIX"))
            for t in tokens:
                print("%-24s %-20s %-20s %-8s %s" % (
                    t.get("client_id", "?"),
                    t.get("created_utc", "?"),
                    t.get("expires_utc", "?"),
                    "sim" if t.get("revoked") else "nao",
                    t.get("hash_prefix", "?") + "...",
                ))
    return 0


def cmd_revoke(args):
    admin_key = load_admin_key(args, prompt=args.interactive)
    if not admin_key:
        raise RuntimeError("Chave administrativa não encontrada. Use --admin-key ou crie %s." % DEFAULT_ADMIN_KEY_FILE)
    if not args.client_id and not args.token:
        raise RuntimeError("Informe --client-id ou --token para revogar.")
    payload = {}
    if args.client_id:
        payload["client_id"] = args.client_id
    if args.token:
        payload["token"] = args.token
    data = call_api(args.url, "POST", "/admin/revoke", admin_key=admin_key,
                    payload=payload, timeout=args.timeout)
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        print("Tokens revogados: %s (escopo %s)" % (data.get("revoked", 0), data.get("scope", "?")))
    return 0


def interactive(args):
    while True:
        print()
        print("==============================================================")
        print(" SPHY V2 Bare-Metal API — Admin local (porta 9012 / HTTPS)")
        print(" Servidor: %s" % args.url)
        print("==============================================================")
        print(" 1) Criar token")
        print(" 2) Listar tokens")
        print(" 3) Revogar tokens de um client_id")
        print(" 4) Revogar um token específico")
        print(" 5) Health do servidor")
        print(" 0) Sair")
        try:
            choice = input("Opção: ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        try:
            if choice == "1":
                cid = input("client_id: ").strip()
                ttl_raw = input("ttl_hours [24]: ").strip() or "24"
                ns = argparse.Namespace(url=args.url, admin_key=args.admin_key,
                                        admin_key_file=args.admin_key_file,
                                        timeout=args.timeout, client_id=cid,
                                        ttl_hours=ttl_raw, json=False, interactive=True)
                cmd_issue(ns)
            elif choice == "2":
                ns = argparse.Namespace(url=args.url, admin_key=args.admin_key,
                                        admin_key_file=args.admin_key_file,
                                        timeout=args.timeout, json=False, interactive=True)
                cmd_list(ns)
            elif choice in ("3", "4"):
                cid = input("client_id: ").strip() if choice == "3" else None
                tok = input("token: ").strip() if choice == "4" else None
                ns = argparse.Namespace(url=args.url, admin_key=args.admin_key,
                                        admin_key_file=args.admin_key_file,
                                        timeout=args.timeout, client_id=cid,
                                        token=tok, json=False, interactive=True)
                cmd_revoke(ns)
            elif choice == "5":
                ns = argparse.Namespace(url=args.url, timeout=args.timeout, json=False)
                cmd_health(ns)
            elif choice in ("0", "q", "sair"):
                return 0
            else:
                print("Opção inválida.")
        except RuntimeError as exc:
            print("ERRO: %s" % exc)


def build_parser():
    parser = argparse.ArgumentParser(
        description="Admin local da API SPHY V2 Bare-Metal (tokens escopo sphy_v2_baremetal).",
    )
    parser.add_argument("--url", default=os.environ.get("SPHY_V2_API_URL", DEFAULT_URL),
                        help="URL base da API (default: %s)" % DEFAULT_URL)
    parser.add_argument("--admin-key", default=None, help="Chave administrativa (X-Admin-Key).")
    parser.add_argument("--admin-key-file", default=None,
                        help="Arquivo local contendo a chave administrativa.")
    parser.add_argument("--timeout", type=int, default=30, help="Timeout HTTP em segundos.")
    sub = parser.add_subparsers(dest="command")

    def add_common(p):
        p.add_argument("--url", default=argparse.SUPPRESS, help="URL base da API.")
        p.add_argument("--admin-key", default=argparse.SUPPRESS, help="Chave administrativa.")
        p.add_argument("--admin-key-file", default=argparse.SUPPRESS, help="Arquivo da chave administrativa.")
        p.add_argument("--timeout", type=int, default=argparse.SUPPRESS, help="Timeout HTTP em segundos.")

    p_issue = sub.add_parser("issue", help="Criar um novo token.")
    add_common(p_issue)
    p_issue.add_argument("--client-id", required=True, help="Identificador do cliente.")
    p_issue.add_argument("--ttl-hours", type=int, default=24, help="Validade em horas (1..8760).")
    p_issue.add_argument("--json", action="store_true", help="Saída JSON.")
    p_issue.set_defaults(func=cmd_issue, interactive=False)

    p_list = sub.add_parser("list", help="Listar tokens.")
    add_common(p_list)
    p_list.add_argument("--json", action="store_true", help="Saída JSON.")
    p_list.set_defaults(func=cmd_list, interactive=False)

    p_revoke = sub.add_parser("revoke", help="Revogar tokens por client_id ou token.")
    add_common(p_revoke)
    p_revoke.add_argument("--client-id", default=None, help="client_id a revogar.")
    p_revoke.add_argument("--token", default=None, help="Token específico a revogar.")
    p_revoke.add_argument("--json", action="store_true", help="Saída JSON.")
    p_revoke.set_defaults(func=cmd_revoke, interactive=False)

    p_health = sub.add_parser("health", help="Consultar saúde do servidor.")
    add_common(p_health)
    p_health.add_argument("--json", action="store_true", help="Saída JSON.")
    p_health.set_defaults(func=cmd_health)

    p_me = sub.add_parser("me", help="Validar um token de usuário em /v1/me.")
    add_common(p_me)
    p_me.add_argument("--token", default=None, help="Token do usuário.")
    p_me.add_argument("--json", action="store_true", help="Saída JSON.")
    p_me.set_defaults(func=cmd_me)

    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if not getattr(args, "command", None):
        if not load_admin_key(args, prompt=False):
            print("Aviso: chave administrativa não encontrada em %s." % DEFAULT_ADMIN_KEY_FILE)
            print("       Use --admin-key ou crie o arquivo com a chave recebida.")
        try:
            return interactive(args)
        except RuntimeError as exc:
            print("ERRO: %s" % exc, file=sys.stderr)
            return 1
    try:
        return args.func(args)
    except RuntimeError as exc:
        print("ERRO: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
