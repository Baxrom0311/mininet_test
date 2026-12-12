# NetLab

Bu repozitoriyda **ikki mahsulot** bor. Ular bir-biriga bog'liq emas, alohida ishlatiladi:

| | Nima | Qayerda | Holati |
|---|---|---|---|
| **NetLab Simulator** | Noldan yozilgan **C++23 diskret-hodisali tarmoq simulyatori** — OPNET Modeler 14.5 darajasidagi funksionallik, o'z kodimizda | [`sim/`](sim/) | Faol rivojlanmoqda |
| **NetLab Real Mode** | **Mininet + FRR + OVS** ustida haqiqiy tarmoq emulyatsiyasi, SDN kontrollerlar va ML uchun dataset generatsiyasi | [`lab/`](lab/), [`studio/`](studio/) va ildizdagi Python modullari | Ishlaydi |

Ikkisining maqsadi bitta: tarmoqni o'rganish va o'lchash. Farqi — birinchisi **modellashtiradi**
(hodisalar, taqsimotlar, protokol holat mashinalari), ikkinchisi **haqiqatda yuritadi**
(Linux namespace'lari, haqiqiy FRRouting demonlari, haqiqiy paketlar).

---

# 1. NetLab Simulator (`sim/`)

## Nima bu

OPNET Modeler 14.5 ning xatti-harakatini **noldan**, o'z kodimizda qayta qurish. Hech bir
qatori ko'chirilmagan: real o'rnatma faqat **o'rganish** uchun ishlatiladi (holat mashinalari,
atributlar, formulalar, statistika nomlari — ya'ni *faktlar*), kod va matn esa butunlay o'zimizning.
Qoidalar [`sim/CONTRACT.md`](sim/CONTRACT.md) da yozilgan va buzilmaydi.

## Hozirgi holat

| | |
|---|---|
| Modullar | **28** — `core`, `kernel`, `rng`, `results`, `model`, `packet`, `netaddr`, `netmodel`, `process`, `ethernet`, `arp`, `ip`, `udp`, `tcp`, `apps`, `cli`, `validate`, `rtesupport`, `rip`, `ospf`, `bgp`, `eigrp`, `isis`, `mpls`, `multicast`, `atm`, `framerelay`, `wireless` |
| Interfeys | **4** kutubxona — `sim/ui/core` (tahrirlash qoidalari, Qt'siz), `sim/ui/app/frame` (Qt 6 oynasi), `sim/ui/app/canvas` (loyiha kanvasi) va `sim/ui/app/run` (yugurish dialogi + natijalar ko'rinishi) |
| Kod | **261 173** qator C++23, 977 faylda |
| Testlar | **2918** test holati, **36** `ctest` to'plami — hammasi GCC 15 + ASan/UBSan ostida o'tadi |
| Hujjatlar | [`sim/docs/`](sim/docs/) da **46** spetsifikatsiya |
| Validatsiya | **11** holat, **hammasi** haqiqiy reference simulyator yugurishlariga qarshi solishtiriladi |

Interfeys endi uchdan-uchiga ishlaydi: tarmoqni tahrirlash, yugurtirish, natijaga qarash. Poydevor
(tahrirlash qatlami + oyna ramkasi), loyiha kanvasi va yugurish/natijalar muharriri `main`da.
Qurilayotgani: tugun va paket formati muharriri hamda protsess (FSM) muharriri; so'ng SDN.

Bitta ochiq arxitektura chokini ham yozib qo'yish kerak: yangi protokol modullari `netlab` CLI
orqali yetib bo'lmaydi. CLI `netmodel::ProcessBehaviour` modellarini yaratadi, daraxtdagi barcha
protokol modullari esa `process::Process` FSMlari — va bugun hech bir protokol moduli CLI'ga
ro'yxatdan o'tmaydi. Bu ATM yoki wireless kamchiligi emas, umumiy chok, va buyruq satridan sahna
qurish mumkin bo'lishidan oldin hal qilinishi kerak.

## Arxitektura

- **Vaqt:** `int64` pikosekund. Hodisa kaliti `(vaqt, prioritet, manba, ketma-ketlik)` — tenglik
  hech qachon tasodifga qolmaydi.
- **Kernel:** bo'lingan (partitioned) konservativ parallel DES, YAWNS oynalari bilan. Natijalar
  **har qanday bo'lim va ip soni uchun bit-aniq bir xil** — bu kontrakt, testlar bilan qo'riqlanadi.
- **Tasodifiylik:** har bir jarayonning o'z RNG oqimi. Global generator yo'q.
- **Modellar:** FSM jadval + bog'langan bajaruvchilar, `op_*` kernel-protsedura qatlami orqali
  (qoplama jadvali: [`sim/docs/process-kp-coverage.md`](sim/docs/process-kp-coverage.md)).
- **Paketlar:** e'lon qilingan maydon kengliklari bo'lgan formatlar; o'lcham formatdan hisoblanadi.
- **Natijalar:** ikkilik yozuv + `mmap` o'qish; statistika nomlari ataylab reference bilan bir xil.

## Qurish va sinash

```bash
cmake -S sim -B sim/build -G Ninja
cmake --build sim/build -j8
ctest --test-dir sim/build -j4 --output-on-failure
```

Daraxt `-Werror` bilan quriladi, ASan/UBSan sukut bo'yicha yoqilgan. Qo'shimcha o'tishlar:

```bash
# Clang bilan
cmake -S sim -B sim/build-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++

# Thread sanitizer (iplar poygasini qidirish)
cmake -S sim -B sim/build-tsan -G Ninja -DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON
```

## Validatsiya — eng muhim qism

Simulyator o'zini o'zi tasdiqlamaydi. Har bir holat **uch tomondan** solishtiriladi: yopiq
formula (agar bor bo'lsa), **haqiqiy reference simulyator yugurishlari**, va biz. Taqqoslash
ko'p urug' (seed) bo'yicha, Welch t-testi va TOST ekvivalentlik oralig'i bilan o'tkaziladi;
ikki tomon ham deterministik bo'lganda aniq `|d| ≤ Δ` tekshiriladi.

```bash
./sim/build/modules/validate/netlab-validate list
./sim/build/modules/validate/netlab-validate run eth-coax-bus-csmacd
```

Bu yerda **kelishmovchilik yashirilmaydi** — aksincha, qulflanadi. Masalan
`eth-coax-collisions` holati **ataylab** `4 pass, 5 fail, 1 inconclusive` beradi va `ctest`
darvozasi aynan shu qatorni talab qiladi: bizning stansiyalar reference'ga qaraganda ~6.5 baravar
kam to'qnashadi (ochiq nuqson **E-V6**), va kimdir uni "yashil" qilib qo'ysa, test yiqiladi.

Ochiq kelishmovchiliklar hujjatlashtirilgan: **E-V5** (`Load` statistikasining shakli),
**E-V6** (to'qnashuv chastotasi), **E-V7** (qabulda yozilgan qatorlar soni), **E-V8** (yugurish
oxiridagi flush). Batafsil: [`sim/docs/validation.md`](sim/docs/validation.md) va
[`sim/docs/ethernet.md`](sim/docs/ethernet.md).

Boshlash uchun: [`sim/HANDOFF.md`](sim/HANDOFF.md).

---

# 2. NetLab Real Mode (`lab/`, `studio/`, ildizdagi Python)

> **O'lchovlarni talqin qilish:** root simulyatordagi `--routing` — nazariy yo'l modeli.
> Real switch forwarding barcha rejimlarda L2 learning bo'lib qoladi; u haqiqiy OSPF/BGP/ECMP
> protokolini yoqmaydi. Yangi datasetlar bu farqni `forwarding_mode=l2_learning`,
> `routing_label_kind=theoretical` bilan belgilaydi. `transport_events` barcha paketlar emas,
> kontrollerga kelgan PacketIn hodisalaridir. Haqiqiy FRR protokollarini sinash uchun
> NetLab real driver'dan foydalaning.

Mininet + SDN (os-ken/Ryu) yordamida real internet trafikini simulyatsiya qilish va ML/AI uchun
dataset generatsiya qilish.

**Network Studio** — vizual desktop boshqaruv ilovasi (topologiya qurish, serverda simulyatsiya
ishga tushirish, ma'lumot tahlili). Batafsil: [`studio/README.md`](studio/README.md):

```bash
pip install -r studio/requirements.txt && python3 studio/studio.py
```

**NetLab** — Packet Tracer / OPNET uslubidagi vizual laboratoriya: qurilmalarni sudrab joylash,
kabel ulash, har bir qurilmaga kirish (terminal, jadvallar, portlar, navbatlar, P4 pipeline).
Router'larda haqiqiy FRRouting, switch'larda OVS yoki o'zingiz yozgan P4 dastur, SDN qurilmalarda
o'zingiz yozgan kontroller ishlaydi. Batafsil: [`lab/README.md`](lab/README.md):

```bash
pip install -r lab/requirements.txt && python3 -m lab.netlab --open
```

`lab/opnet/` ostida OPNET uslubidagi protokol qatlamlari ham bor (framework, IGP,
BGP/MPLS/multicast, transport-apps, L2/WAN/wireless, IP services) — bular Python tomonida,
C++ simulyatordan mustaqil.

## Xususiyatlari

- **4 topologiya:** `three_as` (3 AS, 6 switch), `five_as` (5 AS, 9 switch), `datacenter`
  (Fat-tree, 6 switch), `campus` (7 switch)
- **11 routing algoritm:** L2 MAC learning, RIP v2, OSPF, IS-IS, EIGRP, BGP, ECMP, SPF (Dijkstra),
  Policy (BGP-like), Static, Hybrid
- **13 trafik turi:** web, video, dns, bulk, voip, ssh, gaming, email, iot, https, streaming,
  p2p, cloud
- **8 anomaliya turi:** port_scan, syn_flood, udp_flood, dns_amplify, slowloris, ping_sweep,
  brute_force, data_exfil
- **Real protokollar:** DNS (cache, TTL, rekursiv), HTTP GET/POST, TCP holatlari, adaptiv bitrate
- **10 impairment turi:** paket yo'qolishi, kechikish sakrashi, bandwidth cheklovi, link flap,
  tiqilish, qayta tartiblash, buffer bloat, MTU blackhole, dublikat, jitter
- **Diurnal trafik:** vaqtga asoslangan yuklama (kunduzi ko'p, tunda kam)
- **Path tracing:** Dijkstra/BFS asosida hop-by-hop marshrut

## Tizim talablari

Ubuntu 22.04+ (yoki Docker) · Python 3.10+ · Mininet 2.3+ · Open vSwitch 2.17+ · 1 GB+ RAM
(2 GB tavsiya)

## O'rnatish

### Git LFS kerak — klonlashdan OLDIN

Dataset CSV fayllari (`results/**/*.csv`) Git LFS orqali saqlanadi. LFS'siz klonlansa, CSV
o'rniga kichik "pointer" fayllari tushadi va `combine_datasets.py` / ML skriptlari xato beradi:

```bash
sudo apt install -y git-lfs
git lfs install
git clone <repo-url>

# Agar LFS'siz allaqachon klonlagan bo'lsangiz:
git lfs install && git lfs pull
```

### Docker bilan (tavsiya etiladi)

```bash
docker build -f docker/Dockerfile -t internet-sim .

# --privileged Mininet uchun kerak
docker run --privileged --rm -v $(pwd)/output:/data internet-sim \
    --topology five_as --routing spf --duration 300
```

### To'g'ridan-to'g'ri serverda

```bash
sudo bash install_light.sh
# yoki qo'lda:
sudo apt install -y mininet openvswitch-switch python3-os-ken iperf3 hping3 tcpdump
pip install -r docker/requirements.txt

sudo python3 light_simulation.py --topology five_as --routing spf --duration 300
```

`/data` va uning `pcap`, `stats`, `flows`, `datasets` kataloglari `sudo` orqali chaqirgan
foydalanuvchiga beriladi; bevosita root orqali o'rnatilganda egasi root. Boshqa egani belgilash:
`sudo NETLAB_DATA_USER=user bash install_light.sh`.

## Ishlatish

```bash
# Default (three_as + l2_learn, 180 soniya)
sudo python3 light_simulation.py

# 5 AS topologiya, SPF routing, 10 daqiqa
sudo python3 light_simulation.py --topology five_as --routing spf --duration 600

# Datacenter, ECMP load balancing
sudo python3 light_simulation.py --topology datacenter --routing ecmp

# Mininet CLI (debug uchun)
sudo python3 light_simulation.py --topology three_as --cli

# Faqat dataset build (oldingi run dan)
python3 light_simulation.py --dataset-only

# Trafik yoki impairment o'chirish
sudo python3 light_simulation.py --no-traffic --no-impairments

# Topologiya rasmini chiqarish (sudo kerak emas)
python3 light_simulation.py --topology five_as --routing spf --visualize
```

SDN kontroller tanlash:

```bash
sudo python3 light_simulation.py --controller ryu                 # os-ken/Ryu, OpenFlow 1.3 (default)
sudo python3 light_simulation.py --controller pox                 # POX, OpenFlow 1.0
sudo python3 light_simulation.py --controller onos   --controller-ip 127.0.0.1 --controller-port 6653
sudo python3 light_simulation.py --controller odl    --controller-ip 127.0.0.1 --controller-port 6653
sudo python3 light_simulation.py --controller remote --controller-ip 192.168.1.100 --controller-port 6633
```

## Dataset chiqishi

Har bir run `/data/datasets/` da `.csv` va `.parquet` juftlik yaratadi, plyus `metadata.json`.
Fayl faqat mos JSONL manbasida qator bo'lsagina yoziladi — masalan NAT'siz topologiyada
(`datacenter`) `nat_translations.csv` umuman paydo bo'lmaydi.

| Fayl | Tarkib |
|---|---|
| `transport_events.csv` | Kontroller qayd etgan har paket (TCP/UDP/ICMP/ARP) metama'lumoti |
| `flow_stats.csv` | OpenFlow oqim statistikasi, davriy so'ralgan |
| `port_stats.csv` | Switch port statistikasi (rx/tx bayt/paket/drop, `bytes_per_sec`) |
| `rtt.csv` | Tasodifiy host juftliklari orasidagi o'lchangan ICMP RTT |
| `traffic_log.csv` | Generatsiya qilingan trafik hodisalari logi |
| `impairments.csv` | Qo'llanilgan tarmoq nosozliklari |
| `path_traces.csv` | Har host juftligi uchun nazariy va real yo'l/RTT/loss |
| `hop_details.csv` | `path_traces`dan chiqarilgan, har hop uchun bitta qator |
| `dns_queries.csv` | Ko'p bosqichli DNS so'rovlari (root/TLD/authoritative, cache hit/TTL) |
| `http_transactions.csv` | HTTP GET/POST tranzaksiyalari |
| `anomaly_events.csv` | Hujum trafik hodisalari |
| `connection_states.csv` | TCP holatlari (ESTABLISHED, TIME_WAIT, ...) |
| `nat_translations.csv` | NAT gateway conntrack tarjimalari (faqat NAT'li topologiyada) |

## Barcha kombinatsiyalarni yugurtirish

```bash
# 4 topologiya x 11 rejim x seed 0, har biri 300s
sudo bash run_campaign.sh

# Faqat five_as, 3 ta seed (takrorlanuvchanlik uchun)
sudo bash run_campaign.sh --topologies "five_as" --seeds "0 1 2" --duration 300

# Nima ishlashini oldindan ko'rish
bash run_campaign.sh --dry-run

# So'ng birlashtirish
python3 results/combine_datasets.py                     # hammasi
python3 results/combine_datasets.py --topology five_as   # faqat five_as
```

`combine_datasets.py` har qatorga provenance ustunlarini qo'shadi (`routing`, `topology`, `seed`,
`run_id`, `source_dir`), shuning uchun natijadagi qatorni qaysi run yaratganini kuzatish mumkin.
Chiqish: `results/combined/*.csv`.

## Ma'lum cheklovlar

- **NAT tarjimalari Docker ichida ishonchsiz.** `NATMonitor` NAT gateway hostida
  `/proc/net/nf_conntrack`ni o'qib `nat_translations.csv` yaratadi; Docker ichida
  (`--privileged` bilan ham) bu fayl ba'zan umuman yaratilmaydi. Har run uchun borligini
  alohida tekshiring.
- **STP convergence.** Halqali topologiyalarda (masalan `five_as`) OVS spanning-tree
  yaqinlashishi kerak, aks holda `pingAll`/QoS/NAT bosqichida vaqtinchalik yo'qotish ko'rinadi.
  Kutish vaqti halqalar soniga qarab moslashtiriladi, lekin bu tuzatish jonli Mininet muhitida
  qayta tasdiqlanmagan.

## Arxitektura

```
light_simulation.py        - CLI + main() orkestratori
├── config.py              - DATA_DIR, CONTROLLER_PORT
├── topologies.py          - TOPOLOGIES: 4 topologiya definitsiyasi
├── routing.py             - compute_paths(): 11 routing rejimi
├── network_build.py       - Mininet topologiya, QoS/DiffServ qdisc, NAT gateway/monitor
├── controller.py          - os-ken/Ryu SDN controller subprocess
├── traffic_gen.py         - TrafficGen: HTTP/iperf/DNS/anomaliya/TCP CC/ABR
├── impairments.py         - Impairments: 10 dinamik nosozlik turi
├── collector.py           - Collector: tcpdump + RTT o'lchov
├── path_tracer.py         - PathTracer: nazariy + real yo'l kuzatuvi
├── dataset_builder.py     - build_dataset(): JSONL -> CSV/Parquet
├── visualize.py           - visualize_topology(): PNG topology map
└── netutil.py             - parse_ping(), graph_diameter()
```

Eski simulyator avlodlari (`legacy/`) repodan olib tashlangan; kerak bo'lsa git tarixidan
tiklang: `git checkout 40b757f -- legacy/`.

---

# Repozitoriya tuzilishi

| Yo'l | Nima |
|---|---|
| `sim/` | C++23 simulyator: `modules/`, `docs/`, `validation/`, `tools/`, `CONTRACT.md`, `HANDOFF.md` |
| `lab/` | NetLab real-mode laboratoriya (FRR, OVS, P4, SDN) va `lab/opnet/` protokol qatlamlari |
| `studio/` | Network Studio desktop ilovasi |
| `docker/` | Dockerfile va konteyner uchun talablar |
| `ml/`, `analytics/`, `results/` | ML quvurlari, tahlil va dataset arxivi (CSV'lar Git LFS'da) |
| `docs/` | Umumiy hujjatlar |
| ildizdagi `*.py`, `*.sh` | Real-mode orkestratori va yordamchi skriptlar |

## Shoxlar

- **`main`** — asosiy shox, ikkala mahsulotni ham o'z ichiga oladi.
- **`sim/foundation`** — simulyator ishi birlashtiriladigan shox; `main` bilan tenglashtirib
  boriladi.
- **`legacy/python-netlab`** — `main` C++ ishiga o'tishdan oldingi holat, o'zgarmagan ko'rinishda
  saqlanadi.
- **`mac/*`**, **`opnet/integration`**, **`wip/*`** — arxiv shoxlar.

# Litsenziya

MIT
