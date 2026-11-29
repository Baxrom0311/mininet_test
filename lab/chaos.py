"""NetLab Network Chaos Engineering va Barqarorlik Sinovi Studiyasi (Chaos Monkey).

Fon rejimida tarmoqda boshqariladigan buzilishlar (fault injection) generatsiyasi:
- link_flapping: Kabellarni har N soniyada uzib/tiklab turadi (OSPF, BGP, STP reconvergence sinovi).
- latency_jitter_surge: To'satdan yuqori kechikish (+100ms) va paket yo'qotilishi (25%) portlashini yuborish.
- split_brain_partition: Tarmoqni ikkita ajralgan orolga bo'lish (VRRP va BGP split-brain).
- random_chaos_storm: Tasodifiy kabellarda to'satdan uzilishlar va bo'g'ilishlar (Chaos Monkey).
- emergency_stop_all(): Barcha faol buzilishlarni darhol to'xtatib, barcha kabellarni UP holatiga qaytarish.
"""

from __future__ import annotations

import copy
import logging
import random
import threading
import time
import uuid
from typing import Any, Dict, List, Optional

logger = logging.getLogger("netlab.chaos")

PRESETS = [
    {
        "id": "link_flapping",
        "name": "Link Flapping (Kabel Tebranishi)",
        "badge": "Reconvergence",
        "icon": "Activity",
        "color": "amber",
        "description": "Tanlangan yoki barcha kabellarni har N soniyada uzib/tiklab turadi. OSPF, BGP va STP protokollarining qayta yaqinlashishini (reconvergence) sinovdan o'tkazadi.",
        "params": {
            "interval_s": 2.5,
            "duration_s": 30.0,
            "link_ids": [],
        },
    },
    {
        "id": "latency_jitter_surge",
        "name": "Latency & Jitter Surge (Kechikish Portlashi)",
        "badge": "Impairment",
        "icon": "Zap",
        "color": "orange",
        "description": "To'satdan yuqori kechikish (+100ms), 25ms jitter va 25% paket yo'qotilishini (packet loss) yuboradi. Real-time ilovalar (VoIP, Video) va TCP oqimlari chidamliligini tekshiradi.",
        "params": {
            "extra_delay_ms": 100.0,
            "jitter_ms": 25.0,
            "loss_percent": 25.0,
            "duration_s": 20.0,
            "link_ids": [],
        },
    },
    {
        "id": "split_brain_partition",
        "name": "Split-Brain Partition (Orollarga Bo'linish)",
        "badge": "Critical",
        "icon": "Scissors",
        "color": "rose",
        "description": "Tarmoqni ikkita ajralgan orolga bo'lib, o'rtadagi bog'lovchi barcha kabellarni uzadi. VRRP (ikkita Master yuzaga kelishi) va BGP split-brain muammolarini simulyatsiya qiladi.",
        "params": {
            "duration_s": 25.0,
            "partition_a": [],
            "partition_b": [],
        },
    },
    {
        "id": "random_chaos_storm",
        "name": "Random Chaos Storm (Chaos Monkey Bo'roni)",
        "badge": "Chaos Monkey",
        "icon": "Flame",
        "color": "red",
        "description": "Tasodifiy kabellar va tugunlarda navbatma-navbat uzilishlar, kechikishlar va paket yo'qotilishlarini fon rejimida generatsiya qiladi. Tizimning umumiy bardoshliligini sinaydi.",
        "params": {
            "interval_s": 3.0,
            "duration_s": 30.0,
            "intensity": "medium",
        },
    },
]


def _parse_delay_ms(delay_val: Any) -> float:
    """Delay qiymatini ms float ko'rinishida chiqaradi ('10ms', '100us', 10)."""
    if delay_val is None:
        return 1.0
    if isinstance(delay_val, (int, float)):
        return float(delay_val)
    s = str(delay_val).strip().lower()
    if s.endswith("ms"):
        return float(s[:-2] or 1.0)
    if s.endswith("s"):
        return float(s[:-1] or 1.0) * 1000.0
    if s.endswith("us"):
        return float(s[:-2] or 1000.0) / 1000.0
    try:
        return float(s)
    except ValueError:
        return 1.0


class ChaosManager:
    """Tarmoqda fon rejimida boshqariladigan buzilishlar (Chaos Engineering) dvigateli."""

    def __init__(self, driver: Any = None, bus: Any = None):
        self.driver = driver
        self.bus = bus
        self._lock = threading.RLock()
        self._active_jobs: Dict[str, Dict[str, Any]] = {}
        self._original_links: Dict[str, Dict[str, Any]] = {}
        self._events: List[Dict[str, Any]] = []
        self._max_events: int = 500

    def set_driver(self, driver: Any):
        with self._lock:
            self.driver = driver

    def set_bus(self, bus: Any):
        with self._lock:
            self.bus = bus

    def get_presets(self) -> List[Dict[str, Any]]:
        """Mavjud tayyor buzilish ssenariylari ro'yxati."""
        return copy.deepcopy(PRESETS)

    def _log_event(self, event_type: str, severity: str, target: str, message: str) -> Dict[str, Any]:
        ev = {
            "id": f"ev-{uuid.uuid4().hex[:8]}",
            "timestamp": time.time(),
            "type": event_type,
            "severity": severity,  # "info", "warn", "error", "ok"
            "target": target,
            "message": message,
        }
        with self._lock:
            self._events.append(ev)
            if len(self._events) > self._max_events:
                self._events.pop(0)

        if self.bus:
            try:
                self.bus.publish({
                    "type": "chaos_event",
                    "event": ev,
                    "active_count": len(self._active_jobs),
                })
            except Exception as e:
                logger.debug("Event bus publish xatolik: %s", e)
        return ev

    def _get_project_links(self) -> Dict[str, Dict[str, Any]]:
        if not self.driver or not getattr(self.driver, "project", None):
            return {}
        return self.driver.project.get("links") or {}

    def _get_project_devices(self) -> Dict[str, Dict[str, Any]]:
        if not self.driver or not getattr(self.driver, "project", None):
            return {}
        return self.driver.project.get("devices") or {}

    def _save_link_state(self, lid: str):
        """Kabelning dastlabki holatini keshlab oladi."""
        links = self._get_project_links()
        l = links.get(lid)
        if l and lid not in self._original_links:
            self._original_links[lid] = {
                "up": l.get("up", True),
                "params": copy.deepcopy(l.get("params") or {}),
            }

    def _restore_link(self, lid: str):
        """Kabelni saqlangan asl holatiga qaytaradi."""
        if not self.driver:
            return
        orig = self._original_links.pop(lid, None)
        links = self._get_project_links()
        if lid in links:
            up = orig["up"] if orig else True
            params = orig["params"] if orig else None
            try:
                self.driver.update_link(lid, params=params, up=up)
            except Exception as e:
                logger.warning("Kabel %s ni tiklashda xatolik: %s", lid, e)

    def status(self) -> Dict[str, Any]:
        """Joriy xaos holati, faol buzilishlar va voqealar tarixi."""
        with self._lock:
            now = time.time()
            active_list = []
            affected_links = set()

            for jid, job in list(self._active_jobs.items()):
                elapsed = round(now - job["started_at"], 1)
                for l in job.get("targets", []):
                    affected_links.add(l)
                active_list.append({
                    "id": jid,
                    "type": job["type"],
                    "name": job["name"],
                    "targets": job["targets"],
                    "started_at": job["started_at"],
                    "duration_s": job["duration_s"],
                    "elapsed_s": elapsed,
                    "params": job.get("params", {}),
                    "is_running": job["thread"].is_alive() if job.get("thread") else False,
                })

            # Oxirgi 100 ta voqea (eng yangisi oldinda)
            recent_events = list(reversed(self._events[-100:]))

            return {
                "active": len(active_list) > 0,
                "active_count": len(active_list),
                "active_jobs": active_list,
                "affected_links": sorted(list(affected_links)),
                "events_count": len(self._events),
                "events": recent_events,
            }

    def start_preset(self, preset_id: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """Tanlangan preset bo'yicha buzilishni ishga tushiradi."""
        params = params or {}
        if preset_id == "link_flapping":
            return self.link_flapping(
                link_ids=params.get("link_ids"),
                interval_s=float(params.get("interval_s", 2.5)),
                duration_s=float(params.get("duration_s", 30.0)),
            )
        elif preset_id == "latency_jitter_surge":
            return self.latency_jitter_surge(
                link_ids=params.get("link_ids"),
                extra_delay_ms=float(params.get("extra_delay_ms", 100.0)),
                jitter_ms=float(params.get("jitter_ms", 25.0)),
                loss_percent=float(params.get("loss_percent", 25.0)),
                duration_s=float(params.get("duration_s", 20.0)),
            )
        elif preset_id == "split_brain_partition":
            return self.split_brain_partition(
                partition_a=params.get("partition_a"),
                partition_b=params.get("partition_b"),
                duration_s=float(params.get("duration_s", 25.0)),
            )
        elif preset_id == "random_chaos_storm":
            return self.random_chaos_storm(
                interval_s=float(params.get("interval_s", 3.0)),
                duration_s=float(params.get("duration_s", 30.0)),
                intensity=str(params.get("intensity", "medium")),
            )
        else:
            raise ValueError(f"Noma'lum xaos ssenariysi: {preset_id}")

    # ─────────────────────────────────────────────────────────────
    # 1. LINK FLAPPING
    # ─────────────────────────────────────────────────────────────
    def link_flapping(
        self,
        link_ids: Optional[List[str]] = None,
        interval_s: float = 2.5,
        duration_s: float = 30.0,
    ) -> Dict[str, Any]:
        """Tanlangan kabellarni har interval_s soniyada uzib/ulab turadi."""
        if not 0.01 <= float(interval_s) <= 3600:
            raise ValueError("interval_s 0.01..3600 soniya oralig'ida bo'lishi kerak")
        if not 0 <= float(duration_s) <= 86400:
            raise ValueError("duration_s 0..86400 soniya oralig'ida bo'lishi kerak")
        all_links = self._get_project_links()
        if not all_links:
            raise ValueError("Loyihada kabellar mavjud emas! Avval topologiyani yarating yoki ishga tushiring.")

        targets = [lid for lid in (link_ids or []) if lid in all_links]
        if not targets:
            # Agar tanlanmagan bo'lsa, birinchi yoki tasodifiy 2 ta kabelni olamiz
            targets = list(all_links.keys())[:2]

        job_id = f"chaos-flap-{uuid.uuid4().hex[:6]}"
        stop_event = threading.Event()

        with self._lock:
            for lid in targets:
                self._save_link_state(lid)

        self._log_event(
            event_type="link_flapping_start",
            severity="warn",
            target=", ".join(targets),
            message=f"Link Flapping boshlandi: kabellar [{', '.join(targets)}] har {interval_s}s da tebranadi ({duration_s}s davomida)",
        )

        def _worker():
            start_t = time.time()
            is_down = False
            try:
                while not stop_event.is_set():
                    if duration_s > 0 and (time.time() - start_t) >= duration_s:
                        break

                    is_down = not is_down
                    state_str = "DOWN (Uzildi)" if is_down else "UP (Ulandi)"
                    sev = "error" if is_down else "info"

                    for lid in targets:
                        if stop_event.is_set():
                            break
                        try:
                            if self.driver:
                                self.driver.update_link(lid, up=not is_down)
                        except Exception as ex:
                            logger.error("Flapping update_link xatosi (%s): %s", lid, ex)

                    self._log_event(
                        event_type="link_flap_toggle",
                        severity=sev,
                        target=", ".join(targets),
                        message=f"Kabellar {state_str} holatiga o'tkazildi (Reconvergence sinovi)",
                    )

                    # Interval davomida kutish (stop_event orqali erta uyg'onish mumkin)
                    stop_event.wait(interval_s)
            finally:
                # Tugaganda kabellarni asl holatiga tiklash
                for lid in targets:
                    self._restore_link(lid)
                with self._lock:
                    self._active_jobs.pop(job_id, None)
                self._log_event(
                    event_type="link_flapping_stop",
                    severity="ok",
                    target=", ".join(targets),
                    message=f"Link Flapping to'xtatildi, kabellar [{', '.join(targets)}] UP holatiga qaytarildi",
                )

        t = threading.Thread(target=_worker, name=f"chaos-{job_id}", daemon=True)
        job_info = {
            "id": job_id,
            "type": "link_flapping",
            "name": "Link Flapping (OSPF/BGP Reconvergence)",
            "targets": targets,
            "started_at": time.time(),
            "duration_s": duration_s,
            "params": {"interval_s": interval_s, "duration_s": duration_s, "link_ids": targets},
            "stop_event": stop_event,
            "thread": t,
        }
        with self._lock:
            self._active_jobs[job_id] = job_info
        t.start()

        return {"ok": True, "job_id": job_id, "targets": targets, "status": self.status()}

    # ─────────────────────────────────────────────────────────────
    # 2. LATENCY & JITTER SURGE
    # ─────────────────────────────────────────────────────────────
    def latency_jitter_surge(
        self,
        link_ids: Optional[List[str]] = None,
        extra_delay_ms: float = 100.0,
        jitter_ms: float = 25.0,
        loss_percent: float = 25.0,
        duration_s: float = 20.0,
    ) -> Dict[str, Any]:
        """To'satdan yuqori kechikish (+100ms) va paket yo'qotilishi (25%) portlashini yuborish."""
        all_links = self._get_project_links()
        if not all_links:
            raise ValueError("Loyihada kabellar mavjud emas! Avval topologiyani yarating yoki ishga tushiring.")

        targets = [lid for lid in (link_ids or []) if lid in all_links]
        if not targets:
            targets = list(all_links.keys())

        job_id = f"chaos-surge-{uuid.uuid4().hex[:6]}"
        stop_event = threading.Event()

        with self._lock:
            for lid in targets:
                self._save_link_state(lid)

        self._log_event(
            event_type="latency_surge_start",
            severity="warn",
            target=", ".join(targets),
            message=f"Latency & Jitter Surge boshlandi: +{extra_delay_ms}ms kechikish, {jitter_ms}ms jitter, {loss_percent}% loss ({duration_s}s davomida)",
        )

        def _worker():
            try:
                # Yangi yomonlashgan parametrlarni o'rnatish
                for lid in targets:
                    if stop_event.is_set():
                        break
                    l = all_links.get(lid, {})
                    cur_p = l.get("params") or {}
                    base_delay = _parse_delay_ms(cur_p.get("delay"))
                    new_delay = f"{round(base_delay + extra_delay_ms, 1)}ms"
                    new_jitter = f"{round(jitter_ms, 1)}ms"
                    new_loss = min(100.0, float(cur_p.get("loss") or 0.0) + loss_percent)

                    p = copy.deepcopy(cur_p)
                    p["delay"] = new_delay
                    p["jitter"] = new_jitter
                    p["loss"] = new_loss

                    try:
                        if self.driver:
                            self.driver.update_link(lid, params=p)
                    except Exception as ex:
                        logger.error("Surge update_link xatosi (%s): %s", lid, ex)

                self._log_event(
                    event_type="latency_surge_applied",
                    severity="error",
                    target=", ".join(targets),
                    message=f"Buzilishlar faol: tarmoqda o'rtacha kechikish +{extra_delay_ms}ms, yo'qotish {loss_percent}% ga oshirildi",
                )

                # Belgilangan muddat davomida kutish
                stop_event.wait(duration_s)
            finally:
                for lid in targets:
                    self._restore_link(lid)
                with self._lock:
                    self._active_jobs.pop(job_id, None)
                self._log_event(
                    event_type="latency_surge_stop",
                    severity="ok",
                    target=", ".join(targets),
                    message=f"Latency Surge tugadi, parametrlar asl holatiga tiklandi",
                )

        t = threading.Thread(target=_worker, name=f"chaos-{job_id}", daemon=True)
        job_info = {
            "id": job_id,
            "type": "latency_jitter_surge",
            "name": "Latency & Jitter Surge (+100ms, 25% Loss)",
            "targets": targets,
            "started_at": time.time(),
            "duration_s": duration_s,
            "params": {
                "extra_delay_ms": extra_delay_ms,
                "jitter_ms": jitter_ms,
                "loss_percent": loss_percent,
                "duration_s": duration_s,
                "link_ids": targets,
            },
            "stop_event": stop_event,
            "thread": t,
        }
        with self._lock:
            self._active_jobs[job_id] = job_info
        t.start()

        return {"ok": True, "job_id": job_id, "targets": targets, "status": self.status()}

    # ─────────────────────────────────────────────────────────────
    # 3. SPLIT-BRAIN PARTITION
    # ─────────────────────────────────────────────────────────────
    def split_brain_partition(
        self,
        partition_a: Optional[List[str]] = None,
        partition_b: Optional[List[str]] = None,
        duration_s: float = 25.0,
    ) -> Dict[str, Any]:
        """Tarmoqni ikkita ajralgan orolga bo'lish (VRRP va BGP split-brain)."""
        all_links = self._get_project_links()
        all_devices = self._get_project_devices()
        dev_names = sorted(list(all_devices.keys()))

        if len(dev_names) < 2 or not all_links:
            raise ValueError("Split-Brain uchun kamida 2 ta qurilma va kabellar talab qilinadi!")

        # Agar qismlar ko'rsatilmagan bo'lsa, qurilmalarni teng ikkiga bo'lamiz
        if not partition_a or not partition_b:
            mid = max(1, len(dev_names) // 2)
            part_a = set(dev_names[:mid])
            part_b = set(dev_names[mid:])
        else:
            part_a = set(partition_a)
            part_b = set(partition_b)

        # A va B orollari orasidagi barcha chegaraviy kabellarni topamiz
        border_links = []
        for lid, l in all_links.items():
            a_dev = (l.get("a") or {}).get("dev")
            b_dev = (l.get("b") or {}).get("dev")
            if (a_dev in part_a and b_dev in part_b) or (a_dev in part_b and b_dev in part_a):
                border_links.append(lid)

        if not border_links:
            # Agar to'g'ridan-to'g'ri chegara kabeli bo'lmasa, tasodifiy birinchi kabelni orollar orasidagi ajratuvchi deb olamiz
            border_links = [list(all_links.keys())[0]]

        job_id = f"chaos-split-{uuid.uuid4().hex[:6]}"
        stop_event = threading.Event()

        with self._lock:
            for lid in border_links:
                self._save_link_state(lid)

        self._log_event(
            event_type="split_brain_start",
            severity="error",
            target=", ".join(border_links),
            message=(
                f"Split-Brain tarmoq bo'linishi: Orol A [{', '.join(sorted(part_a))}], "
                f"Orol B [{', '.join(sorted(part_b))}]. Chegara kabellari [{', '.join(border_links)}] uzilmoqda!"
            ),
        )

        def _worker():
            try:
                # Chegara kabellarini uzish
                for lid in border_links:
                    if stop_event.is_set():
                        break
                    try:
                        if self.driver:
                            self.driver.update_link(lid, up=False)
                    except Exception as ex:
                        logger.error("Split-brain update_link xatosi (%s): %s", lid, ex)

                self._log_event(
                    event_type="split_brain_active",
                    severity="error",
                    target=", ".join(border_links),
                    message="Tarmoq ikkita orolga bo'lindi! VRRP da Dual Master va BGP marshrutlar bo'linishi kutilmoqda",
                )

                stop_event.wait(duration_s)
            finally:
                for lid in border_links:
                    self._restore_link(lid)
                with self._lock:
                    self._active_jobs.pop(job_id, None)
                self._log_event(
                    event_type="split_brain_stop",
                    severity="ok",
                    target=", ".join(border_links),
                    message="Tarmoq orollari birlashtirildi, chegara kabellari tiklandi",
                )

        t = threading.Thread(target=_worker, name=f"chaos-{job_id}", daemon=True)
        job_info = {
            "id": job_id,
            "type": "split_brain_partition",
            "name": "Split-Brain Network Partition",
            "targets": border_links,
            "started_at": time.time(),
            "duration_s": duration_s,
            "params": {
                "partition_a": list(part_a),
                "partition_b": list(part_b),
                "duration_s": duration_s,
                "border_links": border_links,
            },
            "stop_event": stop_event,
            "thread": t,
        }
        with self._lock:
            self._active_jobs[job_id] = job_info
        t.start()

        return {"ok": True, "job_id": job_id, "targets": border_links, "status": self.status()}

    # ─────────────────────────────────────────────────────────────
    # 4. RANDOM CHAOS STORM (CHAOS MONKEY)
    # ─────────────────────────────────────────────────────────────
    def random_chaos_storm(
        self,
        interval_s: float = 3.0,
        duration_s: float = 30.0,
        intensity: str = "medium",
    ) -> Dict[str, Any]:
        """Tasodifiy kabellar va tugunlarda navbatma-navbat uzilishlar generatsiya qilish."""
        all_links = self._get_project_links()
        if not all_links:
            raise ValueError("Loyihada kabellar mavjud emas! Avval topologiyani yarating yoki ishga tushiring.")

        all_lids = list(all_links.keys())
        job_id = f"chaos-storm-{uuid.uuid4().hex[:6]}"
        stop_event = threading.Event()

        with self._lock:
            for lid in all_lids:
                self._save_link_state(lid)

        self._log_event(
            event_type="chaos_storm_start",
            severity="error",
            target="all",
            message=f"Chaos Monkey Storm boshlandi: intensivlik='{intensity}', interval={interval_s}s, davomiyligi={duration_s}s",
        )

        def _worker():
            start_t = time.time()
            currently_disabled = set()
            try:
                while not stop_event.is_set():
                    if duration_s > 0 and (time.time() - start_t) >= duration_s:
                        break

                    # Avvalgi buzilgan kabellardan birortasini tiklash
                    if currently_disabled:
                        recover_lid = currently_disabled.pop()
                        self._restore_link(recover_lid)
                        self._log_event(
                            event_type="chaos_storm_heal",
                            severity="info",
                            target=recover_lid,
                            message=f"Chaos Monkey: kabel {recover_lid} qayta tiklandi",
                        )

                    # Yangi tasodifiy kabelni buzish
                    target_lid = random.choice(all_lids)
                    action = random.choice(["down", "choke", "jitter"])

                    if action == "down":
                        try:
                            if self.driver:
                                self.driver.update_link(target_lid, up=False)
                            currently_disabled.add(target_lid)
                            self._log_event(
                                event_type="chaos_storm_strike",
                                severity="error",
                                target=target_lid,
                                message=f"Chaos Monkey zarbasi: kabel {target_lid} DOWN qilindi",
                            )
                        except Exception as ex:
                            logger.error("Chaos storm update_link xatosi: %s", ex)
                    elif action == "choke":
                        try:
                            if self.driver:
                                self.driver.update_link(target_lid, params={"rate": "100kbit", "loss": 30.0})
                            currently_disabled.add(target_lid)
                            self._log_event(
                                event_type="chaos_storm_strike",
                                severity="warn",
                                target=target_lid,
                                message=f"Chaos Monkey: kabel {target_lid} ga 100kbit bo'g'ilish va 30% yo'qotish yuklandi",
                            )
                        except Exception as ex:
                            logger.error("Chaos storm choke xatosi: %s", ex)
                    else:
                        try:
                            if self.driver:
                                self.driver.update_link(target_lid, params={"delay": "120ms", "jitter": "40ms"})
                            currently_disabled.add(target_lid)
                            self._log_event(
                                event_type="chaos_storm_strike",
                                severity="warn",
                                target=target_lid,
                                message=f"Chaos Monkey: kabel {target_lid} ga +120ms kechikish yuklandi",
                            )
                        except Exception as ex:
                            logger.error("Chaos storm delay xatosi: %s", ex)

                    stop_event.wait(interval_s)
            finally:
                for lid in all_lids:
                    self._restore_link(lid)
                with self._lock:
                    self._active_jobs.pop(job_id, None)
                self._log_event(
                    event_type="chaos_storm_stop",
                    severity="ok",
                    target="all",
                    message="Chaos Monkey bo'roni yakunlandi, barcha kabellar barqarorlashtirildi",
                )

        t = threading.Thread(target=_worker, name=f"chaos-{job_id}", daemon=True)
        job_info = {
            "id": job_id,
            "type": "random_chaos_storm",
            "name": "Chaos Monkey Random Storm",
            "targets": all_lids,
            "started_at": time.time(),
            "duration_s": duration_s,
            "params": {"interval_s": interval_s, "duration_s": duration_s, "intensity": intensity},
            "stop_event": stop_event,
            "thread": t,
        }
        with self._lock:
            self._active_jobs[job_id] = job_info
        t.start()

        return {"ok": True, "job_id": job_id, "targets": all_lids, "status": self.status()}

    # ─────────────────────────────────────────────────────────────
    # TO'XTATISH VA EMERGENCY STOP
    # ─────────────────────────────────────────────────────────────
    def stop_job(self, job_id: str) -> Dict[str, Any]:
        """Muayyan xaos ishini to'xtatadi."""
        with self._lock:
            job = self._active_jobs.get(job_id)
            if not job:
                return {"ok": False, "error": f"Ish topilmadi: {job_id}", "status": self.status()}

            job["stop_event"].set()

        # Thread tugashini kutish
        thread = job.get("thread")
        if thread and thread.is_alive():
            thread.join(timeout=1.5)

        for lid in job.get("targets", []):
            self._restore_link(lid)

        with self._lock:
            self._active_jobs.pop(job_id, None)

        self._log_event(
            event_type="job_stopped",
            severity="info",
            target=job_id,
            message=f"Xaos amali ({job.get('name')}) to'xtatildi",
        )
        return {"ok": True, "stopped_job": job_id, "status": self.status()}

    def emergency_stop_all(self) -> Dict[str, Any]:
        """Barcha faol buzilishlarni darhol to'xtatib, barcha kabellarni UP holatiga qaytarish."""
        stopped_count = 0
        with self._lock:
            jobs_to_stop = list(self._active_jobs.values())
            for job in jobs_to_stop:
                job["stop_event"].set()
                stopped_count += 1

        # Threadlarni tezkor join qilish
        for job in jobs_to_stop:
            t = job.get("thread")
            if t and t.is_alive():
                t.join(timeout=0.8)

        # Barcha keshdagi yoki loyihadagi kabellarni 100% UP holatiga qaytarish
        all_links = self._get_project_links()
        restored_links = []
        for lid in list(all_links.keys()):
            orig = self._original_links.pop(lid, None)
            params = orig["params"] if orig else None
            try:
                if self.driver:
                    self.driver.update_link(lid, params=params, up=True)
                restored_links.append(lid)
            except Exception as e:
                logger.error("Emergency stop: kabel %s ni tiklashda xato: %s", lid, e)

        with self._lock:
            self._active_jobs.clear()
            self._original_links.clear()

        ev = self._log_event(
            event_type="emergency_stop",
            severity="ok",
            target="network",
            message=f"EMERGENCY STOP: Barcha faol xaos jarayonlari to'xtatildi! {len(restored_links)} ta kabel UP holatiga keltirildi.",
        )

        return {
            "ok": True,
            "stopped_count": stopped_count,
            "restored_links_count": len(restored_links),
            "restored_links": restored_links,
            "status": self.status(),
            "event": ev,
        }
