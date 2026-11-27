# Application-scoped telemetry lifecycle — 2026-11-27

## Topilmalar

Server barcha telemetriya handlerlarida modul singleton’ini o‘qir edi. U
`create_app()` driveriga ulanmagan va lifespan’da polling boshlanmagan.
Natijada bir serverdagi `/api/telemetry/simulate` ikkinchi yangi serverga ham
ko‘rinardi; kollektor driver’siz qolganda demo generatorga tushardi.

Reproduksiya alohida vaqtinchalik project/results kataloglarida bajarildi:
A serverida bitta namuna yaratildi; hali tarmog‘i ishga tushmagan B serverida
ham 1 ta oqim ko‘rindi va PCAP 138 bayt qaytardi.

## O‘zgarishlar

- `create_app` driver+bus bilan alohida TelemetryManager yaratadi va uni
  `app.state.telemetry`da saqlaydi. Barcha telemetry REST/WS/Prometheus handlerlari
  shu obyektga ulanadi. Standalone Python singleton/fallback API saqlanadi.
- Server lifespan’i polling’ni boshlaydi va shutdown’da `aclose()` bilan
  tugashini kutadi. `asyncio.to_thread` blocking collectorni event loop’dan
  ajratadi. Graceful stop thread’dagi kollektorni cancel qilib tashlamaydi;
  in-flight ish tugamaguncha driver stop bajarilmaydi.
- Polling driver lock’ini oladi. Project nomi yoki `started_at` o‘zgarsa
  barcha tegishli telemetriya holati tozalanadi; getterlar ham shu tekshiruvni
  bajaradi. Same-generation live edit tarixni saqlaydi.
- To‘xtagan yoki networksiz real driver demo fallback yaratmaydi.
  Model/kernel namunalarida provenance tag bor. `/simulate` o‘quv/test uchun
  to‘xtagan serverda ham aniq chaqirilganda ishlaydi.
- Bo‘sh PCAP ichiga sintetik HTTP frame qo‘shish olib tashlandi. Yo‘q oqim
  404, noto‘g‘ri limit 422; 1..1000 yozuv limiti bulk eksportga ham qo‘llanadi.
- WebSocket boshlang‘ich snapshot o‘qishi ham event loop’dan tashqarida;
  sender task’i unsubscribe oldidan await qilinadi.

## Versiya va chegaralar

Ubuntu: `user@100.73.187.66`.
Asos: `0d87622`; branch: `fix/telemetry-app-lifecycle`.
Worktree: `~/mininet-worktrees/telemetry-app-lifecycle`.
Python: `/home/user/v312/bin/python`, 3.12.

Asosiy repo’da boshqa saqlanmagan tahrirlar bor; ularga va Mac’dagi tahrirlarga
tegilmadi. Yangi branch oldingi save/installer/Studio/retention/kernel counter
commitlarini ham o‘z ichiga oladi. Xizmat qayta ishga tushirilmadi va branch
GitHub’ga push qilinmadi.

## Tekshiruvlar

18 ta yangi test: server/driver/bus isolation, Prometheus va WebSocket scope,
stopped driver, explicit simulation source, lifespan, project/restart reset,
live edit, to‘liq state reset, real-driver fallback guard, lock ownership,
PCAP empty/404/limits hamda async shutdown/off-loop polling/idempotence/retry.

Real driver kollektor yo‘li test dublari bilan tekshirildi; Mininet tarmog‘i
ishga tushirilmadi. Source tag butun telemetriya pipeline’ining ilmiy
kalibrlanishi yoki eski SLA estimatorining aniqligi tekshirildi degani emas.

Targeted suite: **141 passed, 30 subtests passed**.
To‘liq regression: **1444 passed, 1 skipped, 1478 subtests passed**, 55.08 s.
Skip — opt-in live server sinovi; 5 ta dependency deprecation ogohlantirishi
bor, test xatosi yo‘q.

```bash
python -m unittest lab.tests.test_telemetry_lifecycle -v
python -m pytest lab/tests ml -q --ignore-glob='lab/tests/real_*'
```

Full log: `/tmp/netlab-telemetry-lifecycle-full-20261127.log`.
Python kompilyatsiyasi va `git diff --check` ham o‘tdi.
