# OPNET Modeler 14.5 Pariteti — To'liq Diff va Qolgan Ishlar Rejasi

Sana: 2026-12-15. Repoga kiritilgan: 2026-12-17.

> **2026-12-15 dan beri nima o'zgardi.** To'rtta PR birlashdi va ular bu hujjatning ikki bandiga
> tegadi: **#96** model muallifning kodini saqlaydigan qildi, **#97** kod muharriri oynasini,
> oltita blokni va joylashuv qarorini rejaga kiritdi (4a endi "tanlanmagan uch variant" emas,
> qaror), **#98** generatorni (`3.2`) yozdi va uni to'qqizta nuqsonli sharhdan o'tkazdi, **#99**
> esa quyida aytilgan `atm.md` #35 tuzatishini bajardi. §4 P0.1 dagi `3.3`–`3.6` hali ochiq.
Ushbu hujjat ikki narsani bir joyga jamlaydi:
1. OPNET Modeler 14.5 standart kutubxonasi (`/home/user/opnet_std/std/`: `353` `.pr.m`, `205` `.pk.m`, `138` `.ic.m`, `404` `.nd.m`, `32` `.lk.m`) va NetLab (`28` modul: `19` model moduli + `9` infratuzilma moduli; `100` ta `FsmDef`, `113` ta `FormatDef`) o'rtasidagi **clean-room strukturali diff** natijalarini;
2. OPNET'ga 1:1 paritetga chiqish uchun **o'rganish, kodlash, integratsiya va validatsiya** bo'yicha hali qilinishi kerak bo'lgan barcha ishlarni.

> Clean-room eslatma (`sim/CONTRACT.md`): bu hujjatda faqat strukturali faktlar, model/holat/statistika nomlari va arxitektura xulosalari keltirilgan; OPNET manba kodi yoki hujjat matni ko'chirilmagan.

---

## 1. Joriy holat va yig'ish/test tekshiruvi (2026-12-15)

* **Kod hajmi:** `sim/modules/` (28 modul) va `sim/ui/` (`core` + `frame`, `canvas`, `run`, `node`, `process`) — 673 ta C++/header faylda ~276 673 qator C++23.
* **Yig'ish (`build-frame`, GCC 15, ASan+UBSan, `-DNETLAB_BUILD_UI=ON`):** barcha 535 ta target `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` ostida xatosiz yig'ildi.
* **Testlar:**
  * `netlab_process_tests` (`generate.cpp` tuzatishlaridan keyin): **84 test / 3847 assertion** — o'tdi.
  * `netlab_cli_tests`, `netlab_ui_core_tests`, `netlab_ui_process_tests`: o'tdi.
  * `netlab_ui_run_tests` (`test_cost.cpp` da `2000` vektor ochuvchi keys): `ulimit -Sn 1024` ostida `RunWriter` `EMFILE` xatosi bilan yiqiladi; `ulimit -Sn 4096` da **46/46 test (9853 assertion)** to'liq o'tadi.

---

## 2. OPNET vs NetLab — 28 modul bo'yicha strukturali diff

### 2.1. Umumiy jadval

* **To'liq nom va `forced` flag bo'yicha 1:1 mos modellar (36 ta PM):** jumladan `bgp`, `eigrp`, `isis`, `rip_v3`, `ip_arp_v4`, `tcp_manager_v3`, `tcp_conn_v3`, `acb_fifo`, `ethernet_mac_v2`, `ethernet_hub_v2`, `bridge_dispatch_v2`, `bridge_protocol_entity`, `ip_dispatch`, `ip_encap_v4`, `ip_rte_central_cpu`, `ospf_interface_v2`, `ospf_v2`, `ospf_virtual_interface_v2`, `ospf_process`, `mpls_mgr`, `mpls_lsp_mgr`, `mpls_ldp_*`, `rsvp`, `ip_pim_sm`, `ip_igmp_rte_grp`, `rip_udp_v3`, `tpal_intf_udp_v3`.
* **Soxta diff'larni ajratish (ataylab qilingan vakillik farqlari):**
  1. OPNET `.pk.m` ko'p protokollarda (`udp_dgram_v2`, `ethernet_v2`, `tcp_seg_v2`, `ip_dgram_v4`, `ospf_*`, `arp_v2`, `eigrp_message`) sarlavhani bitta `structure` (`fields`) maydoni sifatida saqlaydi; NetLab esa barcha maydonlarni alohida e'lon qiladi.
  2. NetLab `FsmEngine` holatda shart topilmasa `NoTransition` xatosi beradi, shu sababli `ospf`, `eigrp`, `rip`, `bgp`, `multicast` modellarida har bir holatga `default` self-arc qo'shilgan (OPNET'dagidan ko'proq transition soni shundan).
  3. **Statistika nomlari:** tekshirilgan barcha protokol modullarida (`apps`, `atm`, `bgp`, `eigrp`, `ethernet`, `framerelay`, `ip`, `isis`, `mpls`, `multicast`, `ospf`, `process`, `rip`, `tcp`, `udp`, `wireless`) NetLab statistika nomlari OPNET bilan **deyarli 100% mos**.
     * **Muhim aniqlik (`sim/docs/atm.md` §16 #35) — BAJARILDI (PR #99, 2026-12-17):** switch modelining ro'yxatdan o'tkazishlari o'qilganda `ATM Switch.*` guruhidagi barcha **11 ta nom** OPNET'da ham borligi tasdiqlandi. Oldingi tekshiruv `ATM Switch.` degan **birlashgan** satrni grep qilgan edi; beshtasi guruh nomi bilan statistika nomini **alohida argument** sifatida oladigan o'lchovli ro'yxatdan o'tkazish orqali yoziladi, shuning uchun birlashgan satr faylda umuman yo'q. #35 bandi qaytarib olindi; §9.3 boshidanoq to'g'ri edi. Faqat **o'lchov** farqi qoladi (OPNET navbat bo'yicha, bizda port bo'yicha) va `Cell Latency (secs)` ikki tomonda boshqa-boshqa kattalik.

### 2.2. Haqiqiy FSM, qamrov va atribut farqlari

| Modul | Real farqlar |
|---|---|
| **`ethernet`** | **`eth_defer_v2`:** NetLab'da **2 holat (`init`, `wait`, 2 trans)**, OPNET'da **7 holat (`INIT`, `BSY_WAIT`, `DEF_OFF`, `DEF_ON`, `FREE_WAIT`, `FRM_WAIT`, `SPACING`, 13 trans)** + `begsim` NL `true` vs OP `false`. `bridge_mac_relay_entity_v2` da `port_qos_dequeue` yo'q. `ethernet_mac_interface` da `appl layer arrival`, `init2`, `mac layer arrival` yo'q. OPNET'dagi `lacp_l2`, `mst_bpe`, `pvst_bpe`, `eth_mac_v2` yo'q. `ethernet_mac_v2` `endsim` NL `true` vs OP `false`; `bridge_dispatch_v2` `endsim` NL `false` vs OP `true`. |
| **`wireless`** | **`wlan_mac`:** NetLab **9 holat** vs OPNET **10 holat** — OPNET'dagi **`SCAN`** holati yo'q (`19 vs 27` trans); `INIT`/`BSS_INIT` `forced` NL `true` vs OP `false`. **`wlan_mac_interface`:** `2` holat vs OPNET `6` holat. OPNET'dagi `wlan_dispatch`, `wlan_mac_hcf` (802.11e), `random_waypoint`, `random_mobility_mgr`, `receiver_group_config` yo'q. |
| **`atm`** | OPNET'dagi **21** `.pr.m` model (`ams_atm_sw_v3`, `ams_atm_layer_v3`, `ams_aal5_conn_v3`, `ams_aal1/2/34`, `ams_aal_sscop`, `ams_atm_signaling`, `ams_atm_call_*`, `ams_atm_rte`, `ams_ipif_v4`, `atm_spvx_conf`) NetLab'da **2 ta birlashgan FSM** (`atm_switch`, `atm_uni`) ga keltirilgan. SVC/PNNI/AAL1–34 yo'q. `FsmDef::attributes` = `0`. |
| **`framerelay`** | OPNET'dagi **12** `.pr.m` (`frms_switch_v2`, `frms_frad_*`, `frms_mgmt_v2` LMI, `frms_atm_iwf`, `frms_cloud_switch`, `frms_fr_ipif_v3`) NetLab'da **2 ta FSM** (`fr_switch`, `fr_access`) ga keltirilgan. LMI va FR-ATM IWF yo'q. |
| **`apps`** | **25/25** PM nomi mos, lekin **20/25** da FSM farqi bor (`gna_clsvr_mgr` 9 vs 13, `gna_voice_calling_mgr` 6 vs 11, `gna_http_cli` 3 vs 5, `gna_task_mgr` 5 vs 7, `tpal_v3` 8 vs 11; ko'p modellar `open`/`init`/`parse` da `forced=true` vs OPNET `false`); OPNET'dagi yana **26** ta ilova PMlari (`app_demand`, `ace_*`, `rpg_*`, multicast ilovalar) yo'q. **20/25** modelda `FsmDef::attributes == 0`. |
| **`ip` & `rtesupport`** | `ip_icmp` (+`reply_handover`), `ip_output_iface` (`init2` `forced` NL `true` vs OP `false`). `ip_rte_distrib_cpu` (`1 vs 4` holat, `begsim` NL `true` vs OP `false`) va `ip_rte_slot` (`2 vs 4` holat) soddalashtirilgan. Multicast forwarding `ip_dispatch` ga ulanmagan; IPv6/VRF/NAT/ACL/tunnel yo'q. |
| **`ospf`, `rip`, `tcp`, `mpls`, `multicast`** | `ospf_neighbor_v2`: `Bootstrap` (nom to'qnashuvini yechish uchun) va `Init` `forced` NL `false` vs OP `true`. `rip_v3`: `endsim` NL `true` vs OP `false`, `rip_ng` (IPv6) yo'q. `tcp`: `tcp_conn_tao_v3` va `tcp_traffic_analyzer` yo'q. `mpls_config`: `init` vs `mpls`. `ip_igmp_host`: +`ERROR`; `ip_pim_sm`: `endsim` NL `true` vs OP `false`. **Eslatma:** `eigrp`, `isis`, `mpls`, `multicast`, `ospf` da `FsmDef::attributes == 0`. |
| **`process`** | `pc_fifo`: `BRANCH` (`forced` NL `false` vs OP `true`), `INS_TAIL`/`SEND_HEAD` (`forced` NL `true` vs OP `false`). `simple_source`: `init` `forced` NL `true` vs OP `false`. `sink`: OPNET'dagi `st_12`/`st_13` olib tashlangan (`2 vs 4`). **327** KP dan **75** tasi `unimplemented`, **4** tasi `partial`. |

---

## 3. OPNET'dan hali o'rganish kerak bo'lgan narsalar (`std/` va VM)

1. **`.pr.m → .pr.c` kod generatsiyasi (`sim/docs/model-authoring.md` §6 #8):** OPNET generatsiya qilgan `.pr.c` fayllarda `temp_vars` qanday reset qilinishi, `diagnostic` / `termination` bloklari kerneldan qanday chaqirilishi, shuningdek `op_mksim` / kompilyatsiya vaqtini o'lchash.
2. **404 ta `.nd.m` (Node modellari) va 32 ta `.lk.m` (Link modellari):** modullar ichki stream/statwire ulanishlari va **promoted attributes** jadvallarini chiqarib, NetLab'ning tayyor model kutubxonasini shakllantirish.
3. **`ethcoax/eth_defer_v2`:** 7 holatli deference mashinasi va `Ethcoax.Deference Time (sec)` statistikasini o'rganib **E-V6** (`-10.3%` delay) ni yopish.
4. **Wave 5 spetsifikatsiyalari (`spec-atm.md`, `spec-framerelay.md`, `spec-wireless.md`):** `std/wireless_lan/` (`SCAN`, `wlan_mac_hcf`, `random_waypoint`), `std/atm/`, `std/frelay/` lardan to'liq xulq-atvor spetsifikatsiyalarini yozish.
5. **Noaniq (`UNVERIFIED`) kernel nuqtalari:** no-transition holatida OPNET run'ni to'xtatishi yoki processni o'chirishi (`sim/docs/process.md` §2), `op_ev_state`, `op_intrpt_port_register`.

---

## 4. Qolgan ishlar rejasi (Ustuvorlik bo'yicha)

### P0 — Asosiy arxitektura ko'priklari (Mahsulotni uchdan-uchiga yurgizish)
1. **Authoring Phase 3.3–3.6 & 4a (`sim/docs/model-authoring.md`):**
   * `3.3`: C++ kompilatsiya + `.so` `dlopen` + hash kesh + `temp_vars` reset + `Process::diagnostic()`/`terminate()` virtual hooklari.
   * `3.4`: `LineMap` orqali kompilyator diagnostikasini UI da aynan blok/qatorga bog'lash.
   * ~~`3.5`: `sim/ui/core` ga `AddProcessModel`, `AddNodeModel`, `AddPacketFormat` buyruqlarini qo'shish.~~ **BAJARILDI** (`definition_commands.hpp`: uchala yaratish buyrug'i, o'chirish va nomini o'zgartirish shakllari bilan; `sim/docs/ui-core.md` 2.1.2, 2.2). Qt tomoni hali yo'q.
   * `3.6`: 6 ta blokli kod muharriri oynasi (lekser, blok undo steki, state/transition kodini tahrirlash).
   * `4a`: Node va FSM diagrammalari pozitsiyalarini modelda saqlash (`MoveModule`, `MoveState`).
2. **`process::Process` ↔ `netmodel::ProcessBehaviour` adapteri:**
   * `netlab` CLI (`netlab run`) va Studio `RunEditor` barcha 28 protokol modulini yugurtira olishi uchun adapter qatlami.
   * `atm`, `eigrp`, `isis`, `mpls`, `multicast`, `ospf` va `apps` modellarida `FsmDef::attributes` interfeysini to'ldirish.
3. **`RunWriter` FD limiti (`sim/modules/results/src/writer.cpp`):**
   * Ochiq vektor `FILE*` deskriptorlari sonini LRU/kesh bilan boshqarib, `ulimit -Sn 1024` ostida 2000+ vektor yozilganda `EMFILE` kelib chiqishini bartaraf etish.

### P1 — Validatsiya va ma'lum farqlarni yopish
4. **OPNET VM relay'ni tiklash** (2026-12-12 11:57 dan beri to'xtagan) va mavjud 11 keyslardagi ochiq qoldiqlarni yopish:
   * `eth-coax-collisions` (`Ethcoax.Deference Time (sec)` bilan **E-V6** `-10.3%` delay sababini hal qilish + sampling seed);
   * `ospf-convergence` ni sampling seed ro'yxatiga qayta capture qilish + DR/BDR va O-V2;
   * **Lossy TCP** keysi + `tcp.md` #14 (`cwnd` +1 write, `Flight Size` yozish nuqtalari) va #15 (FIN ACK 0 RTT);
   * **Loaded IP/QoS (`I-V2`)** va **busy switch** keyslari; `rip` R-V2, `apps` A-V1.
5. **Validatsiya keyslari yo'q 9 ta modul uchun OPNET solishtiruv keyslari:**
   * Wave 4: `bgp`, `eigrp`, `isis`, `mpls`, `multicast`, `arp`.
   * Wave 5: `atm`, `framerelay`, `wireless`.

### P2 — Protokol qamrovi, KP va UI to'liqligi
6. **KP (`op_*`) qoplamasi:** `sim/docs/process-kp-coverage.md` dagi 75 ta `unimplemented` va 4 ta `partial` funksiyadan authored va standart modellar ishlatadiganlarini (ayniqsa `op_ev_state`, `op_ev_ici`, `op_ev_src_id`, `op_intrpt_port_register`) amalga oshirish.
7. **Protokol funksionalligi:**
   * `wireless`: `wlan_mac` da `SCAN`, `wlan_mac_hcf` (802.11e), `random_waypoint`, antenna grid indeksi;
   * `ethernet`: QoS port navbatlari, `LACP`, `MSTP`/`PVST+`;
   * `ip`/routing: multicast forwarding integratsiyasi, IPv6 (`rip_ng`, OSPFv3, BGP6), Slot-based CPU;
   * `apps`/`tcp`/`udp`: TPAL ga `tcp` va `udp` transportlarini doimiy ulash, `tcp_conn_tao_v3`;
   * `atm`/`framerelay`: LMI (`frms_mgmt_v2`), signalling/SVC, per-port vs switch statistika dimensioning'ini moslashtirish.
8. **UI kutubxona va Inspektor:** tayyor `NodeModel`/`LinkModel` palitrasi, inspektor panelida `Module::attrs` ni tahrirlash, derived modellar, `.ef` efficiency profillari, `.nt.m`/`.nd.m`/`.pk.m → `.nlm` importer.

### P3 — SDN va repozitoriya gigiyenasi
9. **SDN qatlami (`sim/HANDOFF.md` §1):** S1 OpenFlow switch + o'z kontrollerlari, S2 Ryu/os_ken real-time ko'prigi, S3 ONOS, S4 virtual-time lockstep.
10. **Gigiyena:** ildizdagi untracked `lab/` qoldiqlarini (`6` fayl) tozalash, ~46 GB joy egallagan eski `sim/build*` kataloglarini saralash, va eskirgan hujjatlarni (`README.md`, `sim/HANDOFF.md`, `sim/docs/ui-frame.md` §8) joriy holatga moslash. ~~`sim/docs/atm.md` §16 #35~~ — bajarildi (PR #99).
