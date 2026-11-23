#!/usr/bin/env python3
"""
NetLab Parallel Agent Orchestrator (9-Profile Swarm Manager)
Loyihadagi barcha 9 ta AGY profilini parallel ravishda tmux orqali boshqaradi,
vazifalarni ixtisoslashuvlar bo'yicha taqsimlaydi va monitoring qiladi.

Foydalanish:
  agyo up                 # 9 ta agentli tmux sessiyasini ishga tushirish (3x3 grid)
  agyo status             # Agentlarning real vaqtdagi holati va kvotalari
  agyo send <agent> "..." # Belgilangan agentga vazifa jo'natish
  agyo broadcast "..."    # Barcha 9 ta agentga bir vaqtda xabar yuborish
  agyo plan "..."         # Vazifani avtomatik tahlil qilib, rollar bo'yicha taqsimlash
  agyo focus <agent>      # Kerakli agent paneliga o'tish va kattalashtirish
  agyo restart [agent]    # Agentni yoki butun jamoani qayta yuklash
  agyo attach             # Tmux sessiyasiga ulanish
  agyo stop               # Sessiyani to'xtatish
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from typing import Any, Dict, List, Optional, Tuple

SESSION_NAME = "ai-agents"
WORKSPACE = "/home/user/mininet_test"
REAL_HOME = os.environ.get("AGY_REAL_HOME", "/home/user")
STATUS_CORE = os.path.join(REAL_HOME, ".local", "bin", "agy-status-core.py")
BOARD_FILE = os.path.join(WORKSPACE, ".agy", "board.jsonl")

# ANSI Ranglar
RST = "\033[0m"
BLD = "\033[1m"
DIM = "\033[2m"
RED = "\033[31m"
GRN = "\033[32m"
YEL = "\033[33m"
BLU = "\033[34m"
MAG = "\033[35m"
CYN = "\033[36m"
WHT = "\033[97m"

# 9 ta Ixtisoslashgan Agent Profillari
AGENTS_CONFIG: Dict[int, Dict[str, Any]] = {
    1: {
        "profile": "agy1",
        "role": "lead",
        "icon": "👑",
        "name": "Bosh Arxitektor (Lead)",
        "email": "bahromreyimberganov0311@gmail.com",
        "desc": "Tizim arxitekturasi, loyihani rejalashtirish va umumiy boshqaruv",
        "tag": "LEAD",
        "color": CYN,
    },
    2: {
        "profile": "agy2",
        "role": "backend",
        "icon": "⚙️",
        "name": "Backend Dasturchi (Core)",
        "email": "reyimberganovb2@gmail.com",
        "desc": "lab/server.py, Mininet driver, OVS kommutatorlar va Linux tarmoq yadrosi",
        "tag": "BACKEND",
        "color": GRN,
    },
    3: {
        "profile": "agy3",
        "role": "frontend",
        "icon": "🎨",
        "name": "Frontend Dasturchi (UI/UX)",
        "email": "b20060311@gmail.com",
        "desc": "lab/ui/src, React komponentlar, Topbar, Canvas, SVG ikonkalari",
        "tag": "FRONTEND",
        "color": MAG,
    },
    4: {
        "profile": "agy4",
        "role": "protocols",
        "icon": "🌐",
        "name": "Tarmoq Protokollari (Routing)",
        "email": "bahromreyimberganov14@gmail.com",
        "desc": "BGP, OSPF, RIP, RSTP, FRR daemons, VRRP, SDN OpenFlow/Ryu",
        "tag": "PROTOCOLS",
        "color": BLU,
    },
    5: {
        "profile": "agy5",
        "role": "security",
        "icon": "🛡️",
        "name": "Xavfsizlik & Chaos Monkey",
        "email": "b998935580311@gmail.com",
        "desc": "DDoS simulator, IDS alertlar, Firewall qoidalari, Chaos Monkey auditi",
        "tag": "SECURITY",
        "color": RED,
    },
    6: {
        "profile": "agy6",
        "role": "qa",
        "icon": "🧪",
        "name": "QA & Test Muhandisi",
        "email": "reyimberganovbahrom9@gmail.com",
        "desc": "Python unittest, Node/Vite testlar, regresiya va sifat nazorati",
        "tag": "QA-TEST",
        "color": YEL,
    },
    7: {
        "profile": "agy7",
        "role": "cisco",
        "icon": "💻",
        "name": "Cisco CLI & Konverterlar",
        "email": "b86324742@gmail.com",
        "desc": "Cisco IOS CLI emulator, Packet Tracer (.pkt), CML/GNS3, VLSM IPAM",
        "tag": "CISCO-CLI",
        "color": CYN,
    },
    8: {
        "profile": "agy8",
        "role": "geo",
        "icon": "🌍",
        "name": "Global Internet & Geo",
        "email": "urdup882@gmail.com",
        "desc": "Suvosti optik kabellari, BGP Anycast, 13 Root DNS, shahar topologiyalari",
        "tag": "GEO-NET",
        "color": GRN,
    },
    9: {
        "profile": "agy9",
        "role": "telemetry",
        "icon": "📊",
        "name": "Telemetriya & Unumdorlik",
        "email": "nursecall000001@gmail.com",
        "desc": "L4 TCP Info, BBR vs Cubic, VoIP G.107 MOS bahosi, PCAP eksport",
        "tag": "TELEMETRY",
        "color": MAG,
    },
}

# Aliaslar xaritasi
ROLE_ALIASES: Dict[str, int] = {
    "1": 1, "agy1": 1, "lead": 1, "arch": 1, "architect": 1, "arxitektor": 1, "bosh": 1,
    "2": 2, "agy2": 2, "backend": 2, "be": 2, "core": 2, "server": 2, "mininet": 2,
    "3": 3, "agy3": 3, "frontend": 3, "fe": 3, "ui": 3, "react": 3, "view": 3,
    "4": 4, "agy4": 4, "protocols": 4, "proto": 4, "routing": 4, "bgp": 4, "ospf": 4, "frr": 4,
    "5": 5, "agy5": 5, "security": 5, "sec": 5, "chaos": 5, "audit": 5, "firewall": 5,
    "6": 6, "agy6": 6, "qa": 6, "test": 6, "tester": 6, "verif": 6, "tests": 6,
    "7": 7, "agy7": 7, "cisco": 7, "cli": 7, "ios": 7, "pkt": 7, "vlsm": 7, "converter": 7,
    "8": 8, "agy8": 8, "geo": 8, "internet": 8, "subsea": 8, "anycast": 8, "dns": 8,
    "9": 9, "agy9": 9, "telemetry": 9, "telem": 9, "l4": 9, "perf": 9, "mos": 9, "pcap": 9,
}


def run_cmd(cmd: List[str], check: bool = False) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=check)


def session_exists() -> bool:
    res = run_cmd(["tmux", "has-session", "-t", SESSION_NAME])
    return res.returncode == 0


def resolve_agent(target: str) -> Optional[int]:
    target_clean = target.strip().lower()
    return ROLE_ALIASES.get(target_clean)


def get_profile_quotas() -> Dict[str, Dict[str, Any]]:
    """`agy-status-core.py --json` orqali profillar kvota holatini oladi."""
    quotas: Dict[str, Dict[str, Any]] = {}
    if os.path.exists(STATUS_CORE):
        try:
            res = run_cmd([sys.executable, STATUS_CORE, "--json"])
            if res.returncode == 0:
                data = json.loads(res.stdout)
                for item in data.get("profiles", []):
                    quotas[item["prof"]] = item
        except Exception:
            pass
    return quotas


def get_pane_info() -> Dict[int, Dict[str, Any]]:
    """Tmux panellari holati va oxirgi chiqishlarini o'qiydi."""
    panes: Dict[int, Dict[str, Any]] = {}
    if not session_exists():
        return panes

    res = run_cmd(["tmux", "list-panes", "-t", f"{SESSION_NAME}:1", "-F", "#{pane_index}|#{pane_id}|#{pane_title}|#{pane_pid}"])
    if res.returncode != 0:
        return panes

    for line in res.stdout.strip().split("\n"):
        if not line or "|" not in line:
            continue
        parts = line.split("|")
        try:
            idx = int(parts[0])
            pane_id = parts[1]
            title = parts[2]
            pid = parts[3]

            # Oxirgi 2 qator matnni olish
            cap = run_cmd(["tmux", "capture-pane", "-t", pane_id, "-p"])
            last_lines = [l.strip() for l in cap.stdout.split("\n") if l.strip()]
            last_msg = last_lines[-1] if last_lines else ""
            second_last = last_lines[-2] if len(last_lines) >= 2 else ""

            # Holatni aniqlash
            is_busy = False
            if any("Thinking" in l or "Generating" in l or "Running" in l for l in (last_msg, second_last)):
                state = "O'ylamoqda..."
                is_busy = True
            elif last_msg.startswith(">") or second_last.startswith(">"):
                state = "Tayyor (Kutmoqda)"
            else:
                state = "Faol"

            panes[idx] = {
                "pane_id": pane_id,
                "title": title,
                "pid": pid,
                "state": state,
                "is_busy": is_busy,
                "last_msg": last_msg,
            }
        except Exception:
            pass

    return panes


def cmd_up(force_restart: bool = False):
    """9 ta agent bilan tmux sessiyasini yaratadi (3x3 grid)."""
    print(f"\n{BLD}{CYN}🚀 NetLab AI-Team (9 ta Profil) ishga tushirilmoqda...{RST}")

    if session_exists():
        if force_restart:
            print(f"{YEL}Mavjud '{SESSION_NAME}' sessiyasi to'xtatilmoqda...{RST}")
            run_cmd(["tmux", "kill-session", "-t", SESSION_NAME])
            time.sleep(1)
        else:
            print(f"{GRN}✅ '{SESSION_NAME}' sessiyasi allaqachon mavjud.{RST}")
            print(f"Panelga ulanish: {BLD}agyo attach{RST} yoki qayta boshlash: {BLD}agyo restart{RST}\n")
            cmd_status()
            return

    # Katta o'lchamda sessiya yaratish (panellar siqilmasligi uchun: 240x60)
    res = run_cmd([
        "tmux", "new-session", "-d", "-s", SESSION_NAME,
        "-n", "GRID-9", "-x", "240", "-y", "60",
        "-c", WORKSPACE
    ])
    if res.returncode != 0:
        print(f"{RED}Xatolik: tmux sessiyasi yaratilmadi: {res.stderr}{RST}")
        return

    # 1. 9 ta panel hosil qilish (3x3 grid)
    print(f"{DIM}Panellar ajratilmoqda va 3x3 panjara shakllantirilmoqda...{RST}")
    for i in range(2, 10):
        run_cmd(["tmux", "split-window", "-d", "-t", f"{SESSION_NAME}:1", "-c", WORKSPACE])
        run_cmd(["tmux", "select-layout", "-t", f"{SESSION_NAME}:1", "tiled"])

    run_cmd(["tmux", "select-layout", "-t", f"{SESSION_NAME}:1", "tiled"])

    # 2. Har bir panelda o'z profilini ishga tushirish
    res_panes = run_cmd(["tmux", "list-panes", "-t", f"{SESSION_NAME}:1", "-F", "#{pane_id}"])
    pane_ids = [pid for pid in res_panes.stdout.strip().split("\n") if pid]

    for idx, cfg in AGENTS_CONFIG.items():
        if idx - 1 < len(pane_ids):
            pid = pane_ids[idx - 1]
            title = f"[{idx}] {cfg['icon']} {cfg['tag']} ({cfg['profile']})"
            run_cmd(["tmux", "select-pane", "-t", pid, "-T", title])

            # Profil buyrug'i: agy1, agy2, ..., agy9 --dangerously-skip-permissions
            agy_cmd = f"cd {WORKSPACE} && {cfg['profile']} --dangerously-skip-permissions"
            run_cmd(["tmux", "send-keys", "-t", pid, agy_cmd, "C-m"])
            print(f"  {cfg['color']}[{idx}] {cfg['icon']} {cfg['tag']:<10}{RST} -> Profil {BLD}{cfg['profile']}{RST} ({cfg['email']}) ishga tushirildi.")
            time.sleep(0.3)

    # 2.5. Yangi profillar uchun Workspace trust dialoglarini avtomatik tasdiqlash
    time.sleep(1.5)
    for idx, cfg in AGENTS_CONFIG.items():
        if idx - 1 < len(pane_ids):
            pid = pane_ids[idx - 1]
            cap = run_cmd(["tmux", "capture-pane", "-t", pid, "-p"])
            if "Do you trust" in cap.stdout or "Yes, I trust" in cap.stdout:
                run_cmd(["tmux", "send-keys", "-t", pid, "C-m"])

    # 3. 2-Oyna: Live Quota Dashboard
    print(f"{DIM}2-oyna: Real-vaqt kvota monitoringi qo'shilmoqda...{RST}")
    run_cmd(["tmux", "new-window", "-d", "-t", SESSION_NAME, "-n", "KVOTA-MONITOR", "-c", WORKSPACE, "agyd -w 3"])

    # 1-oynani faol qilish
    run_cmd(["tmux", "select-window", "-t", f"{SESSION_NAME}:1"])
    run_cmd(["tmux", "select-pane", "-t", f"{SESSION_NAME}:1.1"])

    print(f"\n{BLD}{GRN}🎉 9 ta agent parallel ishga tushdi va panellarga biriktirildi!{RST}")
    print(f"Ko'rish uchun: {BLD}agyo attach{RST}  (yoki 'tmux attach -t {SESSION_NAME}')")
    print(f"Tezkor tugmalar: {BLD}Alt+1..9{RST} (agentga o'tish), {BLD}Alt+z{RST} (kattalashtirish/kichraytirish).\n")


def cmd_status():
    """Agentlar holati va kvotalari jadvalini ko'rsatadi."""
    quotas = get_profile_quotas()
    panes = get_pane_info()
    has_session = session_exists()

    print(f"\n{BLD}{CYN}╔══════════════════════════════════════════════════════════════════════════════════════════════════╗{RST}")
    print(f"{BLD}{CYN}║  🚀 NETLAB 9-AGENT PARALEL ORKESTRATOR HOLATI                                                   ║{RST}")
    print(f"{BLD}{CYN}╚══════════════════════════════════════════════════════════════════════════════════════════════════╝{RST}")

    hdr = f"  {BLD}{'#':<3} {'PROFIL':<7} {'ROL / SOHA':<26} {'GOOGLE AKKAUNT':<28} {'KVOTA':<10} {'PANE HOLATI':<16}{RST}"
    print(hdr)
    print("  " + "─" * 94)

    for idx, cfg in AGENTS_CONFIG.items():
        prof = cfg["profile"]
        q = quotas.get(prof, {})
        gemini_ok = q.get("gemini_ok", True)
        quota_str = f"{GRN}✅ OK{RST}" if gemini_ok else f"{RED}⚠️ LIMIT{RST}"

        pane = panes.get(idx, {})
        if not has_session:
            pane_str = f"{DIM}O'chiq{RST}"
        elif pane.get("is_busy"):
            pane_str = f"{YEL}⚡ O'ylamoqda{RST}"
        elif pane:
            pane_str = f"{GRN}🟢 Tayyor{RST}"
        else:
            pane_str = f"{RED}🔴 Xato{RST}"

        email_short = cfg["email"]
        if len(email_short) > 27:
            email_short = email_short[:25] + ".."

        role_display = f"{cfg['icon']} {cfg['tag']}"
        print(f"  {BLD}[{idx}]{RST} {cfg['color']}{prof:<7}{RST} {role_display:<26} {email_short:<28} {quota_str:<19} {pane_str}")

    print("  " + "─" * 94)
    if has_session:
        print(f"  {GRN}● Tmux sessiyasi aktiv: '{SESSION_NAME}' (GRID-9 va KVOTA-MONITOR){RST}")
        print(f"  → Ulanish: {BLD}agyo attach{RST} | Vazifa berish: {BLD}agyo send <rol> \"vazifa\"{RST} | Rejalash: {BLD}agyo plan \"...\"{RST}\n")
    else:
        print(f"  {YEL}○ Tmux sessiyasi to'xtatilgan.{RST} Ishga tushirish uchun: {BLD}agyo up{RST}\n")


def log_board_message(sender: str, target: str, message: str):
    """Xabarni markaziy board.jsonl fayliga yozadi."""
    try:
        os.makedirs(os.path.dirname(BOARD_FILE), exist_ok=True)
        record = {
            "ts": time.time(),
            "time_str": time.strftime("%H:%M:%S"),
            "sender": sender,
            "target": target,
            "message": message,
        }
        with open(BOARD_FILE, "a", encoding="utf-8") as f:
            f.write(json.dumps(record, ensure_ascii=False) + "\n")
    except Exception:
        pass


def cmd_board(limit: int = 25):
    """Agentlararo aloqa taxtasi (Message Board) dagi oxirgi xabarlarni ko'rsatadi."""
    if not os.path.exists(BOARD_FILE):
        print(f"\n{DIM}Hozircha agentlararo xabarlar yo'q.{RST}")
        print(f"Xabar yuborish uchun: {BLD}agyo send <agent> \"xabar\"{RST}\n")
        return

    messages = []
    try:
        with open(BOARD_FILE, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    messages.append(json.loads(line))
    except Exception as e:
        print(f"{RED}Xatolik: {e}{RST}")
        return

    if not messages:
        print(f"\n{DIM}Xabarlar taxtasi bo'sh.{RST}\n")
        return

    recent = messages[-limit:]
    print(f"\n{BLD}{CYN}╔══════════════════════════════════════════════════════════════════════════════════════════════════╗{RST}")
    print(f"{BLD}{CYN}║  📋 NETLAB AGENTLARARO ALOQA TAXTASI (Inter-Agent Message Board)                                ║{RST}")
    print(f"{BLD}{CYN}╚══════════════════════════════════════════════════════════════════════════════════════════════════╝{RST}")
    for m in recent:
        t_str = m.get("time_str", "")
        snd = m.get("sender", "User")
        tgt = m.get("target", "All")
        msg = m.get("message", "")
        print(f"  {DIM}[{t_str}]{RST} {BLD}{GRN}{snd}{RST} ➔ {BLD}{CYN}{tgt}{RST}: {msg}")
    print("  " + "─" * 94 + "\n")


def cmd_send(agent_target: str, prompt: str):
    """Muayyan bitta agentga vazifa matnini yuboradi."""
    idx = resolve_agent(agent_target)
    if not idx or idx not in AGENTS_CONFIG:
        print(f"{RED}Xato: Noma'lum agent '{agent_target}'.{RST}")
        print(f"Mumkin bo'lgan agentlar: 1..9 yoki {', '.join(sorted(set(ROLE_ALIASES.keys())))}")
        return

    if not session_exists():
        print(f"{RED}Xato: Tmux sessiyasi ishlamayapti. Avval 'agyo up' qiling.{RST}")
        return

    cfg = AGENTS_CONFIG[idx]
    pane_target = f"{SESSION_NAME}:1.{idx}"

    sender = os.environ.get("AGY_PROFILE", "User/Orchestrator")
    target_tag = f"[{idx}] {cfg['tag']}"
    log_board_message(sender, target_tag, prompt)

    # Promptni panelga kiritish va Enter bosish
    run_cmd(["tmux", "send-keys", "-t", pane_target, prompt, "C-m"])
    print(f"\n{GRN}✅ Vazifa [{idx}] {cfg['icon']} {cfg['name']} ({cfg['profile']}) ga jo'natildi:{RST}")
    print(f"   {DIM}\"{prompt}\"{RST}\n")


def cmd_broadcast(prompt: str):
    """Barcha 9 ta agentga bir vaqtda prompt yuboradi."""
    if not session_exists():
        print(f"{RED}Xato: Tmux sessiyasi ishlamayapti. Avval 'agyo up' qiling.{RST}")
        return

    sender = os.environ.get("AGY_PROFILE", "User/Orchestrator")
    log_board_message(sender, "ALL_9_AGENTS", prompt)

    print(f"\n{CYN}📢 Barcha 9 ta agentga xabar yuborilmoqda:{RST} {DIM}\"{prompt}\"{RST}")
    for idx in range(1, 10):
        pane_target = f"{SESSION_NAME}:1.{idx}"
        run_cmd(["tmux", "send-keys", "-t", pane_target, prompt, "C-m"])
        cfg = AGENTS_CONFIG[idx]
        print(f"  {GRN}✓{RST} [{idx}] {cfg['tag']} ({cfg['profile']}) ga yetkazildi.")
    print(f"\n{BLD}{GRN}Barcha agentlarga jo'natildi!{RST}\n")


def cmd_plan(task_description: str):
    """Vazifani o'rganib chiqib, tegishli ixtisoslashgan agentlarga bo'lib beradi."""
    if not session_exists():
        print(f"{RED}Xato: Tmux sessiyasi ishlamayapti. Avval 'agyo up' qiling.{RST}")
        return

    print(f"\n{BLD}{CYN}🧠 Vazifa tahlili va orkestratsiya rejasi:{RST}")
    print(f"  {BLD}Mavzu:{RST} {task_description}\n")

    desc_lower = task_description.lower()
    assignments: List[Tuple[int, str]] = []

    # 1. Arxitektor har doim xabardor qilinadi
    assignments.append((
        1,
        f"Loyihada yangi vazifa boshlandi: '{task_description}'. Umumiy arxitektura va kod o'zgarishlarini kuzatib bor."
    ))

    # 2. Frontend sohasi
    if any(k in desc_lower for k in ("ui", "frontend", "komponent", "canvas", "oyna", "tugma", "dizayn", "svg", "css", "telefon", "pc")):
        assignments.append((
            3,
            f"Frontend vazifasi: '{task_description}'. lab/ui/src/ fayllarini ko'rib chiq, UI/UX ni mos ravishda yangila va 'npm test' toza o'tishini ta'minla."
        ))

    # 3. Backend sohasi
    if any(k in desc_lower for k in ("backend", "api", "server", "driver", "mininet", "ovs", "endpoint", "database", "qurilma")):
        assignments.append((
            2,
            f"Backend vazifasi: '{task_description}'. lab/server.py va lab/drivers/mininet_driver.py ni tekshir, API endpoint yoki yadro logikasini to'g'rila."
        ))

    # 4. Protokollar sohasi
    if any(k in desc_lower for k in ("bgp", "ospf", "rip", "routing", "marshrut", "protokol", "sdn", "frr")):
        assignments.append((
            4,
            f"Tarmoq protokollari vazifasi: '{task_description}'. BGP/OSPF/FRR sozlamalarini tahlil qil va marshrutlash to'g'ri ishlashini ta'minla."
        ))

    # 5. Xavfsizlik sohasi
    if any(k in desc_lower for k in ("xavfsiz", "security", "ddos", "hujum", "firewall", "chaos", "zaiflik")):
        assignments.append((
            5,
            f"Xavfsizlik auditi: '{task_description}'. Xavfsizlik qoidalarini tekshir va Chaos Monkey orqali nosozliklarga bardoshlikni sinovdan o'tkaz."
        ))

    # 6. Cisco CLI sohasi
    if any(k in desc_lower for k in ("cisco", "cli", "show", "enable", "terminal", "packet tracer", "vlsm", "ipam")):
        assignments.append((
            7,
            f"Cisco CLI vazifasi: '{task_description}'. lab/cli/cisco_ios.py va terminal buyruqlari grammatikasini to'g'rila va testla."
        ))

    # 7. Geo va Global Internet sohasi
    if any(k in desc_lower for k in ("geo", "xarita", "kabel", "subsea", "anycast", "dns", "internet", "shahar")):
        assignments.append((
            8,
            f"Global Internet vazifasi: '{task_description}'. Suvosti kabellari, DNS ierarxiyasi va Geo-map integratsiyasini tahlil qil."
        ))

    # 8. Telemetriya sohasi
    if any(k in desc_lower for k in ("telemetri", "l4", "tcp", "mos", "voip", "pcap", "navbat", "bufferbloat", "unumd")):
        assignments.append((
            9,
            f"Telemetriya vazifasi: '{task_description}'. L4 metrikalari, ovoz sifati (MOS) va tarmoq o'tkazuvchanligini o'lcha."
        ))

    # 9. QA har doim verifikatsiya qiladi
    assignments.append((
        6,
        f"QA va Tekshiruv: '{task_description}' bo'yicha barcha o'zgarishlar kiritilgach, Python unit testlar (lab/tests) va frontend testlarni ishga tushirib, 100% natijani tasdiqla."
    ))

    print(f"{BLD}Taqsimlangan vazifalar:{RST}")
    for idx, prompt in assignments:
        cfg = AGENTS_CONFIG[idx]
        print(f"  → {cfg['color']}[{idx}] {cfg['icon']} {cfg['tag']:<10}{RST}: {prompt}")
        pane_target = f"{SESSION_NAME}:1.{idx}"
        run_cmd(["tmux", "send-keys", "-t", pane_target, prompt, "C-m"])

    print(f"\n{BLD}{GRN}✅ Barcha tanlangan agentlarga vazifalar parallel yuborildi!{RST}\n")


def cmd_focus(agent_target: str):
    """Belgilangan agent paneliga o'tadi va kattalashtiradi (zoom)."""
    idx = resolve_agent(agent_target)
    if not idx:
        print(f"{RED}Xato: Noma'lum agent '{agent_target}'.{RST}")
        return
    if not session_exists():
        print(f"{RED}Xato: Tmux sessiyasi ishlamayapti.{RST}")
        return

    pane_target = f"{SESSION_NAME}:1.{idx}"
    run_cmd(["tmux", "select-window", "-t", f"{SESSION_NAME}:1"])
    run_cmd(["tmux", "select-pane", "-t", pane_target])
    run_cmd(["tmux", "resize-pane", "-t", pane_target, "-Z"])
    cfg = AGENTS_CONFIG[idx]
    print(f"{GRN}Kattalashtirildi: [{idx}] {cfg['icon']} {cfg['name']}{RST}")


def cmd_restart(agent_target: Optional[str] = None):
    """Bitta agentni yoki butun jamoani qayta ishga tushiradi."""
    if not agent_target or agent_target.lower() in ("all", "all-team", "team"):
        cmd_up(force_restart=True)
        return

    idx = resolve_agent(agent_target)
    if not idx:
        print(f"{RED}Noma'lum agent: {agent_target}{RST}")
        return

    cfg = AGENTS_CONFIG[idx]
    pane_target = f"{SESSION_NAME}:1.{idx}"
    print(f"{YEL}[{idx}] {cfg['tag']} ({cfg['profile']}) qayta ishga tushirilmoqda...{RST}")
    run_cmd(["tmux", "send-keys", "-t", pane_target, "C-c", "C-c"])
    time.sleep(0.5)
    run_cmd(["tmux", "send-keys", "-t", pane_target, f"cd {WORKSPACE} && {cfg['profile']} --dangerously-skip-permissions", "C-m"])
    print(f"{GRN}✅ [{idx}] {cfg['tag']} yangilandi!{RST}")


def cmd_stop():
    """Tmux sessiyasini to'xtatadi."""
    if session_exists():
        run_cmd(["tmux", "kill-session", "-t", SESSION_NAME])
        print(f"{GRN}✅ NetLab AI-Team sessiyasi ('{SESSION_NAME}') to'xtatildi.{RST}")
    else:
        print(f"{DIM}Sessiya allaqachon to'xtatilgan.{RST}")


def cmd_attach():
    """Tmux sessiyasiga ulanadi."""
    if not session_exists():
        print(f"{YEL}Sessiya yo'q. Yangisi yaratilmoqda...{RST}")
        cmd_up()
    os.execvp("tmux", ["tmux", "attach-session", "-t", SESSION_NAME])


def main():
    parser = argparse.ArgumentParser(
        description="NetLab Parallel Agent Orchestrator (9-Profile Swarm)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command")

    # up / start
    p_up = sub.add_parser("up", aliases=["start"], help="9 ta agentli tmux sessiyasini ishga tushirish")
    p_up.add_argument("-f", "--force", action="store_true", help="Mavjud sessiyani o'chirib qayta boshlash")

    # status / ls
    sub.add_parser("status", aliases=["ls", "list"], help="Agentlar holati va kvotalarini ko'rsatish")

    # send / run
    p_send = sub.add_parser("send", aliases=["run"], help="Bitta agentga vazifa jo'natish")
    p_send.add_argument("agent", help="Agent nomi, roli yoki raqami (1..9, lead, backend, frontend, qa...)")
    p_send.add_argument("prompt", help="Vazifa yoki savol matni")

    # broadcast / all
    p_bcast = sub.add_parser("broadcast", aliases=["all"], help="Barcha 9 ta agentga bir vaqtda xabar jo'natish")
    p_bcast.add_argument("prompt", help="Xabar matni")

    # plan
    p_plan = sub.add_parser("plan", help="Vazifani tahlil qilib, rollar bo'yicha taqsimlash")
    p_plan.add_argument("task", help="Loyiha vazifasi tavsifi")

    # focus
    p_focus = sub.add_parser("focus", aliases=["zoom"], help="Agent panelini kattalashtirish")
    p_focus.add_argument("agent", help="Agent nomi yoki raqami (1..9)")

    # restart
    p_restart = sub.add_parser("restart", help="Agentni yoki butun jamoani qayta yuklash")
    p_restart.add_argument("agent", nargs="?", default="all", help="Qayta yuklanadigan agent (standart: all)")

    # stop / kill
    sub.add_parser("stop", aliases=["kill", "down"], help="Tmux sessiyasini to'xtatish")

    # attach
    sub.add_parser("attach", help="Tmux sessiyasiga ulanish")

    # board / messages
    sub.add_parser("board", aliases=["msg", "messages", "log"], help="Agentlararo aloqa taxtasini ko'rish")

    args = parser.parse_args()

    if not args.command or args.command in ("status", "ls", "list"):
        cmd_status()
    elif args.command in ("board", "msg", "messages", "log"):
        cmd_board()
    elif args.command in ("up", "start"):
        cmd_up(force_restart=getattr(args, "force", False))
    elif args.command in ("send", "run"):
        cmd_send(args.agent, args.prompt)
    elif args.command in ("broadcast", "all"):
        cmd_broadcast(args.prompt)
    elif args.command == "plan":
        cmd_plan(args.task)
    elif args.command in ("focus", "zoom"):
        cmd_focus(args.agent)
    elif args.command == "restart":
        cmd_restart(args.agent)
    elif args.command in ("stop", "kill", "down"):
        cmd_stop()
    elif args.command == "attach":
        cmd_attach()
    else:
        parser.print_help()


if __name__ == "__main__":
    main()
