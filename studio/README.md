# Network Studio — vizual boshqaruv ilovasi

Masofaviy ishga tushirishlar `/tmp/netlab-studio/<run_id>/data` ichida ajratiladi;
muvaffaqiyat faqat shu run’ning exit kodi 0 va dataset mavjudligi bilan aniqlanadi.
Stop butun process group’ga SIGTERM yuboradi, UI cancelled holatini jarayon tugagach
ko‘rsatadi. Natijalar importida run ID katalog nomiga kiradi va xavfsiz tar filteri
ishlatiladi (Python 3.12+). SSH server kaliti oldindan ishonchli `known_hosts`da
bo‘lishi kerak; noma’lum kalit avtomatik qabul qilinmaydi.

Cisco DNA Center / Packet Tracer uslubidagi **desktop ilova** (alohida oyna,
brauzer emas): topologiyani vizual qurish, simulyatsiyani serverda ishga
tushirish, yig'ilgan ma'lumotni jonli ko'rish va tahlil qilish — hammasi bitta
oynada, glass/neon dizaynda, **kun-tun mavzu** bilan.

pywebview (native WebKit oynasi) + HTML/CSS/JS frontend + Python backend. Barcha
mavjud simulyator modullari (`routing`, `topologies`, `analytics.data`) qayta
ishlatiladi — Studio ularning ustidagi vizual qatlam.

## O'rnatish

```bash
pip install -r studio/requirements.txt
```
(macOS'da pyobjc avtomatik o'rnatiladi. Agar `tkinter` kabi Tk kerak bo'lmasa —
Studio Tk ishlatmaydi, faqat WebKit.)

## Ishga tushirish

```bash
python3 studio/studio.py
# yoki repo tubidan:
python3 -m studio.studio
```

## Ekranlar

- **Boshqaruv paneli** — KPI plitalar, dataset tanlash, mini-grafiklar, so'nggi runlar.
- **Topologiya quruvchi** — sichqoncha bilan switch/host qo'shish, ulash, sozlash,
  tekshirish va saqlash. Saqlangan topologiya `custom_topologies/`ga yoziladi va
  `--topology <nom>` orqali real simulyatsiyada ishlatiladi.
- **Analitika** — Routing / Anomaliya / DNS / QoS grafiklari + erkin SQL so'rov (DuckDB).
- **Simulyatsiya** — topologiya/rejim/duration/seed tanlab, **serverda** (SSH orqali)
  ishga tushirish, jonli progress + log, natijani import qilish.
- **Sozlamalar** — SSH server (host/user/parol/server turi/WSL distro/repo yo'li), standart
  qiymatlar, mavzu. "Ulanishni tekshirish" tugmasi.

## Muhim

- **Simulyatsiya serverda ishlaydi** — Mininet haqiqiy Linux kernel talab qiladi,
  shuning uchun Studio Mac'da ishlaydi-yu, `light_simulation.py`ni WSL/Ubuntu
  serverda SSH orqali ishga tushiradi. Server ma'lumotlari Sozlamalarda.
- `studio/config.json` (SSH paroli bo'lishi mumkin) **git'ga yozilmaydi** (gitignore).
- Barcha frontend offline — tashqi kutubxona/CDN yo'q.

## Oddiy Ubuntu / Linux SSH serveri

Sozlamalarda **Server turi → Ubuntu / Linux (SSH)** ni tanlang va server hosti,
foydalanuvchisi, paroli hamda repo’ning absolyut yo‘lini kiriting (masalan,
`/home/user/mininet_test`). Bu rejim WSL yoki Windows diskini talab qilmaydi:
buyruqlar Bash orqali, dataset arxivi esa to‘g‘ridan-to‘g‘ri SFTP orqali olinadi.
Importning vaqtinchalik arxivlari muvaffaqiyatda ham, xatoda ham tozalanadi.

Yangi konfiguratsiyalarda Linux rejimi standart. Oldingi konfiguratsiyalar
`ssh_transport` maydonisiz saqlangan bo‘lsa, WSL rejimi avtomatik saqlanadi.
Windows OpenSSH serveri uchun **Windows + WSL** va distributiv nomini tanlang.
`studio/config.json` qiymati: `"ssh_transport": "linux"` yoki `"wsl"`.

SSH foydalanuvchisi real simulyatsiya uchun zarur root huquqlariga ega bo‘lishi
kerak; Studio avtomatik `sudo` qilmaydi. Ulanish testi huquq yoki Mininet
prerequisite’lari mavjudligini tasdiqlamaydi. SSH host kalitini oldindan tekshirib,
`known_hosts`ga qo‘shish talabi ikkala rejimda ham saqlanadi.

## Transport tekshiruvlari

```bash
python -m unittest lab.tests.test_studio_transport -v
# Ixtiyoriy brauzer tekshiruvi: Playwright + Chromium o‘rnatilgan muhitda
python studio/tests/settings_browser.py
```

Backend regression testlari haqiqiy Bash/tar va vaqtinchalik datasetlardan
foydalanadi; SSH/SFTP test dublari bilan almashtirilgan. Brauzer testi
Linux/WSL tanlash, maydonlar ko‘rinishi, saqlash va ulanish testi parametrlarini
tekshiradi. Brauzer testi serverga ulanmaydi va Mininet ishga tushirmaydi.
