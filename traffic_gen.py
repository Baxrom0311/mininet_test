"""Trafik generatori: kunlik (diurnal) yuklanish naqshiga ega real HTTP/
iperf3/DNS/anomaliya trafigi. TCP congestion control va QoS/DSCP belgilash
ham shu yerda amalga oshiriladi."""

import json
import os
import random
import re
import shlex
import threading
import time
from collections import deque

from config import DATA_DIR
from netutil import locked_cmd

TRAFFIC_MIX = [
    ("web",     0.25, "tcp", (100, 2000)),
    ("video",   0.18, "udp", (500, 5000)),
    ("dns",     0.08, "udp", (5, 20)),
    ("bulk",    0.08, "tcp", (2000, 8000)),
    ("voip",    0.05, "udp", (50, 80)),
    ("ssh",     0.05, "tcp", (10, 50)),
    ("gaming",  0.04, "udp", (80, 150)),
    ("email",   0.03, "tcp", (30, 150)),
    ("iot",     0.04, "udp", (1, 10)),
    ("https",   0.08, "tcp", (150, 3000)),    # TLS handshake + payload
    ("streaming", 0.05, "tcp", (800, 4000)),  # Adaptive bitrate (ABR)
    ("p2p",     0.03, "tcp", (500, 6000)),    # Peer-to-peer trafik
    ("cloud",   0.04, "tcp", (200, 2500)),    # Cloud API / SaaS
]

# QoS/DiffServ: trafik turi -> (DSCP nomi, TOS bayt qiymati, navbat bandi)
# band 0 = eng yuqori ustuvorlik (EF, real-vaqt), 1 = o'rta (AF21), 2 = fon (CS1/BE)
DSCP_MAP = {
    "voip":      ("EF",   0xB8, 0),
    "gaming":    ("EF",   0xB8, 0),
    "video":     ("EF",   0xB8, 0),
    "streaming": ("EF",   0xB8, 0),
    "web":       ("AF21", 0x48, 1),
    "https":     ("AF21", 0x48, 1),
    "cloud":     ("AF21", 0x48, 1),
    "ssh":       ("AF21", 0x48, 1),
    "dns":       ("AF21", 0x48, 1),
    "bulk":      ("CS1",  0x20, 2),
    "p2p":       ("CS1",  0x20, 2),
    "email":     ("CS1",  0x20, 2),
    "iot":       ("CS1",  0x20, 2),
}
DEFAULT_DSCP = ("BE", 0x00, 2)

# Anomal/xavfli trafik turlari (kam chastotada)
ANOMALY_MIX = [
    ("port_scan",     0.25, "tcp", (1, 5)),     # nmap-like port scan
    ("syn_flood",     0.15, "tcp", (500, 3000)), # DDoS SYN flood
    ("udp_flood",     0.15, "udp", (1000, 8000)),# UDP volumetric attack
    ("dns_amplify",   0.10, "udp", (50, 200)),   # DNS amplification
    ("slowloris",     0.10, "tcp", (1, 3)),       # Slow HTTP attack
    ("ping_sweep",    0.10, "icmp", (1, 5)),      # Network reconnaissance
    ("brute_force",   0.10, "tcp", (5, 20)),      # SSH/HTTP brute force
    ("data_exfil",    0.05, "tcp", (100, 1000)),  # Data exfiltration
]

# TCP congestion control algoritmlari
TCP_CC_ALGORITHMS = ["cubic", "reno", "bbr"]

# iperf3 server bir vaqtda faqat BITTA testga xizmat qiladi ("server is busy").
# Shuning uchun bir vaqtda ishlashi mumkin bo'lgan har bir oqim o'z portiga ega:
#   5201/5202 — _app_loop (TCP/UDP), 5203 — fon oqimi, 5204 — ABR, 5205 — data_exfil,
#   5300+i — burst (i = klient indeksi), 5300+N+i — congestion_gen.
PORT_APP_TCP, PORT_APP_UDP, PORT_BACKGROUND = 5201, 5202, 5203
PORT_ABR, PORT_EXFIL = 5204, 5205
PORT_PER_CLIENT_BASE = 5300


class TrafficGen:
    def __init__(self, net, topo, seed=None):
        self.net = net
        self.topo = topo
        self._seed = seed
        self._rng = random.Random(seed) if seed is not None else None
        self._running = False
        self._threads = []
        self._log = os.path.join(DATA_DIR, "stats/traffic_log.jsonl")
        self._conn_log = os.path.join(DATA_DIR, "stats/connection_states.jsonl")
        self._dns_log = os.path.join(DATA_DIR, "stats/dns_queries.jsonl")
        self._anomaly_log = os.path.join(DATA_DIR, "stats/anomaly_events.jsonl")
        self._http_log = os.path.join(DATA_DIR, "stats/http_transactions.jsonl")
        self.servers = {n: net.get(n) for n, h in topo["hosts"].items() if h["role"] == "server"}
        self.clients = {n: net.get(n) for n, h in topo["hosts"].items() if h["role"] == "client"}
        self._sim_start = time.time()
        self._time_scale = 3600 / 60
        self._active_connections = deque(maxlen=500)
        self._dns_cache = {}  # DNS cache simulyatsiyasi
        self._conn_counter = 0
        self._host_cc = {}  # host_name -> TCP congestion control algoritmi
        self._client_index = {n: i for i, n in enumerate(self.clients)}

    def _rand(self):
        rng = getattr(self, "_rng", None)
        return rng if rng is not None else random

    def _safe_cmd(self, host, cmd_str):
        # locked_cmd — bir node'da bir vaqtda faqat bitta .cmd() ishlashini
        # kafolatlaydi (Node.cmd() thread-safe emas).
        try:
            return locked_cmd(host, cmd_str)
        except Exception:
            return ""

    # iperf3 klient chiqishida ulanish muvaffaqiyatsizligini aniqlash
    # markerlari (server band / rad etilgan / yo'q). Bularning biri chiqsa
    # test aslida bajarilmagan — uni "muvaffaqiyatli" deb loglash yolg'on
    # ma'lumot bo'lardi.
    _IPERF_FAIL_MARKERS = ("unable to connect", "connection refused",
                           "no route to host", "the server is busy",
                           "unable to receive", "control socket has closed",
                           "interrupt")

    @classmethod
    def _iperf_connected(cls, output):
        """iperf3 klient chiqishiga qarab ulanish amalga oshdimi (rostmi)."""
        if output is None:
            return False
        low = output.lower()
        if "iperf3: error" in low:
            return False
        for m in cls._IPERF_FAIL_MARKERS:
            if m in low:
                return False
        # Muvaffaqiyatli test chiqishida doim natija jadvali/"sender" bo'ladi.
        return ("sender" in low) or ("receiver" in low) or ("bitrate" in low)

    def _burst_port(self, client):
        return PORT_PER_CLIENT_BASE + self._client_index[client.name]

    def _congestion_port(self, client):
        return PORT_PER_CLIENT_BASE + len(self.clients) + self._client_index[client.name]

    def _get_load_factor(self):
        """Vaqtga bog'liq yuklanish koeffitsienti (diurnal pattern)."""
        elapsed = time.time() - self._sim_start
        sim_hour = (elapsed / 60) % 24
        import math
        base = 0.3
        morning_peak = 0.4 * max(0, math.exp(-0.5 * (sim_hour - 12) ** 2 / 4))
        evening_peak = 0.5 * max(0, math.exp(-0.5 * (sim_hour - 20) ** 2 / 3))
        night_dip = -0.2 * max(0, math.exp(-0.5 * (sim_hour - 4) ** 2 / 4))
        noise = self._rand().uniform(-0.05, 0.05)
        return max(0.1, min(1.0, base + morning_peak + evening_peak + night_dip + noise))

    def start(self):
        self._running = True
        if getattr(self, "_seed", None) is not None:
            self._rng = random.Random(self._seed)
        srv_list = list(self.servers.values())

        # ── 1. Real HTTP serverlar ──
        # 5201/5202 — old-plan (foreground) testlar uchun; 5203 — uzoq
        # muddatli fon oqimi uchun ALOHIDA daemon. Ilgari 24 soatlik fon
        # oqimi 5201'dagi yagona test daemon'ini band qilib qo'yardi, shu
        # sababli ko'p foreground TCP test rad etilardi (lekin baribir
        # "bajarilgan" deb loglanardi). Endi fon oqimi 5203'da yashaydi.
        n_cli = len(self.clients)
        daemon_ports = ([PORT_APP_TCP, PORT_APP_UDP, PORT_BACKGROUND, PORT_ABR, PORT_EXFIL]
                        + list(range(PORT_PER_CLIENT_BASE, PORT_PER_CLIENT_BASE + 2 * n_cli)))
        for name, host in self.servers.items():
            self._safe_cmd(host, " ; ".join(f"iperf3 -s -p {p} -D 2>/dev/null" for p in daemon_ports))
            # Real HTTP server (Python) — yengil fayllar
            self._safe_cmd(host, "mkdir -p /tmp/www")
            self._safe_cmd(host, "dd if=/dev/urandom of=/tmp/www/small.bin bs=1K count=5 2>/dev/null")
            self._safe_cmd(host, "dd if=/dev/urandom of=/tmp/www/medium.bin bs=1K count=50 2>/dev/null")
            self._safe_cmd(host, "dd if=/dev/urandom of=/tmp/www/large.bin bs=1K count=200 2>/dev/null")
            self._safe_cmd(host, "echo '<html><body>Server " + name + "</body></html>' > /tmp/www/index.html")
            self._safe_cmd(host, "cd /tmp/www && python3 -m http.server 80 &")

        # ── 2. TCP CC algoritmlarini aralash qo'yish (client + server) ──
        # Server tomonining CC algoritmi ham muhim — server->client yuklab
        # olishda oqim server tomonidagi algoritm bilan boshqariladi.
        for name, host in list(self.clients.items()) + list(self.servers.items()):
            cc = self._rand().choice(TCP_CC_ALGORITHMS)
            self._safe_cmd(host, f"sysctl -w net.ipv4.tcp_congestion_control={cc} 2>/dev/null")
            self._host_cc[name] = cc
            self._log_event("tcp_cc_set", name, "", "config", cc, tcp_cc=cc)

        # ── 3. Background traffic ──
        for name, client in self.clients.items():
            srv = self._rand().choice(srv_list)
            bw = self._rand().choice(["30K", "50K", "100K"])
            # Fon oqimi ALOHIDA 5203 portida — 5201/5202 foreground testlar
            # uchun bo'sh qoladi.
            self._safe_cmd(client, f"iperf3 -c {srv.IP()} -p {PORT_BACKGROUND} -t 86400 -b {bw} --logfile /dev/null &")
            self._log_event("background", name, srv.name, "tcp", bw, tcp_cc=self._host_cc.get(name))

        # ── 4. Barcha loop'lar ──
        for target in [self._app_loop, self._burst_loop, self._congestion_loop,
                       self._http_loop, self._dns_loop, self._anomaly_loop,
                       self._connection_state_loop, self._adaptive_bitrate_loop]:
            t = threading.Thread(target=target, daemon=True)
            t.start()
            self._threads.append(t)
        print(f"[Traffic] {len(self.clients)} client -> {len(self.servers)} server (diurnal+http+dns+anomaly)")

    def stop(self):
        self._running = False
        for h in list(self.servers.values()) + list(self.clients.values()):
            self._safe_cmd(h, "killall -9 iperf3 2>/dev/null")
        # `python3 -m http.server 80 &` host namespace'ida qolib ketmasin
        for h in self.servers.values():
            self._safe_cmd(h, "pkill -f 'http.server 80' 2>/dev/null")
        for t in self._threads:
            t.join(timeout=5)

    def _app_loop(self):
        srv_list = list(self.servers.values())
        cli_list = list(self.clients.values())
        rng = self._rand()
        while self._running:
            load = self._get_load_factor()
            r = rng.random()
            cumul = 0
            chosen = TRAFFIC_MIX[0]
            for mix in TRAFFIC_MIX:
                cumul += mix[1]
                if r <= cumul:
                    chosen = mix
                    break
            name, _, proto, rate_range = chosen
            # Rate scales with load factor
            base_rate = rng.randint(rate_range[0], rate_range[1])
            # -b 0 iperf3'da "cheksiz" degani — past yuklamada ham kamida 1K.
            rate = max(1, int(base_rate * load))
            duration = rng.randint(2, 20)
            client = rng.choice(cli_list)
            server = rng.choice(srv_list)
            port = PORT_APP_TCP if proto == "tcp" else PORT_APP_UDP
            flag = "" if proto == "tcp" else "-u "
            dscp_name, tos, band = DSCP_MAP.get(name, DEFAULT_DSCP)
            # Foreground testni SINXRON (background `&` emas) ishga tushiramiz
            # va klient chiqishini o'qiymiz. Yagona test daemon'i band bo'lsa
            # iperf3 ulanolmaydi — bunday rad etilgan oqimni "bajarilgan" deb
            # loglash yolg'on ma'lumot bo'lardi. --connect-timeout rad etishni
            # tez aniqlaydi (server band bo'lsa uzoq osilib qolmaydi).
            out = self._safe_cmd(client,
                f"iperf3 -c {server.IP()} -p {port} {flag}-t {duration} -b {rate}K "
                f"-S {tos} --connect-timeout 2000 2>&1")
            if self._iperf_connected(out):
                self._log_event(name, client.name, server.name, proto, f"{rate}K",
                               load_factor=round(load, 2), tcp_cc=self._host_cc.get(client.name),
                               dscp=dscp_name, queue_band=band, connected=True)
            time.sleep(rng.uniform(0.3, 2.0))

    def _burst_loop(self):
        rng = self._rand()
        while self._running:
            time.sleep(rng.randint(15, 50))
            if not self._running:
                break
            load = self._get_load_factor()
            if rng.random() > load:
                continue  # Kechasi burst kam
            if not self.clients or not self.servers:
                continue
            srv = rng.choice(list(self.servers.values()))
            clients = rng.sample(list(self.clients.values()), min(3, len(self.clients)))
            dscp_name, tos, band = DSCP_MAP["web"]  # burst = to'satdan interaktiv yuklanish
            for c in clients:
                rate = rng.randint(2000, 8000)
                self._safe_cmd(c, f"iperf3 -c {srv.IP()} -p {self._burst_port(c)} -t 3 -b {rate}K -S {tos} --logfile /dev/null &")
            self._log_event("burst", ",".join(c.name for c in clients), srv.name, "tcp", "high",
                           load_factor=round(load, 2),
                           tcp_cc=",".join(self._host_cc.get(c.name, "") for c in clients),
                           dscp=dscp_name, queue_band=band)

    def _congestion_loop(self):
        """Maxsus congestion - bottleneck linkni to'ldirish."""
        rng = self._rand()
        while self._running:
            time.sleep(rng.randint(20, 60))
            if not self._running:
                break
            load = self._get_load_factor()
            if load < 0.5:
                continue
            # Eng kichik bandwidth linkni topish va uni to'ldirish
            if not self.clients or not self.servers or not self.topo.get("links"):
                continue
            valid_links = [(k, v) for k, v in self.topo["links"].items() if float(v.get("bw", 0) or 0) > 0]
            if not valid_links:
                continue
            min_bw_link = min(valid_links, key=lambda x: float(x[1]["bw"]))
            bw = float(min_bw_link[1]["bw"])
            # Bottleneck'ni to'ldiradigan trafik
            srv = rng.choice(list(self.servers.values()))
            dscp_name, tos, band = DSCP_MAP["bulk"]  # bottleneck to'ldirish = fon trafik
            for c in list(self.clients.values()):
                rate = max(1, int(bw * 1000 * 0.3))  # Link kapasitetining 30% (>=1K)
                self._safe_cmd(c, f"iperf3 -c {srv.IP()} -p {self._congestion_port(c)} -t 5 -b {rate}K -S {tos} --logfile /dev/null &")
            self._log_event("congestion_gen", "all_clients", srv.name, "tcp",
                           f"{bw}Mbps_link", load_factor=round(load, 2),
                           dscp=dscp_name, queue_band=band)

    @staticmethod
    def _parse_curl(output):
        """`curl -w '%{http_code} %{size_download} %{time_total}'` chiqishini
        (oxirida " RC=<exit>") tahlil qiladi.

        Qaytaradi: (status_code:int, bytes_downloaded:int, time_ms:float|None,
        rc:int|None). Ulanish amalga oshmasa curl http_code=000 (ya'ni 0) va
        rc!=0 chiqaradi — bu holat SOXTALASHTIRILMAY, o'sha holicha loglanadi."""
        status_code, bytes_dl, time_ms, rc = 0, 0, None, None
        if not output:
            return status_code, bytes_dl, time_ms, rc
        text = output.strip()
        rc_idx = text.rfind("RC=")
        if rc_idx != -1:
            tail = text[rc_idx + 3:].strip().split()
            if tail:
                try:
                    rc = int(tail[0])
                except ValueError:
                    rc = None
            text = text[:rc_idx].strip()
        parts = text.split()
        if len(parts) >= 3:
            try:
                status_code = int(parts[-3])
            except ValueError:
                pass
            try:
                bytes_dl = max(0, int(float(parts[-2])))
            except ValueError:
                pass
            try:
                time_ms = max(0.0, round(float(parts[-1]) * 1000, 2))
            except ValueError:
                pass
        return status_code, bytes_dl, time_ms, rc

    # ── Real HTTP trafik (curl) ──
    def _http_loop(self):
        """Real HTTP GET/POST so'rovlari — turli URL, turli o'lcham.

        Barcha loglangan maydonlar REAL o'lchanadi: status_code va
        bytes_downloaded curl'ning `-w` chiqishidan, response_time esa
        curl `time_total`'idan olinadi. Ilgari status/bytes/keep_alive/
        user_agent/tls tasodifiy generatsiya qilinar edi — ular endi butunlay
        olib tashlandi (o'lchab bo'lmaydigan qiymatlarni fakt sifatida
        ko'rsatmaslik uchun)."""
        srv_list = list(self.servers.values())
        cli_list = list(self.clients.values())
        files = ["index.html", "small.bin", "medium.bin", "large.bin"]
        methods = ["GET"] * 8 + ["POST"] * 2  # 80% GET, 20% POST
        curl_w = "%{http_code} %{size_download} %{time_total}"
        rng = self._rand()
        while self._running:
            client = rng.choice(cli_list)
            server = rng.choice(srv_list)
            method = rng.choice(methods)
            target = rng.choice(files)
            url = f"http://{server.IP()}/{target}"
            start_t = time.time()
            if method == "GET":
                result = self._safe_cmd(client,
                    f"curl -s -o /dev/null -w '{curl_w}' --max-time 5 {url} 2>/dev/null; "
                    f'echo " RC=$?"')
            else:
                # Chegaralangan tasodifiy yuk — ilgari `-d '@/dev/urandom'`
                # oqimni --max-time gacha cheksiz xotiraga bufer qilardi. Endi
                # aniq o'lchamdagi vaqtinchalik faylni --data-binary bilan
                # yuboramiz.
                payload_size = rng.randint(100, 5000)
                payload_file = f"/tmp/http_post_{client.name}.bin"
                result = self._safe_cmd(client,
                    f"head -c {payload_size} /dev/urandom > {payload_file} 2>/dev/null; "
                    f"curl -s -o /dev/null -w '{curl_w}' -X POST --data-binary @{payload_file} "
                    f"--max-time 5 {url} 2>/dev/null; "
                    f'echo " RC=$?"')
            elapsed_ms = (time.time() - start_t) * 1000
            status_code, bytes_dl, curl_ms, rc = self._parse_curl(result)
            response_ms = curl_ms if curl_ms is not None else round(elapsed_ms, 2)
            self._conn_counter += 1
            conn_id = self._conn_counter
            entry = {
                "ts": time.time(), "conn_id": conn_id,
                "client": client.name, "client_ip": client.IP(),
                "server": server.name, "server_ip": server.IP(),
                "method": method, "url": f"/{target}", "port": 80,
                "status_code": status_code,        # REAL (curl %{http_code}); 0 = ulanmadi
                "response_time_ms": response_ms,   # REAL (curl time_total yoki wall-clock)
                "bytes_downloaded": bytes_dl,      # REAL (curl %{size_download})
                "curl_exit_code": rc,              # 0 = muvaffaqiyat
                "tcp_cc": self._host_cc.get(client.name),
            }
            try:
                with open(self._http_log, "a") as f:
                    f.write(json.dumps(entry) + "\n")
            except OSError:
                pass
            self._log_event("http", client.name, server.name, "tcp", f"{method}:{target}",
                           status=status_code, response_ms=response_ms,
                           tcp_cc=self._host_cc.get(client.name))
            time.sleep(rng.uniform(0.3, 1.5))

    # ── DNS Resolution zanjiri (root -> TLD -> authoritative) ──
    def _dns_loop(self):
        """DNS so'rovlarni simulyatsiya — real ko'p bosqichli rekursiya:
        resolver avval root'ga, keyin TLD'ga, oxirida authoritative serverga
        murojaat qiladi (har biri o'z darajasida keshlanadi)."""
        cli_list = list(self.clients.values())
        dns_servers = [h for n, h in self.servers.items() if "dns" in n.lower()]
        if not dns_servers:
            dns_servers = list(self.servers.values())[:1]
        domains = [
            ("example.com", "A", 300), ("cdn.example.com", "CNAME", 60),
            ("api.service.io", "A", 120), ("mail.example.com", "MX", 3600),
            ("video.stream.tv", "A", 30), ("login.secure.bank", "A", 180),
            ("iot-hub.device.net", "A", 600), ("game.server.gg", "A", 15),
            ("news.portal.org", "A", 90), ("search.engine.com", "A", 45),
            ("social.media.app", "A", 60), ("cloud.storage.io", "AAAA", 120),
            ("malware.bad.evil", "A", 0),  # Suspicious domain
            ("c2.hidden.onion", "A", 0),   # C2 callback attempt
        ]
        # Har daraja uchun keshlash muddati: root/TLD kamdan-kam o'zgaradi,
        # authoritative javob domenning o'z TTL'siga bog'liq.
        ROOT_TTL = 21600   # ~6 soat — root NS ma'lumoti uzoq keshlanadi
        TLD_TTL = 3600     # 1 soat — TLD NS ma'lumoti
        STAGE_MULT = {"root": (1.0, 1.4), "tld": (1.0, 1.8), "authoritative": (1.0, 2.5)}
        resolution_counter = 0
        rng = self._rand()
        while self._running:
            client = rng.choice(cli_list)
            domain, qtype, ttl = rng.choice(domains)
            dns_srv = rng.choice(dns_servers)
            tld = domain.rsplit(".", 1)[-1]
            now = time.time()

            root_key = f"{client.name}:root:{tld}"
            tld_key = f"{client.name}:tld:{tld}"
            auth_key = f"{client.name}:auth:{domain}"

            def _fresh(key, default_ttl):
                c = self._dns_cache.get(key)
                return bool(c and (now - c["ts"]) < c.get("ttl", default_ttl))

            root_fresh = _fresh(root_key, ROOT_TTL)
            tld_fresh = _fresh(tld_key, TLD_TTL)
            auth_fresh = _fresh(auth_key, ttl)

            resolution_counter += 1
            resolution_id = f"{client.name}-{resolution_counter}-{int(now)}"

            if auth_fresh:
                # To'liq kesh urishi — hech qanday tarmoq so'rovi kerak emas
                entry = {
                    "ts": now, "resolution_id": resolution_id,
                    "client": client.name, "client_ip": client.IP(),
                    "dns_server": dns_srv.name, "dns_server_ip": dns_srv.IP(),
                    "domain": domain, "query_type": qtype, "ttl": ttl,
                    "stage": "cache", "referral_to": "",
                    "response_time_ms": round(rng.uniform(0.1, 0.5), 2),
                    "cache_hit": True, "source": "cache",
                    "rcode": "NOERROR", "is_suspicious": False,
                }
                self._append_dns(entry)
                time.sleep(rng.uniform(0.5, 4.0))
                continue

            # Bazaviy tarmoq kechikishini bitta real ping bilan o'lchaymiz,
            # so'ng har bosqich shu asosda o'z ulushini qo'shadi (real
            # zanjirda har bosqich alohida RTT sarflaydi).
            start_t = time.time()
            ping_out = self._safe_cmd(client, f"ping -c 1 -W 1 {dns_srv.IP()} 2>&1; echo RC=$?")
            base_rtt = max((time.time() - start_t) * 1000, 0.2)
            ping_ok = True
            if ping_out:
                m_rtt = re.search(r"time[=<]([\d.]+)\s*ms", ping_out)
                if m_rtt:
                    base_rtt = max(0.05, float(m_rtt.group(1)))
                else:
                    m_rc = re.search(r"RC=(\d+)", ping_out)
                    if m_rc and int(m_rc.group(1)) != 0:
                        ping_ok = False

            stages = []
            if not root_fresh:
                stages.append(("root", f"tld-ns.{tld}"))
                self._dns_cache[root_key] = {"ts": now, "ttl": ROOT_TTL}
            if not tld_fresh:
                stages.append(("tld", f"ns.{domain}"))
                self._dns_cache[tld_key] = {"ts": now, "ttl": TLD_TTL}
            stages.append(("authoritative", ""))
            self._dns_cache[auth_key] = {"ts": now, "ttl": ttl}

            total_time = 0.0
            for stage_name, referral_to in stages:
                lo, hi = STAGE_MULT[stage_name]
                stage_time = base_rtt * rng.uniform(lo, hi)
                total_time += stage_time

                is_final = stage_name == "authoritative"
                rcode = "NOERROR"
                is_suspicious = False
                if is_final:
                    is_suspicious = "malware" in domain or "hidden" in domain
                    if not ping_ok:
                        rcode = "SERVFAIL"
                    elif is_suspicious:
                        rcode = rng.choice(["NXDOMAIN", "NOERROR", "SERVFAIL"])
                    elif rng.random() < 0.02:
                        rcode = rng.choice(["NXDOMAIN", "SERVFAIL", "REFUSED"])

                entry = {
                    "ts": now, "resolution_id": resolution_id,
                    "client": client.name, "client_ip": client.IP(),
                    "dns_server": dns_srv.name, "dns_server_ip": dns_srv.IP(),
                    "domain": domain, "query_type": qtype, "ttl": ttl,
                    "stage": stage_name, "referral_to": referral_to,
                    "response_time_ms": round(stage_time, 2),
                    "total_response_time_ms": round(total_time, 2) if is_final else None,
                    "cache_hit": False, "source": "recursive" if len(stages) > 1 else "authoritative",
                    "rcode": rcode, "is_suspicious": is_suspicious,
                }
                self._append_dns(entry)
            time.sleep(rng.uniform(0.5, 4.0))

    def _append_dns(self, entry):
        try:
            with open(self._dns_log, "a") as f:
                f.write(json.dumps(entry) + "\n")
        except OSError:
            pass

    # ── Anomal trafik (scan, DDoS, exfil) ──
    def _anomaly_loop(self):
        """Xavfli/anomal trafik — IDS/IPS dataset uchun."""
        cli_list = list(self.clients.values())
        srv_list = list(self.servers.values())
        rng = self._rand()
        while self._running:
            time.sleep(rng.randint(5, 20))
            if not self._running:
                break
            load = self._get_load_factor()
            # Anomallar tunda ko'p (attackerlar tunda faol)
            anomaly_prob = 0.6 if load < 0.3 else 0.35
            if rng.random() > anomaly_prob:
                continue

            r = rng.random()
            cumul = 0
            chosen = ANOMALY_MIX[0]
            for mix in ANOMALY_MIX:
                cumul += mix[1]
                if r <= cumul:
                    chosen = mix
                    break

            a_name, _, proto, rate_range = chosen
            attacker = rng.choice(cli_list)
            target = rng.choice(srv_list)
            duration = rng.randint(2, 15)

            commands = []
            targets = [target.IP()]
            def enqueue(_host, command):
                commands.append(command)

            if a_name == "port_scan":
                start_port = rng.randint(1, 1000)
                count = rng.randint(5, 20)
                enqueue(attacker,
                    f"hping3 -S -p ++{start_port} -c {count} "
                    f"{target.IP()} 2>/dev/null &")
                details = f"ports={start_port}-{start_port+count}"
            elif a_name == "syn_flood":
                count = rng.randint(50, 200)
                port = rng.choice([80, 443, 22, 8080])
                enqueue(attacker,
                    f"hping3 -S -p {port} -i u10000 "
                    f"-c {count} {target.IP()} 2>/dev/null &")
                details = f"port={port} count={count}"
            elif a_name == "udp_flood":
                count = rng.randint(50, 200)
                port = rng.choice([53, 123, 161, 1900])
                enqueue(attacker,
                    f"hping3 --udp -p {port} -i u10000 -c {count} {target.IP()} 2>/dev/null &")
                details = f"port={port} count={count}"
            elif a_name == "dns_amplify":
                enqueue(attacker,
                    f"hping3 --udp -p 53 -d 40 -c 50 {target.IP()} 2>/dev/null &")
                details = "dns_amplification"
            elif a_name == "ping_sweep":
                subnet = target.IP().rsplit(".", 1)[0]
                targets = [f"{subnet}.{last}" for last in (1, 2, 254)]
                enqueue(attacker, f"ping -c 1 -W 1 {subnet}.1 > /dev/null 2>&1 &")
                enqueue(attacker, f"ping -c 1 -W 1 {subnet}.2 > /dev/null 2>&1 &")
                enqueue(attacker, f"ping -c 1 -W 1 {subnet}.254 > /dev/null 2>&1 &")
                details = f"subnet={subnet}.0/24"
            elif a_name == "brute_force":
                for _ in range(rng.randint(2, 5)):
                    enqueue(attacker,
                        f"curl -s -o /dev/null --max-time 2 "
                        f"'http://{target.IP()}/login?user=admin&pass={rng.randint(1000,9999)}' 2>/dev/null &")
                details = "http_brute_force"
            elif a_name == "data_exfil":
                rate = rng.randint(rate_range[0], rate_range[1])
                enqueue(attacker,
                    f"iperf3 -c {target.IP()} -p {PORT_EXFIL} -t {min(duration,5)} -b {rate}K --logfile /dev/null &")
                details = f"exfil_rate={rate}K"
            else:
                # slowloris
                for _ in range(rng.randint(2, 5)):
                    enqueue(attacker,
                        f"curl -s -o /dev/null --max-time {min(duration,5)} "
                        f"http://{target.IP()}/large.bin 2>/dev/null &")
                details = "slowloris_connections"

            started = time.time()
            script = "\n".join(commands) + "\nwait"
            self._safe_cmd(attacker, f"timeout {duration}s bash -c {shlex.quote(script)}")
            actual_duration = time.time() - started
            entry = {
                "ts": started, "type": a_name, "attacker": attacker.name,
                "attacker_ip": attacker.IP(), "target": target.name,
                "target_ip": target.IP(), "target_ips": targets, "proto": proto,
                "duration_sec": actual_duration, "details": details,
                "severity": {"port_scan": "medium", "syn_flood": "critical",
                             "udp_flood": "critical", "dns_amplify": "high",
                             "slowloris": "high", "ping_sweep": "low",
                             "brute_force": "high", "data_exfil": "critical"}.get(a_name, "medium"),
                "is_anomaly": True,
                "sim_hour": round((time.time() - self._sim_start) / 60 % 24, 1),
            }
            try:
                with open(self._anomaly_log, "a") as f:
                    f.write(json.dumps(entry) + "\n")
            except OSError:
                pass
            self._log_event(f"anomaly:{a_name}", attacker.name, target.name, proto,
                           details, severity=entry["severity"])

    # ── TCP Connection state tracking ──
    def _connection_state_loop(self):
        """TCP connection holatlari — SYN, ESTABLISHED, FIN_WAIT, TIME_WAIT."""
        rng = self._rand()
        while self._running:
            time.sleep(8)
            if not self._running:
                break
            for host in rng.sample(list(self.net.hosts), min(4, len(self.net.hosts))):
                try:
                    # ss (socket statistics) orqali connection holatlarini o'qish
                    result = self._safe_cmd(host, "ss -tan 2>/dev/null")
                    if not result:
                        continue
                    states = self._count_tcp_states(result)
                    entry = {
                        "ts": time.time(), "host": host.name, "host_ip": host.IP(),
                        **states,
                        "total_connections": sum(states.values()),
                        "active_connections": states["ESTAB"] + states["SYN-SENT"] + states["SYN-RECV"],
                    }
                    try:
                        with open(self._conn_log, "a") as f:
                            f.write(json.dumps(entry) + "\n")
                    except OSError:
                        pass
                except Exception:
                    pass

    _TCP_STATES = ("LISTEN", "SYN-SENT", "SYN-RECV", "ESTAB", "FIN-WAIT-1", "FIN-WAIT-2",
                   "CLOSE-WAIT", "CLOSING", "LAST-ACK", "TIME-WAIT", "CLOSED")

    @classmethod
    def _count_tcp_states(cls, ss_output):
        """`ss -tan` chiqishidagi har qatorning BIRINCHI ustuni (State) bo'yicha sanaydi.
        Ilgari `| tail -30` jami sonni 30 bilan cheklardi (SYN flood paytida aynan
        eng muhim qiymat kesilardi) va substring moslash ishlatilardi."""
        states = dict.fromkeys(cls._TCP_STATES, 0)
        for line in ss_output.splitlines():
            parts = line.split(None, 1)
            if parts and parts[0] in states:
                states[parts[0]] += 1
        return states

    # ── Adaptive Bitrate Streaming (ABR) ──
    def _adaptive_bitrate_loop(self):
        """Video streaming — bitrate dinamik o'zgaradi tarmoq holatiga qarab."""
        cli_list = list(self.clients.values())
        srv_list = list(self.servers.values())
        quality_levels = [
            ("240p", 300), ("360p", 700), ("480p", 1500),
            ("720p", 3000), ("1080p", 6000), ("4K", 15000),
        ]
        rng = self._rand()
        while self._running:
            time.sleep(rng.randint(5, 15))
            if not self._running:
                break
            load = self._get_load_factor()
            if rng.random() > load * 0.6:
                continue
            client = rng.choice(cli_list)
            server = rng.choice(srv_list)
            # Avval kichik segment (bitrate probe)
            current_quality = 2  # 480p dan boshlash
            segments = rng.randint(3, 8)
            for seg in range(segments):
                if not self._running:
                    break
                quality_name, bitrate = quality_levels[current_quality]
                duration = rng.uniform(2, 4)  # segment davomiyligi (s)
                rate = int(bitrate * rng.uniform(0.8, 1.2))
                # Segmentni server->klient (-R) yo'nalishida, tezlik cheklovisiz
                # yuklab olamiz: o'lchami = bitrate * davomiylik. Yuklash vaqti
                # tarmoq imkoniyatini aks ettiradi (ilgari `-t int(duration)`
                # ishlatilgani uchun vaqt tarmoqqa emas, butunlashga bog'liq edi).
                segment_kb = max(1, int(rate * duration / 8.192))
                start_t = time.time()
                out = self._safe_cmd(client,
                    f"iperf3 -c {server.IP()} -p {PORT_ABR} -R -n {segment_kb}K "
                    f"--connect-timeout 2000 2>&1")
                real_time = time.time() - start_t
                if not self._iperf_connected(out):
                    # Segment yuklanmadi — bu tez tarmoq emas, uzilish.
                    self._log_event("abr_stream", client.name, server.name, "tcp",
                                   f"{quality_name}:{rate}K", rebuffer=True, buffer_ratio=0.0,
                                   segment_kb=segment_kb, connected=False)
                    if current_quality > 0:
                        current_quality -= 1
                    continue
                buffer_ratio = duration / max(real_time, 0.01)
                if buffer_ratio > 1.5 and current_quality < len(quality_levels) - 1:
                    current_quality += 1  # Quality up
                elif buffer_ratio < 0.8 and current_quality > 0:
                    current_quality -= 1  # Quality down (buffering)
                rebuffer = real_time > duration
                self._log_event("abr_stream", client.name, server.name, "tcp",
                               f"{quality_name}:{rate}K", rebuffer=rebuffer,
                               buffer_ratio=round(buffer_ratio, 2), segment_kb=segment_kb,
                               download_time_sec=round(real_time, 3), connected=True)

    def _log_event(self, traffic_type, client, server, proto, rate, **extra):
        entry = {"ts": time.time(), "type": traffic_type, "client": client,
                 "server": server, "proto": proto, "rate": rate, **extra}
        try:
            with open(self._log, "a") as f:
                f.write(json.dumps(entry) + "\n")
        except OSError:
            pass
