"""Unit tests for Network Topology Auto-Layout and Force-Directed Physics Engine.

Test qamrovi:
1. `hierarchical_layout`:
   - 3-tier enterprise topologiyasi (Core/Router -> Leaf/Dist -> Host/Access)
   - Barcha 4 yo'nalish: 'TB', 'BT', 'LR', 'RL'
   - Spine-Leaf (Clos) datacenter topologiyasi
   - Chegara holatlar: bo'sh loyiha, bitta qurilma, ajralgan (isolated) tugunlar
2. `force_directed_layout`:
   - Fruchterman-Reingold fizika simulyatsiyasi
   - Itarishish va tortilish kuchlari dinamikasi
   - Kanvas chegaralaridan (width, height, pad) chiqmaslik kafolati
   - To'qnashuvlarni (overlap) bartaraf etish
3. `circular_layout`:
   - Halqa (ring) topologiyasini aylana bo'ylab tekis va ketma-ket joylashtirish
   - Radiusga moslik (radius masofasi tekshiruvi)
   - Chegara holatlar
4. `apply_layout`:
   - Turli koordinata formatlari (tuple, list, dict)
   - Konfiguratsiya va boshqa maydonlar daxlsizligi
   - Mavjud bo'lmagan qurilmalarni xavfsiz chetlab o'tish
5. FastAPI REST API (`/api/net/layout/apply` va `/api/net/layout/calculate`):
   - Starlette TestClient orqali barcha yo'llarni tekshirish
   - Xato va validatsiya holatlari
"""

import math
import unittest
from starlette.testclient import TestClient

from lab.layout import (
    apply_layout,
    circular_layout,
    force_directed_layout,
    hierarchical_layout,
)
from lab.model import empty_project
from lab.server import create_app


def make_enterprise_project():
    """3-bosqichli korporativ tarmoq loyihasi: Core -> Dist -> Access -> Hosts."""
    p = empty_project("enterprise")
    p["devices"] = {
        "core1": {"id": 1, "type": "router", "x": 0, "y": 0, "config": {"hostname": "core1"}},
        "dist1": {"id": 2, "type": "switch", "x": 0, "y": 0},
        "dist2": {"id": 3, "type": "switch", "x": 0, "y": 0},
        "sw_access": {"id": 4, "type": "switch", "x": 0, "y": 0},
        "pc1": {"id": 5, "type": "host", "x": 0, "y": 0},
        "pc2": {"id": 6, "type": "host", "x": 0, "y": 0},
        "srv1": {"id": 7, "type": "server", "x": 0, "y": 0},
    }
    p["links"] = {
        "l1": {"a": {"dev": "core1", "port": 1}, "b": {"dev": "dist1", "port": 1}},
        "l2": {"a": {"dev": "core1", "port": 2}, "b": {"dev": "dist2", "port": 1}},
        "l3": {"a": {"dev": "dist1", "port": 2}, "b": {"dev": "sw_access", "port": 1}},
        "l4": {"a": {"dev": "sw_access", "port": 2}, "b": {"dev": "pc1", "port": 1}},
        "l5": {"a": {"dev": "sw_access", "port": 3}, "b": {"dev": "pc2", "port": 1}},
        "l6": {"a": {"dev": "dist2", "port": 2}, "b": {"dev": "srv1", "port": 1}},
    }
    return p


def make_spine_leaf_project():
    """Spine-Leaf Clos ma'lumotlar markazi topologiyasi: 2 Spine, 2 Leaf, 4 Host."""
    p = empty_project("spine_leaf")
    p["devices"] = {
        "spine1": {"id": 1, "type": "switch", "x": 0, "y": 0},
        "spine2": {"id": 2, "type": "switch", "x": 0, "y": 0},
        "leaf1": {"id": 3, "type": "switch", "x": 0, "y": 0},
        "leaf2": {"id": 4, "type": "switch", "x": 0, "y": 0},
        "host1": {"id": 5, "type": "host", "x": 0, "y": 0},
        "host2": {"id": 6, "type": "host", "x": 0, "y": 0},
        "host3": {"id": 7, "type": "host", "x": 0, "y": 0},
        "host4": {"id": 8, "type": "host", "x": 0, "y": 0},
    }
    p["links"] = {
        "l1": {"a": {"dev": "spine1"}, "b": {"dev": "leaf1"}},
        "l2": {"a": {"dev": "spine1"}, "b": {"dev": "leaf2"}},
        "l3": {"a": {"dev": "spine2"}, "b": {"dev": "leaf1"}},
        "l4": {"a": {"dev": "spine2"}, "b": {"dev": "leaf2"}},
        "l5": {"a": {"dev": "leaf1"}, "b": {"dev": "host1"}},
        "l6": {"a": {"dev": "leaf1"}, "b": {"dev": "host2"}},
        "l7": {"a": {"dev": "leaf2"}, "b": {"dev": "host3"}},
        "l8": {"a": {"dev": "leaf2"}, "b": {"dev": "host4"}},
    }
    return p


def make_ring_project():
    """6 ta routerdan iborat halqa (ring) tarmog'i."""
    p = empty_project("ring_net")
    routers = [f"r{i}" for i in range(1, 7)]
    p["devices"] = {r: {"id": idx + 1, "type": "router", "x": 0, "y": 0} for idx, r in enumerate(routers)}
    p["links"] = {}
    for i in range(len(routers)):
        next_i = (i + 1) % len(routers)
        p["links"][f"l{i+1}"] = {"a": {"dev": routers[i]}, "b": {"dev": routers[next_i]}}
    return p


# ─────────────────────────────────────────────────────────────────────────────
class TestTopologyLayout(unittest.TestCase):
    def setUp(self):
        self.client = TestClient(create_app("demo"))

    # 1. HIERARCHICAL LAYOUT TESTS
    # ─────────────────────────────────────────────────────────────────────────────

    def test_hierarchical_layout_empty(self):
        """Bo'sh loyiha uchun bo'sh lug'at qaytishi kerak."""
        p = empty_project("empty")
        res = hierarchical_layout(p)
        assert res == {}


    def test_hierarchical_layout_single_node(self):
        """Yagona tugun mavjud bo'lganda to'g'ri koordinata qaytishi."""
        p = empty_project("single")
        p["devices"]["pc1"] = {"id": 1, "type": "host", "x": 0, "y": 0}
        res = hierarchical_layout(p)
        assert "pc1" in res
        assert isinstance(res["pc1"], tuple)
        assert len(res["pc1"]) == 2


    def test_hierarchical_layout_tb_direction(self):
        enterprise_project = make_enterprise_project()
        """Top-to-Bottom: Core yuqorida (kichik Y), Hostlar pastda (katta Y)."""
        coords = hierarchical_layout(enterprise_project, direction="TB")
        assert len(coords) == len(enterprise_project["devices"])

        core_y = coords["core1"][1]
        dist1_y = coords["dist1"][1]
        sw_access_y = coords["sw_access"][1]
        pc1_y = coords["pc1"][1]

        # Core har doim Switchlardan, Switchlar esa Hostlardan yuqorida bo'ladi
        assert core_y < dist1_y
        assert dist1_y <= sw_access_y
        assert sw_access_y < pc1_y


    def test_hierarchical_layout_bt_direction(self):
        enterprise_project = make_enterprise_project()
        """Bottom-to-Top: Core pastda (katta Y), Hostlar yuqorida (kichik Y)."""
        coords = hierarchical_layout(enterprise_project, direction="BT")
        assert coords["core1"][1] > coords["pc1"][1]


    def test_hierarchical_layout_lr_direction(self):
        enterprise_project = make_enterprise_project()
        """Left-to-Right: Core chapda (kichik X), Hostlar o'ngda (katta X)."""
        coords = hierarchical_layout(enterprise_project, direction="LR")
        assert coords["core1"][0] < coords["pc1"][0]
        assert coords["dist1"][0] < coords["pc1"][0]


    def test_hierarchical_layout_rl_direction(self):
        enterprise_project = make_enterprise_project()
        """Right-to-Left: Core o'ngda (katta X), Hostlar chapda (kichik X)."""
        coords = hierarchical_layout(enterprise_project, direction="RL")
        assert coords["core1"][0] > coords["pc1"][0]


    def test_hierarchical_layout_spine_leaf(self):
        spine_leaf_project = make_spine_leaf_project()
        """Spine-Leaf qatlamlari to'g'ri ajratilishi."""
        coords = hierarchical_layout(spine_leaf_project, direction="TB")
        # Spine tugunlari bir xil Y balandlikda bo'lishi kerak
        assert coords["spine1"][1] == coords["spine2"][1]
        # Leaf tugunlari Spinedan pastda va bir xil Y da
        assert coords["leaf1"][1] == coords["leaf2"][1]
        assert coords["leaf1"][1] > coords["spine1"][1]
        # Hostlar eng pastda
        assert coords["host1"][1] > coords["leaf1"][1]
        assert coords["host1"][1] == coords["host2"][1] == coords["host3"][1] == coords["host4"][1]


    def test_hierarchical_no_overlapping_nodes(self):
        spine_leaf_project = make_spine_leaf_project()
        """Hech qaysi ikki tugun ustma-ust tushmasligi kerak."""
        coords = hierarchical_layout(spine_leaf_project)
        unique_positions = set(coords.values())
        assert len(unique_positions) == len(coords)


    # ─────────────────────────────────────────────────────────────────────────────
    # 2. FORCE-DIRECTED LAYOUT TESTS
    # ─────────────────────────────────────────────────────────────────────────────

    def test_force_directed_layout_empty(self):
        p = empty_project("empty")
        res = force_directed_layout(p)
        assert res == {}


    def test_force_directed_layout_single_node(self):
        p = empty_project("single")
        p["devices"]["s1"] = {"id": 1, "type": "switch", "x": 0, "y": 0}
        res = force_directed_layout(p, width=1000, height=800)
        assert res["s1"] == (500, 400)


    def test_force_directed_bounds_confinement(self):
        spine_leaf_project = make_spine_leaf_project()
        """Barcha tugunlar berilgan kenglik va balandlik chegaralari ichida qolishi kerak."""
        w, h = 1200, 800
        pad = 80
        coords = force_directed_layout(spine_leaf_project, iterations=100, width=w, height=h)

        for name, (x, y) in coords.items():
            assert pad - 30 <= x <= w - pad + 30, f"{name} X={x} chegaradan tashqarida"
            assert pad - 30 <= y <= h - pad + 30, f"{name} Y={y} chegaradan tashqarida"


    def test_force_directed_repels_overlapping(self):
        """Barcha tugunlar dastlab (0, 0) da bo'lsa ham, itarishish orqali tarqalishi kerak."""
        p = empty_project("overlapping")
        for i in range(1, 5):
            p["devices"][f"n{i}"] = {"id": i, "type": "host", "x": 0, "y": 0}
        p["links"] = {
            "l1": {"a": {"dev": "n1"}, "b": {"dev": "n2"}},
            "l2": {"a": {"dev": "n2"}, "b": {"dev": "n3"}},
            "l3": {"a": {"dev": "n3"}, "b": {"dev": "n4"}},
        }
        coords = force_directed_layout(p, iterations=80)
        unique_positions = set(coords.values())
        assert len(unique_positions) == 4, "Tugunlar ustma-ust qolib ketmasligi kerak"


    # ─────────────────────────────────────────────────────────────────────────────
    # 3. CIRCULAR LAYOUT TESTS
    # ─────────────────────────────────────────────────────────────────────────────

    def test_circular_layout_empty(self):
        p = empty_project("empty")
        res = circular_layout(p)
        assert res == {}


    def test_circular_layout_single_node(self):
        p = empty_project("single")
        p["devices"]["r1"] = {"id": 1, "type": "router", "x": 0, "y": 0}
        res = circular_layout(p, radius=200)
        assert "r1" in res
        assert isinstance(res["r1"], tuple)


    def test_circular_layout_ring_geometry(self):
        ring_project = make_ring_project()
        """Halqa tugunlari markaz atrofida belgilangan radiusda doira bo'ylab joylashishi kerak."""
        radius = 300
        coords = circular_layout(ring_project, radius=radius)
        assert len(coords) == 6

        # Markazni hisoblash
        xs = [c[0] for c in coords.values()]
        ys = [c[1] for c in coords.values()]
        cx = (min(xs) + max(xs)) / 2.0
        cy = (min(ys) + max(ys)) / 2.0

        # Har bir tugunning markazgacha bo'lgan masofasi ~ radius bo'lishi kerak
        for name, (x, y) in coords.items():
            dist = math.sqrt((x - cx) ** 2 + (y - cy) ** 2)
            assert abs(dist - radius) <= 3.0, f"{name} masofasi {dist} berilgan radius {radius} dan farq qiladi"


    def test_circular_layout_unique_positions(self):
        ring_project = make_ring_project()
        """Doirada hech qaysi ikki tugun ustma-ust tushmasligi kerak."""
        coords = circular_layout(ring_project, radius=250)
        assert len(set(coords.values())) == len(coords)


    # ─────────────────────────────────────────────────────────────────────────────
    # 4. APPLY LAYOUT TESTS
    # ─────────────────────────────────────────────────────────────────────────────

    def test_apply_layout_tuples(self):
        enterprise_project = make_enterprise_project()
        """apply_layout tuple formatidagi yangi koordinatalarni to'g'ri o'rnatishi kerak."""
        new_coords = {
            "core1": (100, 200),
            "dist1": (300, 400),
        }
        updated = apply_layout(enterprise_project, new_coords)

        # Yangi koordinatalar yangilangan loyihada mavjud
        assert updated["devices"]["core1"]["x"] == 100
        assert updated["devices"]["core1"]["y"] == 200
        assert updated["devices"]["dist1"]["x"] == 300
        assert updated["devices"]["dist1"]["y"] == 400

        # O'zgartirilmagan qurilma koordinatasi saqlanadi
        assert updated["devices"]["pc1"]["x"] == 0

        # Asl konfiguratsiya daxlsizligi
        assert updated["devices"]["core1"]["config"]["hostname"] == "core1"


    def test_apply_layout_dicts(self):
        enterprise_project = make_enterprise_project()
        """apply_layout dict formatidagi {'x': ..., 'y': ...} koordinatalarni qo'llashi."""
        new_coords = {
            "pc1": {"x": 555, "y": 777},
            "nonexistent": {"x": 999, "y": 999},
        }
        updated = apply_layout(enterprise_project, new_coords)
        assert updated["devices"]["pc1"]["x"] == 555
        assert updated["devices"]["pc1"]["y"] == 777
        assert "nonexistent" not in updated["devices"]


    def test_apply_layout_immutability(self):
        enterprise_project = make_enterprise_project()
        """Asl project obyekti in-place buzilmasligi kerak (deep copy himoyasi)."""
        orig_x = enterprise_project["devices"]["core1"]["x"]
        updated = apply_layout(enterprise_project, {"core1": (999, 888)})
        assert enterprise_project["devices"]["core1"]["x"] == orig_x
        assert updated["devices"]["core1"]["x"] == 999


    # ─────────────────────────────────────────────────────────────────────────────
    # 5. SERVER REST API ENDPOINT TESTS
    # ─────────────────────────────────────────────────────────────────────────────



    def test_api_layout_apply_hierarchical(self):
        client = self.client
        enterprise_project = make_enterprise_project()
        """POST /api/net/layout/apply (hierarchical) orqali tekislash."""
        resp = client.post("/api/net/layout/apply", json={
            "project": enterprise_project,
            "layout_type": "hierarchical",
            "options": {"direction": "TB"}
        })
        assert resp.status_code == 200
        data = resp.json()
        assert data["ok"] is True
        assert "coords" in data
        assert "project" in data
        assert len(data["coords"]) == len(enterprise_project["devices"])
        # Qaytarilgan loyihada yangi koordinatalar mavjud
        assert data["project"]["devices"]["core1"]["x"] == data["coords"]["core1"][0]


    def test_api_layout_apply_force(self):
        client = self.client
        spine_leaf_project = make_spine_leaf_project()
        """POST /api/net/layout/apply (force-directed) orqali tekislash."""
        resp = client.post("/api/net/layout/apply", json={
            "project": spine_leaf_project,
            "layout_type": "force",
            "options": {"iterations": 50, "width": 1000, "height": 700}
        })
        assert resp.status_code == 200
        data = resp.json()
        assert data["ok"] is True
        assert len(data["coords"]) == len(spine_leaf_project["devices"])


    def test_api_layout_apply_circular(self):
        client = self.client
        ring_project = make_ring_project()
        """POST /api/net/layout/apply (circular) orqali tekislash."""
        resp = client.post("/api/net/layout/apply", json={
            "project": ring_project,
            "layout_type": "circular",
            "options": {"radius": 280}
        })
        assert resp.status_code == 200
        data = resp.json()
        assert data["ok"] is True
        assert len(data["coords"]) == len(ring_project["devices"])


    def test_api_layout_apply_explicit_coords(self):
        client = self.client
        enterprise_project = make_enterprise_project()
        """POST /api/net/layout/apply to'g'ridan-to'g'ri koordinatalar bilan."""
        resp = client.post("/api/net/layout/apply", json={
            "project": enterprise_project,
            "coords": {"core1": [400, 150]}
        })
        assert resp.status_code == 200
        data = resp.json()
        assert data["ok"] is True
        assert data["project"]["devices"]["core1"]["x"] == 400
        assert data["project"]["devices"]["core1"]["y"] == 150


    def test_api_layout_calculate(self):
        client = self.client
        enterprise_project = make_enterprise_project()
        """POST /api/net/layout/calculate faqat koordinatalarni hisoblab beradi."""
        resp = client.post("/api/net/layout/calculate", json={
            "project": enterprise_project,
            "layout_type": "hierarchical"
        })
        assert resp.status_code == 200
        data = resp.json()
        assert data["ok"] is True
        assert "coords" in data
        assert "core1" in data["coords"]


    def test_api_layout_apply_invalid(self):
        client = self.client
        """Xato so'rovlar uchun 400 xatosi qaytarilishi kerak."""
        # Loyihasiz so'rov
        resp1 = client.post("/api/net/layout/apply", json={"layout_type": "hierarchical"})
        assert resp1.status_code == 400

        # Noma'lum layout turi
        p = empty_project("test")
        p["devices"]["h1"] = {"id": 1, "type": "host", "x": 0, "y": 0}
        resp2 = client.post("/api/net/layout/apply", json={"project": p, "layout_type": "invalid_unknown"})
        assert resp2.status_code == 400

if __name__ == "__main__":
    unittest.main()
