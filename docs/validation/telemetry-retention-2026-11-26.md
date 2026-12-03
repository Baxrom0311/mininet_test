# TCP telemetriya retention — 2026-11-26

## Muammo

Har bir TCP oqimining sample deque’i cheklangan bo‘lsa ham, oqimlar lug‘ati
cheklanmagan edi. Oqim uzilgach uning tarixi, throughput’i va statistikasi
cheksiz saqlanardi. Reproduksiya: 1500 ta noyob `CLOSE` holatli oqim kiritilgach,
1500 ta yozuv `get_active_streams()` natijasida qoldi.

## Natijaviy xatti-harakat

- Standart holatda ko‘pi bilan 512 oqim, har biriga 200 namuna.
- 300 soniya yangi namuna olinmagan oqim keyingi poll/ingest/read paytida chiqariladi.
- Chegara to‘lganda oxirgi namuna kelganiga eng ko‘p vaqt bo‘lgan oqim chiqariladi.
- Yangi namuna bor oqimni yangilaydi; oddiy UI/API o‘qishi muddatni uzaytirmaydi.
- Producer timestamp’i o‘rniga lokal monotonic qabul vaqti ishlatiladi.
- Oqim qaytsa yangidan tarix boshlanadi; shu orada saqlanayotgan faol oqimning
  sample ring-buffer’i saqlanadi.
- Retention cheklovi va chiqarish hisoblagichlari stats API’dagi `retention`
  obyektida ko‘rinadi. Reset tarix va ushbu hisoblagichlarni tozalaydi.
- Streams/detail/stats, Prometheus, WebSocket init va bulk PCAP yo‘li retention’ga
  amal qiladi. Bulk PCAP ichki `_streams` lug‘atini to‘g‘ridan-to‘g‘ri o‘qimaydi.

Bu TCP histories chegarasi. DPI oqim trackingi va boshqa kollektorlarning barcha
xotirasini chegaraladik degan da’vo yo‘q. Mavjud `active_streams_count` nomi
API mosligi uchun saqlandi: u saqlangan yaqinda ko‘rilgan oqimlar soni bo‘lib,
faqat ESTABLISHED soketlar soni yoki umrbod trafik jami emas. CLOSE yozuvi ham
qisqa muddatli post-mortem tekshiruv uchun retention muddati ichida saqlanishi mumkin.

## Muhit

- Host: `user@100.73.187.66`.
- Asos: `a6a9622` (Studio native Linux SSH qo‘llovi).
- Branch: `fix/telemetry-retention`.
- Worktree: `~/mininet-worktrees/telemetry-retention`.
- Python: `/home/user/v312/bin/python` (3.12).

## Testlar

13 yangi regression testi: capacity eviction, hot-stream refresh, idle expiry,
producer clock skew, read-only so‘rovlar, empty real poll, returning stream,
per-stream ring limit, reset, invalid configuration, parallel ingest/read,
REST/Prometheus va bulk PCAP integratsiyasi. To‘liq suite’da umumiy singleton
mockining testlararo holati topilib, ikki import yo‘li ham izolyatsiyalandi;
Prometheus assertion’i expiry’dan oldin ham oqim borligini tekshiradi.

Focused unittest: **55 passed**.
Oldingi telemetriya testlari bilan navbatma-navbat pytest: **51 passed,
16 subtests passed**. Testlar tarmoq namespace yoki Mininet yaratmaydi.

```bash
python -m unittest lab.tests.test_telemetry_retention -v
python -m pytest lab/tests ml -q --ignore-glob='lab/tests/real_*'
```

## Alohida xotira fixture’i

Bir xil 10 000 noyob TCP oqimi, `history_len=3`, SLA/video/queue kollektorlarisiz.
Modullar import qilingach tracemalloc ishga tushirilgan, GC’dan keyingi retained
Python allocation o‘lchangan. Oldingi versiya `git show HEAD:lab/telemetry/manager.py`
(`a6a9622`) orqali alohida subprocess’da yuklangan.

| Holat | Saqlangan oqimlar | Python traced current bytes | Traced peak bytes | Kiritish vaqti |
|---|---:|---:|---:|---:|
| Oldin | 10 000 | 11 839 338 | 11 839 882 | 0.065 s |
| Keyin | 512 | 672 808 | 715 232 | 0.091 s |

Bu server RSS yoki haqiqiy trafik benchmarki emas. Natija faqat ushbu TCP history
fixture’ida xotira o‘sishi to‘xtaganini ko‘rsatadi; kiritish vaqti biroz oshgan.
Raw natija: `/tmp/netlab-telemetry-retention-benchmark-20261126.json`.

Asosiy `~/mininet_test`, boshqa worktree’lar va Mac’dagi saqlanmagan tahrirlarga
tegilmadi. Xizmat qayta ishga tushirilmadi, branch push qilinmadi.

## Yakuniy regression natijasi

Barcha unit testlar: **1406 passed, 1 skipped, 1464 subtests passed**, 50.71 s.
Skip — opt-in jonli server sinovi; 5 ta dependency deprecation ogohlantirishi
bor, test xatosi yo‘q. Log: `/tmp/netlab-telemetry-full-20261126.log`.
Python kompilyatsiyasi va `git diff --check` ham o‘tdi.
