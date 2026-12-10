# Kernel counter namespace isolation — 2026-11-26

## Topilgan xato

`EBPFTracker.collect_kernel_drops()` barcha hostlar uchun bitta oldingi netstat
snapshot’ini ishlatardi. h1’da TCPTimeouts=1, h2’da TCPTimeouts=100 bo‘lib,
qiymatlar o‘zgarmasa ham h1 → h2 → h1 → h2 polling ikki soxta RTO_TIMEOUT
drop yozuvini chiqardi. Birinchi h2 snapshot’i ham h1 bilan solishtirilardi.

## Tuzatish

Baseline har node nomi uchun alohida saqlanadi; node obyekti/PID almashganda
qayta boshlanadi. Missing yoki failed snapshot eski hisoblagichni nol bilan
almashtirmaydi. Pasaygan hisoblagich yangi baseline bo‘ladi, keyingi ayirma
shundan olinadi. Faqat haqiqiy musbat o‘sishda hodisa chiqadi.

Yangi source metadata: `node`, `source`, `counter`, `count`.
Timeout alohida `tcp_timeout` yozuvi bo‘ladi, packet-drop sifatida chiqarilmaydi.
Proc hisoblagichi aniq source/destination oqimini bilmagani uchun mavjud
zero-valued endpointlar saqlangan. `count` yig‘ma delta; bitta yozuvni bitta
paket yo‘qotish deb talqin qilib bo‘lmaydi.

Baselinelar OrderedDict’da ko‘pi bilan 1024 node uchun saqlanadi; eski yozuv
chiqarilsa keyingi snapshot baseline bo‘ladi. History/callback holati lock
bilan himoyalangan; callbacklar tracker lock’i qo‘yib yuborilgach chaqiriladi.
Reset baseline va history’ni tozalaydi, callback registratsiyasini saqlaydi.
TelemetryManager.reset ham kernel kollektorini tozalaydi.

Node’da `cmd` bo‘lmasa kollektor local host `/proc`iga fallback qilmaydi.
`TcpExt` header va values protokoli mos bo‘lmasa satrlar rad etiladi.

## Ishchi muhit

- Ubuntu: `user@100.73.187.66`.
- Asos: `4f64478` (TCP history retention).
- Branch: `fix/kernel-counter-isolation`.
- Worktree: `~/mininet-worktrees/kernel-counter-isolation`.
- Python: `/home/user/v312/bin/python`, 3.12.

## Tekshiruvlar

20 yangi test quyidagilarni qamrab oladi: o‘zgarmagan turli hostlar, aniq delta,
first snapshot, counter reset, missing/partial/invalid values, node/PID almashishi,
baseline capacity, reset+callback, legacy manual records, parallel history,
node command parseri, non-text javob, host fallback rad etilishi va protokol
satrlari mosligi. Yangi va mavjud telemetry/retention testlari: **52 passed**
(parser uchun keyin qo‘shilgan 4 testdan oldingi focused natija).
Alohida yangi suite: **20 passed**.

```bash
python -m unittest lab.tests.test_kernel_counter_isolation -v
python -m pytest lab/tests ml -q --ignore-glob='lab/tests/real_*'
```

Ubuntu’ning haqiqiy `/proc/net/netstat` fayli root huquqisiz o‘qildi:
TCPTimeouts/TCPFastRetrans mavjudligi, first-poll baseline va keyingi hodisa
metadata kontrakti tekshirildi. Mininet network namespace yaratilmagan.
Bu actual eBPF probe attach yoki FRR trafik sinovi emas.

Asosiy loyiha nusxasi, boshqa worktree va Mac’dagi saqlanmagan tahrirlar
saqlandi. Ishlayotgan xizmat qayta ishga tushirilmadi; GitHub’ga push qilinmadi.

## Yakuniy natija

To‘liq pytest: **1426 passed, 1 skipped, 1475 subtests passed**, 153.61 s.
Skip — opt-in jonli server testi. 5 ta dependency deprecation ogohlantirishi
bor, test xatosi yo‘q. Log: `/tmp/netlab-kernel-full-20261126.log`.
`git diff --check` va o‘zgargan Python fayllari kompilyatsiyasi o‘tdi.
