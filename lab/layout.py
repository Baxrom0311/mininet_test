"""Network Topology Auto-Layout and Force-Directed Physics Engine.

Taqdim etiladigan funksiyalar:
- hierarchical_layout(project, direction='TB') -> dict[str, tuple[int, int]]:
    Qatlamli ierarxik tekislash (Spine/Core -> Leaf/Distribution -> Host/Access).
- force_directed_layout(project, iterations=120, width=1200, height=800) -> dict[str, tuple[int, int]]:
    Fruchterman-Reingold fizika simulyatsiyasi (kuchli itarishish va tortilish kuchlari).
- circular_layout(project, radius=320) -> dict[str, tuple[int, int]]:
    Halqa va siklik topologiyalar uchun doiraviy tartiblash.
- apply_layout(project, new_coords) -> dict:
    Yangi koordinatalarni loyiha qurilmalariga xavfsiz qo'llash.
"""

from __future__ import annotations
import copy
import math
from typing import Any, Dict, List, Set, Tuple


def _build_graph(project: dict) -> tuple[dict[str, dict], dict[str, set[str]]]:
    """Loyihadagi qurilmalar va qo'shnilik ro'yxatini (adj) quradi."""
    devices: dict[str, dict] = project.get("devices") or {}
    adj: dict[str, set[str]] = {name: set() for name in devices}
    links: dict[str, dict] = project.get("links") or {}

    for link in links.values():
        if not isinstance(link, dict):
            continue
        a = (link.get("a") or {}).get("dev")
        b = (link.get("b") or {}).get("dev")
        if a and b and a in adj and b in adj and a != b:
            adj[a].add(b)
            adj[b].add(a)

    return devices, adj


def _classify_tier(name: str, dev: dict, adj: dict[str, set[str]], devices: dict[str, dict]) -> int:
    """Qurilmaning tarmoqdagi ierarxik qatlamini aniqlaydi.
    
    Qatlamlar:
    0: Core / Spine / WAN / Border
    1: Distribution / Aggregation / Leaf
    2: Access Switch / Wi-Fi AP
    3: Endpoints (Host, Server, PC)
    """
    dtype = (dev.get("type") or "").lower()
    name_l = name.lower()

    # 1. Host va serverlar har doim eng quyi qatlam (3)
    if dtype in ("host", "server") or any(kw in name_l for kw in ("pc", "srv", "server", "host", "client")):
        return 3

    # 2. Nomiga ko'ra to'g'ridan-to'g'ri tekshirish
    if any(kw in name_l for kw in ("spine", "core", "border", "wan", "bb", "backbone", "gw")):
        return 0
    if any(kw in name_l for kw in ("dist", "distribution", "agg", "leaf", "tor")):
        return 1
    if any(kw in name_l for kw in ("access", "acc", "edge")):
        return 2

    # 3. Routerlar odatda Core (0)
    if dtype in ("router", "sdnrouter"):
        return 0

    # 4. Wi-Fi AP odatda Access (2)
    if dtype == "wifiap":
        return 2

    # 5. Kalitlar (Switch / P4Switch) uchun topologiya tahlili:
    if dtype in ("switch", "p4switch"):
        neighbors = adj.get(name, set())
        has_host = any((devices.get(nbr) or {}).get("type") in ("host", "server") for nbr in neighbors)
        has_router = any((devices.get(nbr) or {}).get("type") in ("router", "sdnrouter") for nbr in neighbors)

        if has_router and not has_host:
            return 0  # Spine switch
        if has_host and not has_router:
            return 2  # Access switch
        return 1      # Leaf yoki Distribution switch

    return 1


def hierarchical_layout(project: dict, direction: str = "TB") -> dict[str, tuple[int, int]]:
    """Qatlamli ierarxik tekislash (Spine/Core -> Leaf/Distribution -> Host/Access).

    Args:
        project: NetLab loyiha obyekti (devices, links)
        direction: Yo'nalish:
            'TB' (Top to Bottom - yuqoridan pastga)
            'BT' (Bottom to Top - pastdan yuqoriga)
            'LR' (Left to Right - chapdan o'ngga)
            'RL' (Right to Left - o'ngdan chapga)

    Returns:
        {device_name: (x, y)} koordinatalar lug'ati.
    """
    devices, adj = _build_graph(project)
    if not devices:
        return {}

    direction = direction.upper() if isinstance(direction, str) else "TB"
    if direction not in ("TB", "BT", "LR", "RL"):
        direction = "TB"

    # Har bir qurilmaga qatlam raqamini belgilash
    tier_assignment: dict[str, int] = {}
    for name, dev in devices.items():
        tier_assignment[name] = _classify_tier(name, dev, adj, devices)

    # Mavjud qatlamlarni siqish (oraliqdagi bo'sh qatlamlarni olib tashlash)
    used_tiers = sorted(set(tier_assignment.values()))
    tier_remap = {t: i for i, t in enumerate(used_tiers)}
    normalized_layers: dict[int, list[str]] = {i: [] for i in range(len(used_tiers))}
    for name, t in tier_assignment.items():
        normalized_layers[tier_remap[t]].append(name)

    # Qatlam ichida kesishuvlarni kamaytirish (Sugiyama Barycenter Heuristic)
    # 0-qatlam: aloqalar soni va nomi bo'yicha saralash
    if 0 in normalized_layers:
        normalized_layers[0].sort(key=lambda n: (-len(adj[n]), n))

    # Yuqoridan pastga sweep (Forward sweep)
    for l_idx in range(1, len(normalized_layers)):
        prev_layer = normalized_layers[l_idx - 1]
        prev_pos = {node: idx for idx, node in enumerate(prev_layer)}

        def barycenter(node: str) -> float:
            nbrs = [prev_pos[nbr] for nbr in adj[node] if nbr in prev_pos]
            return sum(nbrs) / len(nbrs) if nbrs else 999.0

        normalized_layers[l_idx].sort(key=lambda n: (barycenter(n), -len(adj[n]), n))

    # Pastdan yuqoriga sweep (Backward sweep)
    for l_idx in range(len(normalized_layers) - 2, -1, -1):
        next_layer = normalized_layers[l_idx + 1]
        next_pos = {node: idx for idx, node in enumerate(next_layer)}

        def barycenter_back(node: str) -> float:
            nbrs = [next_pos[nbr] for nbr in adj[node] if nbr in next_pos]
            return sum(nbrs) / len(nbrs) if nbrs else 999.0

        normalized_layers[l_idx].sort(key=lambda n: (barycenter_back(n), -len(adj[n]), n))

    # Koordinatalarni hisoblash
    max_nodes_in_layer = max(len(nodes) for nodes in normalized_layers.values())
    layer_count = len(normalized_layers)
    coords: dict[str, tuple[int, int]] = {}

    if direction in ("TB", "BT"):
        x_spacing = max(140, min(240, 1000 // max(max_nodes_in_layer, 1)))
        y_gap = 180
        center_x = 600

        for l_idx, nodes in normalized_layers.items():
            eff_layer = l_idx if direction == "TB" else (layer_count - 1 - l_idx)
            y = 120 + eff_layer * y_gap
            n_count = len(nodes)
            layer_width = (n_count - 1) * x_spacing
            start_x = center_x - layer_width / 2

            for i, name in enumerate(nodes):
                x = start_x + i * x_spacing
                coords[name] = (int(round(x)), int(round(y)))

    else:  # 'LR' yoki 'RL'
        x_gap = 220
        y_spacing = max(120, min(200, 800 // max(max_nodes_in_layer, 1)))
        center_y = 400

        for l_idx, nodes in normalized_layers.items():
            eff_layer = l_idx if direction == "LR" else (layer_count - 1 - l_idx)
            x = 140 + eff_layer * x_gap
            n_count = len(nodes)
            layer_height = (n_count - 1) * y_spacing
            start_y = center_y - layer_height / 2

            for i, name in enumerate(nodes):
                y = start_y + i * y_spacing
                coords[name] = (int(round(x)), int(round(y)))

    # Koordinatalarni xavfsiz chegaralarga surish (eng kamida x>=80, y>=80)
    min_x = min(c[0] for c in coords.values())
    min_y = min(c[1] for c in coords.values())
    shift_x = max(0, 100 - min_x)
    shift_y = max(0, 100 - min_y)

    if shift_x > 0 or shift_y > 0:
        for name in coords:
            coords[name] = (coords[name][0] + shift_x, coords[name][1] + shift_y)

    return coords


def force_directed_layout(
    project: dict,
    iterations: int = 120,
    width: int = 1200,
    height: int = 800,
) -> dict[str, tuple[int, int]]:
    """Fruchterman-Reingold fizika simulyatsiyasi asosidagi kuchli auto-layout.

    Tugunlar bir-birini itaradi (Coulomb qonuni), kabellar bo'ylab esa
    tortiladi (Hooke elastiklik qonuni). Harorat (temperature) asta-sekin
    sovitilib, optimal barqaror energiya holatiga kelinadi.

    Args:
        project: NetLab loyiha obyekti (devices, links)
        iterations: Fizika hisoblash iteratsiyalari soni (default 120)
        width: Kanvas kengligi
        height: Kanvas balandligi

    Returns:
        {device_name: (x, y)} koordinatalar lug'ati.
    """
    devices, adj = _build_graph(project)
    if not devices:
        return {}

    nodes = list(devices.keys())
    n = len(nodes)
    if n == 1:
        return {nodes[0]: (width // 2, height // 2)}

    pad = 90
    sim_w = max(400, width - 2 * pad)
    sim_h = max(300, height - 2 * pad)
    area = sim_w * sim_h

    # Optimal prujina masofasi (k)
    k = 0.85 * math.sqrt(area / float(n))
    k = max(80.0, min(320.0, k))
    k2 = k * k

    # Boshlang'ich koordinatalarni aniqlash
    # Agar mavjud koordinatalar bo'lsa, ulardan boshlaymiz (foydalanuvchi konteksti saqlanadi)
    pos: dict[str, list[float]] = {}
    center_cx = width / 2.0
    center_cy = height / 2.0

    all_have_coords = all(
        isinstance(devices[name].get("x"), (int, float)) and isinstance(devices[name].get("y"), (int, float))
        for name in nodes
    )

    if all_have_coords:
        # Mavjud koordinatalarni markazga moslashtirish
        for name in nodes:
            pos[name] = [float(devices[name]["x"]), float(devices[name]["y"])]
    else:
        # Doiraviy boshlang'ich joylashtirish (kichik jitter bilan)
        r_init = min(sim_w, sim_h) * 0.35
        for i, name in enumerate(nodes):
            angle = (2.0 * math.pi * i) / n
            pos[name] = [
                center_cx + r_init * math.cos(angle) + (i % 3 - 1) * 5.0,
                center_cy + r_init * math.sin(angle) + ((i * 2) % 3 - 1) * 5.0,
            ]

    # Agar bir xil nuqtada to'plangan bo'lsa, ozgina jitter qo'shish
    for i, name1 in enumerate(nodes):
        for name2 in nodes[i + 1 :]:
            dx = pos[name1][0] - pos[name2][0]
            dy = pos[name1][1] - pos[name2][1]
            if abs(dx) < 1e-3 and abs(dy) < 1e-3:
                pos[name1][0] += (i + 1) * 4.0
                pos[name1][1] += (i + 1) * 4.0

    # Links ro'yxatini chiqarib olish
    edge_pairs: list[tuple[str, str]] = []
    seen_edges: set[tuple[str, str]] = set()
    for u in nodes:
        for v in adj[u]:
            pair = (min(u, v), max(u, v))
            if pair not in seen_edges:
                seen_edges.add(pair)
                edge_pairs.append(pair)

    # Fizika simulyatsiyasi (Fruchterman-Reingold)
    init_temp = min(sim_w, sim_h) / 6.0
    iterations = max(20, min(500, iterations))

    for step in range(iterations):
        # Harorat sovuydi (linear cooling)
        temp = init_temp * (1.0 - (step / float(iterations)))
        temp = max(temp, 1.0)

        disp: dict[str, list[float]] = {name: [0.0, 0.0] for name in nodes}

        # 1. Tugunlar orasidagi itarishish kuchlari (Repulsive force: f_r = k^2 / d)
        for i, u in enumerate(nodes):
            u_pos = pos[u]
            for v in nodes[i + 1 :]:
                v_pos = pos[v]
                dx = u_pos[0] - v_pos[0]
                dy = u_pos[1] - v_pos[1]
                dist = math.sqrt(dx * dx + dy * dy)
                if dist < 0.01:
                    dist = 0.01
                    dx = 0.01
                    dy = 0.01

                rep_force = k2 / dist
                fx = (dx / dist) * rep_force
                fy = (dy / dist) * rep_force

                disp[u][0] += fx
                disp[u][1] += fy
                disp[v][0] -= fx
                disp[v][1] -= fy

        # 2. Kabellar bo'ylab tortilish kuchlari (Attractive force: f_a = d^2 / k)
        for u, v in edge_pairs:
            u_pos = pos[u]
            v_pos = pos[v]
            dx = u_pos[0] - v_pos[0]
            dy = u_pos[1] - v_pos[1]
            dist = math.sqrt(dx * dx + dy * dy)
            if dist < 0.01:
                dist = 0.01

            att_force = (dist * dist) / k
            fx = (dx / dist) * att_force
            fy = (dy / dist) * att_force

            disp[u][0] -= fx
            disp[u][1] -= fy
            disp[v][0] += fx
            disp[v][1] += fy

        # 3. Markazga tortuvchi zaif gravitatsiya (tarmoq uchib ketmasligi uchun)
        for u in nodes:
            dx = pos[u][0] - center_cx
            dy = pos[u][1] - center_cy
            dist_c = math.sqrt(dx * dx + dy * dy)
            grav = 0.03 * dist_c
            disp[u][0] -= (dx / max(dist_c, 1.0)) * grav
            disp[u][1] -= (dy / max(dist_c, 1.0)) * grav

        # 4. Siljishni qo'llash va harorat bilan cheklash (Temperature clamping)
        for u in nodes:
            dx = disp[u][0]
            dy = disp[u][1]
            d_len = math.sqrt(dx * dx + dy * dy)
            if d_len > 0:
                step_size = min(d_len, temp)
                pos[u][0] += (dx / d_len) * step_size
                pos[u][1] += (dy / d_len) * step_size

            # Chegaralardan chiqib ketmasligi
            pos[u][0] = max(pad, min(width - pad, pos[u][0]))
            pos[u][1] = max(pad, min(height - pad, pos[u][1]))

    # Natijani tekislash va kanvas markaziga keltirish
    min_x = min(pos[u][0] for u in nodes)
    max_x = max(pos[u][0] for u in nodes)
    min_y = min(pos[u][1] for u in nodes)
    max_y = max(pos[u][1] for u in nodes)

    w_box = max_x - min_x
    h_box = max_y - min_y
    target_cx = width / 2.0
    target_cy = height / 2.0

    curr_cx = min_x + w_box / 2.0
    curr_cy = min_y + h_box / 2.0

    shift_x = target_cx - curr_cx
    shift_y = target_cy - curr_cy

    coords: dict[str, tuple[int, int]] = {}
    for u in nodes:
        fx = pos[u][0] + shift_x
        fy = pos[u][1] + shift_y
        coords[u] = (int(round(fx)), int(round(fy)))

    return coords


def circular_layout(project: dict, radius: int = 320) -> dict[str, tuple[int, int]]:
    """Halqa va siklik topologiyalar uchun doiraviy tartiblash.

    Kabel kesishishlarining oldini olish uchun tugunlar halqa/graf
    bo'ylab topologik qo'shnilik (DFS/Euler/Hamiltonian) tartibida
    doira atrofida joylashtiriladi.

    Args:
        project: NetLab loyiha obyekti (devices, links)
        radius: Doira radiusi (default 320)

    Returns:
        {device_name: (x, y)} koordinatalar lug'ati.
    """
    devices, adj = _build_graph(project)
    if not devices:
        return {}

    nodes = list(devices.keys())
    n = len(nodes)
    radius = max(80, int(radius))

    cx = max(radius + 120, 600)
    cy = max(radius + 100, 420)

    if n == 1:
        return {nodes[0]: (cx, cy)}

    # Halqa bo'ylab oqilona ketma-ketlikni aniqlash (Greedy cycle order)
    visited: set[str] = set()
    ordered_nodes: list[str] = []

    # Aloqa darajasi 2 bo'lgan (halqa a'zosi) yoki eng past darajali tugundan boshlaymiz
    unvisited = sorted(nodes, key=lambda x: (len(adj[x]) != 2, -len(adj[x]), x))

    for start_node in unvisited:
        if start_node in visited:
            continue
        curr: str | None = start_node
        while curr and curr not in visited:
            visited.add(curr)
            ordered_nodes.append(curr)
            # Eng ma'qul keyingi ziyorat qilinmagan qo'shni
            next_candidates = [nbr for nbr in adj[curr] if nbr not in visited]
            if next_candidates:
                # Keyingi qo'shnini aloqalar soni yoki nomi bo'yicha tanlash
                next_candidates.sort(key=lambda x: (-len(adj[x]), x))
                curr = next_candidates[0]
            else:
                curr = None

    # Qolib ketgan tugunlar bo'lsa oxiriga qo'shish
    for node in nodes:
        if node not in visited:
            ordered_nodes.append(node)

    # 12 o'clock (-pi/2) dan boshlab soat yo'nalishida taqsimlash
    coords: dict[str, tuple[int, int]] = {}
    angle_step = (2.0 * math.pi) / n

    for i, name in enumerate(ordered_nodes):
        angle = -math.pi / 2.0 + i * angle_step
        x = cx + radius * math.cos(angle)
        y = cy + radius * math.sin(angle)
        coords[name] = (int(round(x)), int(round(y)))

    return coords


def apply_layout(project: dict, new_coords: dict[str, Any]) -> dict:
    """Yangi hisoblangan koordinatalarni loyiha qurilmalariga xavfsiz qo'llaydi.

    Args:
        project: Asl loyiha obyekti
        new_coords: {dev_name: (x, y)} yoki {dev_name: [x, y]} yoki {dev_name: {'x': x, 'y': y}}

    Returns:
        Yangi koordinatalar bilan boyitilgan loyiha (project) nusxasi.
    """
    if not isinstance(project, dict):
        raise ValueError("Loyiha (project) dict formatida bo'lishi shart")

    updated = copy.deepcopy(project)
    devices = updated.setdefault("devices", {})

    if not isinstance(new_coords, dict):
        return updated

    for name, pos in new_coords.items():
        if name not in devices:
            continue

        dev = devices[name]
        if not isinstance(dev, dict):
            continue

        if isinstance(pos, (tuple, list)) and len(pos) >= 2:
            try:
                dev["x"] = int(round(float(pos[0])))
                dev["y"] = int(round(float(pos[1])))
            except (ValueError, TypeError):
                pass
        elif isinstance(pos, dict):
            try:
                if "x" in pos:
                    dev["x"] = int(round(float(pos["x"])))
                if "y" in pos:
                    dev["y"] = int(round(float(pos["y"])))
            except (ValueError, TypeError):
                pass

    return updated
