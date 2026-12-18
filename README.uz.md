# NetLab

*English README: [README.md](README.md)*

Noldan yozilgan **C++23 diskret-hodisali tarmoq simulyatori** — OPNET Modeler 14.5 darajasidagi
funksionallik, butunlay o'z kodimizda. Hammasi [`sim/`](sim/) ostida.

> **Python chizig'i qayerda.** Bu repozitoriyda ilgari ikkinchi mahsulot ham turardi: **NetLab
> Real Mode** — Mininet + FRR + OVS ustida haqiqiy tarmoq emulyatsiyasi, SDN kontrollerlar va ML
> uchun dataset generatsiyasi (`lab/`, `studio/`, `analytics/`, `ml/` va ildizdagi Python
> modullari). U o'chirilmadi, **`legacy/python-netlab`** shoxiga ko'chirildi va o'sha yerda to'liq
> ishlaydi — barcha 428 Python fayli, eng oxirgi ishi bilan. `main` endi faqat simulyator trunki,
> chunki ikki mahsulotni bir shoxda ushlash hech kimga foyda bermayotgandi: ularning kodi,
> qurilishi, testlari va hatto tili ham umumiy emas.
>
> ```bash
> git switch legacy/python-netlab    # Python chizig'i, README'si bilan
> ```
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
| Interfeys | **6** kutubxona — `sim/ui/core` (tahrirlash qoidalari, Qt'siz), `sim/ui/app/frame` (Qt 6 oynasi), `sim/ui/app/canvas` (loyiha kanvasi), `sim/ui/app/run` (yugurish dialogi + natijalar ko'rinishi), `sim/ui/app/node` (tugun modeli muharriri) va `sim/ui/app/process` (jarayon modeli muharriri + kod oynasi) |
| Kod | **290 625** qator C++23, 1051 faylda |
| Testlar | **3296** test holati, **39** `ctest` to'plami — hammasi GCC 15 + ASan/UBSan ostida o'tadi |
| Hujjatlar | [`sim/docs/`](sim/docs/) da **50** spetsifikatsiya |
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

---

# Repozitoriya tuzilishi

| Yo'l | Nima |
|---|---|
| `sim/modules/` | 28 modul: yadro, vaqt, RNG, natijalar, model formati, protokollar |
| `sim/ui/` | interfeys: `core/` (Qt'siz tahrirlash qatlami) va `app/` (Qt 6 oynasi va muharrirlar) |
| `sim/docs/` | spetsifikatsiyalar — har bir modul va har bir validatsiya masalasi |
| `sim/validation/` | referens simulyator bilan solishtirish: holatlar va `.ref` fayllari |
| `sim/tools/` | yordamchi vositalar, `CONTRACT.md` qoidalarini tekshirish ham shu yerda |
| `CLAUDE.md` | repoda ishlash qoidalari |

`main` ildizida shundan boshqa hech narsa yo'q — bu ataylab.

## Shoxlar

- **`main`** — simulyator trunki. Har bir o'zgarish pull request orqali keladi.
- **`legacy/python-netlab`** — NetLab Real Mode (Mininet/FRR/OVS, studio, analytics, ml) ning
  to'liq va ishlaydigan uyi. 2026-12-12 da `main` dagi butun Python chizig'i shu shoxga ko'chirildi,
  shundan oldin shox 62 fayl orqada edi va u yetkazildi.
- **`sim/foundation`** — simulyator ishi birlashtiriladigan shox; `main` bilan tenglashtirib
  boriladi.
- **`mac/*`**, **`wip/*`** — arxiv shoxlar.

# Litsenziya

[Apache-2.0](LICENSE)
