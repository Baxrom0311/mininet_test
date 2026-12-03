"""Dinamik tarmoq nosozliklari: congestion, link flap, packet reorder,
buffer bloat, MTU blackhole, duplicate, jitter spike."""

import json
import os
import random
import re
import threading
import time

from config import DATA_DIR
from netutil import locked_cmd
from network_build import QOS_BANDS, get_base_netem

# QOS_BANDS (network_build.py) — (classid, handle, share) ro'yxati EF/AF21/BE
# tartibida. Shu yerda tc buyruqlari uchun "1:<hex>" parent handle satrlariga
# aylantiramiz — ikkala modul ham bitta manbadan (network_build.QOS_BANDS)
# ozg'atiladi, shuning uchun ID'lar hech qachon bir-biridan uzoqlashmaydi.
_QOS_BAND_NAMES = ("EF", "AF21", "BE")
BAND_HANDLES = {name: f"1:{classid:x}" for name, (classid, _, _) in zip(_QOS_BAND_NAMES, QOS_BANDS)}

# Dinamik impairmentlar
IMPAIRMENT_EVENTS = [
    {"name": "congestion",    "prob": 0.25, "delay": (20, 80),  "loss": (2, 8),   "dur": (5, 25)},
    {"name": "micro_burst",   "prob": 0.15, "delay": (40, 150), "loss": (5, 15),  "dur": (1, 5)},
    {"name": "link_degrade",  "prob": 0.15, "delay": (10, 40),  "loss": (1, 5),   "dur": (15, 60)},
    {"name": "link_flap",     "prob": 0.08, "delay": (0, 0),    "loss": (0, 0),   "dur": (2, 8)},
    {"name": "route_change",  "prob": 0.05, "delay": (5, 20),   "loss": (0, 2),   "dur": (3, 10)},
    {"name": "packet_reorder","prob": 0.10, "delay": (0, 0),    "loss": (0, 0),   "dur": (5, 20)},
    {"name": "buffer_bloat",  "prob": 0.10, "delay": (50, 300), "loss": (0, 1),   "dur": (10, 40)},
    {"name": "mtu_blackhole", "prob": 0.04, "delay": (0, 0),    "loss": (0, 0),   "dur": (5, 15)},
    {"name": "duplicate",     "prob": 0.03, "delay": (0, 0),    "loss": (0, 0),   "dur": (3, 10)},
    {"name": "jitter_spike",  "prob": 0.10, "delay": (10, 50),  "loss": (0, 1),   "dur": (5, 15)},
]

# congestion/micro_burst = haqiqiy link-keng saturation, shuning uchun EF/AF21
# navbatlariga ham (kichikroq miqyosda) sizib kiradi. Qolgan turlar (reorder,
# buffer_bloat, jitter_spike, mtu, duplicate, link_flap, link_degrade,
# route_change) fon-trafik hodisalari deb hisoblanadi va faqat BE'ga tegadi.
_LEAK_EVENTS = ("congestion", "micro_burst")
_LEAK_FACTOR_RANGE = (0.20, 0.25)  # EF/AF21 zarari BE'ning shuncha ulushi


def _tc_change(node, ifname, band_handle, netem_args):
    """`band_handle` — masalan "1:30" (BE). Handle raqami parent bilan bir
    xil bo'lishi shart (network_build._setup_qos_qdisc bilan mos)."""
    handle = band_handle.split(":")[1]
    locked_cmd(node, f"tc qdisc change dev {ifname} parent {band_handle} handle {handle}: netem {netem_args}")


def _time_to_ms(val, unit):
    x = max(0.0, float(val))
    u = (unit or "ms").lower()
    if u in ("us", "usec"):
        return x / 1000.0
    if u in ("s", "sec"):
        return x * 1000.0
    return x


def _parse_base_netem(base_str):
    """Bazaviy netem satridan (delay, jitter, loss, limit) ni ajratadi."""
    if not base_str:
        return 0.0, 0.0, 0.0, None
    delay = jitter = loss = 0.0
    limit = None
    m_d = re.search(r"\bdelay\s+([\d.]+)\s*(us|ms|s)?(?:\s+([\d.]+)\s*(us|ms|s)?)?", base_str)
    if m_d:
        delay = _time_to_ms(m_d.group(1), m_d.group(2))
        if m_d.group(3):
            jitter = _time_to_ms(m_d.group(3), m_d.group(4))
    m_l = re.search(r"\bloss\s+([\d.]+)%", base_str)
    if m_l:
        loss = max(0.0, min(100.0, float(m_l.group(1))))
    m_lim = re.search(r"\blimit\s+(\d+)", base_str)
    if m_lim:
        limit = int(m_lim.group(1))
    return delay, jitter, loss, limit


def _format_netem(delay_ms, jitter_ms=0.0, loss_pct=0.0, limit=None, extra=""):
    """Fizik chegaralar ichida tc netem argument satrini tuzadi."""
    d = max(0.0, float(delay_ms))
    j = max(0.0, float(jitter_ms))
    l = max(0.0, min(100.0, float(loss_pct)))
    parts = [f"delay {d:.2f}ms" if not d.is_integer() else f"delay {int(d)}ms"]
    if j > 0:
        parts.append(f"{j:.2f}ms" if not j.is_integer() else f"{int(j)}ms")
    if extra:
        parts.append(extra.strip())
    if l > 0:
        parts.append(f"loss {l:.2f}%")
    if limit is not None and limit > 0:
        parts.append(f"limit {int(limit)}")
    return " ".join(parts)


class Impairments:
    def __init__(self, net, seed=None):
        self.net = net
        self._seed = seed
        self._rng = random.Random(seed) if seed is not None else None
        self._running = False
        self._thread = None
        self._restore_threads = []  # har impairment o'zining restore fon-threadini shu yerga qo'shadi
        self._log = os.path.join(DATA_DIR, "stats/impairment_log.jsonl")
        # stop() restore threadlarini darhol uyg'otadi: ular hodisa oxirini
        # kutmasdan tc/link holatini tiklaydi (ilgari har biri 65s gacha join qilinardi).
        self._stop_evt = threading.Event()
        # Faol hodisasi bor interfeyslar. Ikki hodisa bitta interfeysni ustma-ust
        # o'zgartirsa, birinchisining restore'i ikkinchisini muddatidan oldin bekor
        # qilib, logdagi davomiylik va yorliqlarni noto'g'ri qilardi.
        self._busy = set()
        self._busy_lock = threading.Lock()

    def _rand(self):
        rng = getattr(self, "_rng", None)
        return rng if rng is not None else random

    def start(self):
        self._running = True
        if getattr(self, "_seed", None) is not None:
            self._rng = random.Random(self._seed)
        self._stop_evt.clear()
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()

    def stop(self):
        self._running = False
        self._stop_evt.set()
        if self._thread:
            self._thread.join(timeout=10)
        # Restore threadlar stop hodisasi bilan uyg'onib, tc/link'ni asl holatga
        # qaytaradi va "_end" logini yozadi. Ularni join qilmasak, dataset_builder
        # impairment_log.jsonl'ni to'liq bo'lmagan holatda o'qib qolishi yoki
        # net.stop() bilan poyga qilishi mumkin.
        for t in self._restore_threads:
            t.join(timeout=10)

    def _claim(self, *ifnames):
        with self._busy_lock:
            if any(i in self._busy for i in ifnames):
                return False
            self._busy.update(ifnames)
            return True

    def _release(self, *ifnames):
        with self._busy_lock:
            self._busy.difference_update(ifnames)

    def _spawn_restore(self, dur, restore, ifnames):
        """`dur` soniya (yoki stop() gacha) kutib `restore()` ni chaqiradi, so'ng
        interfeyslarni bo'shatadi."""
        def run():
            try:
                self._stop_evt.wait(dur)
                restore()
            finally:
                self._release(*ifnames)
        self._restore_threads = [t for t in self._restore_threads if t.is_alive()]
        t = threading.Thread(target=run, daemon=True)
        t.start()
        self._restore_threads.append(t)
        return t

    def _restore_base(self, node, ifname, band_name):
        """Band'ni network_build o'rnatgan ASL netem parametrlariga qaytaradi.
        Baza noma'lum bo'lsa (masalan QoS qdisc o'rnatilmagan interfeys):
        delay/loss'ni nolga tushirish + ogohlantirish logi."""
        base = get_base_netem(ifname, band_name)
        if base is None:
            _tc_change(node, ifname, BAND_HANDLES[band_name], "delay 0ms loss 0%")
            self._log_event("restore_base_unknown", node.name, ifname, 0, band=band_name)
            return
        _tc_change(node, ifname, BAND_HANDLES[band_name], base)

    def _restore_bands(self, node, ifname, bands):
        for bname in bands:
            try:
                self._restore_base(node, ifname, bname)
            except Exception:
                pass

    def _loop(self):
        sw_links = [l for l in self.net.links
                     if l.intf1.node.name.startswith("s") and l.intf2.node.name.startswith("s")]
        if not sw_links:
            return
        rng = self._rand()
        while self._running:
            self._stop_evt.wait(rng.randint(8, 30))
            if not self._running:
                break
            link = rng.choice(sw_links)
            event = rng.choice(IMPAIRMENT_EVENTS)
            if rng.random() > event["prob"]:
                continue
            dur = rng.randint(event["dur"][0], event["dur"][1])
            ifnames = ((link.intf1.name, link.intf2.name) if event["name"] == "link_flap"
                       else (link.intf1.name,))
            if not self._claim(*ifnames):
                continue  # bu interfeysda boshqa hodisa hali faol
            try:
                started = self._apply(link, event, dur, ifnames)
            except Exception:
                started = False
            if not started:
                self._release(*ifnames)

    def _apply(self, link, event, dur, ifnames):
        """Hodisani qo'llaydi. Start logi faqat qo'llash muvaffaqiyatli bo'lgandan
        keyin yoziladi (ilgari xato bo'lsa "_end"siz yetim start yozuvi qolardi).
        Muvaffaqiyatli bo'lsa True qaytaradi; xato bo'lsa istisno ko'taradi."""
        intf = link.intf1
        node = intf.node
        src, dst = link.intf1.node.name, link.intf2.node.name
        ename = event["name"]

        if ename == "link_flap":
            locked_cmd(link.intf1.node, f"ip link set {link.intf1.name} down")
            try:
                locked_cmd(link.intf2.node, f"ip link set {link.intf2.name} down")
            except Exception:
                locked_cmd(link.intf1.node, f"ip link set {link.intf1.name} up")
                raise
            self._log_event("link_flap_start", src, dst, dur)

            def restore():
                try:
                    locked_cmd(link.intf1.node, f"ip link set {link.intf1.name} up")
                    locked_cmd(link.intf2.node, f"ip link set {link.intf2.name} up")
                except Exception:
                    pass
                self._log_event("link_flap_end", src, dst, 0)

        elif ename == "packet_reorder":
            # Real paket tartibsizligi — tc netem reorder. Fon-trafik
            # hodisasi: faqat BE bandiga ta'sir qiladi.
            rng = self._rand()
            reorder_pct = rng.randint(5, 25)
            gap = rng.randint(3, 10)
            base_d, base_j, base_l, base_lim = _parse_base_netem(get_base_netem(intf.name, "BE"))
            eff_delay = max(base_d, 1.0)
            _tc_change(node, intf.name, BAND_HANDLES["BE"],
                       _format_netem(eff_delay, base_j, base_l, base_lim, f"reorder {reorder_pct}% gap {gap}"))
            self._log_event("packet_reorder", src, dst, dur,
                            reorder_pct=reorder_pct, gap=gap, bands=["BE"])

            def restore():
                self._restore_bands(node, intf.name, ["BE"])
                self._log_event("packet_reorder_end", src, dst, 0, bands=["BE"])

        elif ename == "buffer_bloat":
            # Buffer bloat — katta queue delay, past loss. Fon-trafik
            # hodisasi: faqat BE bandiga ta'sir qiladi.
            delay_add = self._rand().randint(event["delay"][0], event["delay"][1])
            base_d, base_j, base_l, base_lim = _parse_base_netem(get_base_netem(intf.name, "BE"))
            total_delay = base_d + delay_add
            total_jitter = base_j + delay_add / 4.0
            _tc_change(node, intf.name, BAND_HANDLES["BE"],
                       _format_netem(total_delay, total_jitter, base_l, base_lim, "distribution normal"))
            self._log_event("buffer_bloat", src, dst, dur, delay_add=delay_add, bands=["BE"])

            def restore():
                self._restore_bands(node, intf.name, ["BE"])
                self._log_event("buffer_bloat_end", src, dst, 0, bands=["BE"])

        elif ename == "mtu_blackhole":
            # MTU blackhole — katta paketlar yo'qoladi (band-agnostik,
            # interfeys darajasida). Asl MTU tiklash uchun saqlanadi.
            cur = locked_cmd(node, f"cat /sys/class/net/{intf.name}/mtu 2>/dev/null").strip()
            orig_mtu = int(cur) if cur.isdigit() else 1500
            locked_cmd(node, f"ip link set {intf.name} mtu 576")
            self._log_event("mtu_blackhole", src, dst, dur, mtu=576)

            def restore():
                try:
                    locked_cmd(node, f"ip link set {intf.name} mtu {orig_mtu}")
                except Exception:
                    pass
                self._log_event("mtu_blackhole_end", src, dst, 0)

        elif ename == "duplicate":
            # Paket duplikatsiyasi. Fon-trafik hodisasi: faqat BE bandiga
            # ta'sir qiladi.
            dup_pct = self._rand().randint(1, 10)
            base_d, base_j, base_l, base_lim = _parse_base_netem(get_base_netem(intf.name, "BE"))
            _tc_change(node, intf.name, BAND_HANDLES["BE"],
                       _format_netem(base_d, base_j, base_l, base_lim, f"duplicate {dup_pct}%"))
            self._log_event("duplicate", src, dst, dur, duplicate_pct=dup_pct, bands=["BE"])

            def restore():
                self._restore_bands(node, intf.name, ["BE"])
                self._log_event("duplicate_end", src, dst, 0, bands=["BE"])

        elif ename == "jitter_spike":
            # Kuchli jitter — VoIP/gaming uchun yomon. Fon-trafik
            # hodisasi: faqat BE bandiga ta'sir qiladi.
            rng = self._rand()
            delay_add = rng.randint(event["delay"][0], event["delay"][1])
            jitter = delay_add * rng.uniform(0.5, 1.5)
            corr = rng.randint(20, 50)
            base_d, base_j, base_l, base_lim = _parse_base_netem(get_base_netem(intf.name, "BE"))
            _tc_change(node, intf.name, BAND_HANDLES["BE"],
                       _format_netem(base_d + delay_add, base_j + jitter, base_l, base_lim, f"{corr}%"))
            self._log_event("jitter_spike", src, dst, dur,
                            delay_add=delay_add, jitter=round(jitter, 1), correlation=corr,
                            bands=["BE"])

            def restore():
                self._restore_bands(node, intf.name, ["BE"])
                self._log_event("jitter_spike_end", src, dst, 0, bands=["BE"])

        else:
            # congestion, micro_burst, link_degrade, route_change — barchasi
            # BE bandiga to'liq miqyosda tegadi. congestion/micro_burst
            # qo'shimcha ravishda EF/AF21'ga ham kichikroq (~20-25%)
            # miqyosda "sizib kiradi" — bu haqiqiy link-keng saturationda
            # ham sodir bo'ladi (priority scheduler kamaytiradi, lekin
            # butunlay yo'q qilmaydi). link_degrade/route_change esa shu
            # simulyatorda fon-trafik hodisasi sifatida modellashtirilgan
            # — BE'dan tashqariga chiqmaydi.
            rng = self._rand()
            delay_add = max(0, rng.randint(event["delay"][0], event["delay"][1]))
            loss_add = max(0.0, min(100.0, rng.uniform(event["loss"][0], event["loss"][1])))
            leak = ename in _LEAK_EVENTS
            leak_delay = leak_loss = 0
            if leak:
                leak_factor = rng.uniform(*_LEAK_FACTOR_RANGE)
                leak_delay = int(round(delay_add * leak_factor))
                leak_loss = max(0.0, min(100.0, round(loss_add * leak_factor, 2)))

            base_d, base_j, base_l, base_lim = _parse_base_netem(get_base_netem(intf.name, "BE"))
            be_loss = max(0.0, min(100.0, base_l + loss_add))
            be_args = _format_netem(base_d + delay_add, base_j + delay_add / 3.0, be_loss, base_lim)
            if delay_add > 0 or base_j > 0:
                be_args = _format_netem(base_d + delay_add, base_j + delay_add / 3.0, 0.0, None) + (f" 25% loss {be_loss:.2f}% 25%" if be_loss > 0 else " 25%") + (f" limit {base_lim}" if base_lim else "")
            _tc_change(node, intf.name, BAND_HANDLES["BE"], be_args)
            affected = ["BE"]
            if leak:
                for bname in ("EF", "AF21"):
                    try:
                        bd, bj, bl, blim = _parse_base_netem(get_base_netem(intf.name, bname))
                        l_loss = max(0.0, min(100.0, bl + leak_loss))
                        l_args = _format_netem(bd + leak_delay, bj + leak_delay / 3.0, 0.0, None) + (f" 25% loss {l_loss:.2f}% 25%" if l_loss > 0 else " 25%") + (f" limit {blim}" if blim else "")
                        _tc_change(node, intf.name, BAND_HANDLES[bname], l_args)
                        affected.append(bname)
                    except Exception:
                        pass

            log_extra = {"delay_add": delay_add, "loss_add": round(loss_add, 2)}
            if leak:
                log_extra.update(leak_delay_ms=leak_delay, leak_loss_pct=leak_loss)
            # Faqat haqiqatan o'zgartirilgan bandlar loglanadi.
            self._log_event(ename, src, dst, dur, bands=list(affected), **log_extra)

            def restore():
                self._restore_bands(node, intf.name, affected)
                self._log_event(f"{ename}_end", src, dst, 0, bands=list(affected))

        self._spawn_restore(dur, restore, ifnames)
        return True

    def _log_event(self, event_type, src, dst, dur, **extra):
        entry = {"ts": time.time(), "event": event_type, "link": f"{src}-{dst}", "duration": dur, **extra}
        try:
            with open(self._log, "a") as f:
                f.write(json.dumps(entry) + "\n")
        except OSError:
            pass
