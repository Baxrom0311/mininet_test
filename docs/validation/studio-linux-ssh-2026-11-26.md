# Network Studio: native Ubuntu SSH — 2026-11-26

## Muammo va yechim

Studio barcha SSH buyruqlarini `wsl -d ... -- bash ...` orqali yuborar, dataset
importida `/mnt/c/Users/...` va `C:/Users/...` yo‘llariga tayanar edi. Oddiy
Ubuntu OpenSSH endpointida bu buyruqlar ishlamasdi.

`ssh_transport` sozlamasi qo‘shildi: `linux` yoki `wsl`.
Linux buyruqlari shell-safe base64 payload bilan Bash orqali bajariladi;
import arxivi to‘g‘ridan-to‘g‘ri SFTP bilan olinadi. WSL uchun Windows diskiga
oraliq nusxalash saqlangan. Import arxivlari har chaqiruvga noyob bo‘lib,
SSH/SFTP resurslari va vaqtinchalik arxivlar xatoda ham tozalanadi.
Bog‘lanish butunlay uzilsa, remote cleanup best-effort hisoblanadi.
Tar yo‘llari va fayl turlarining mavjud xavfsizlik tekshiruvi saqlangan.

Yangi konfiguratsiyalar Linux’dan boshlanadi. Oldingi konfiguratsiyalarda
transport maydoni yo‘q bo‘lsa WSL tanlanadi, boshqa sozlamani saqlash ham uni
Linux’ga o‘zgartirib yubormaydi. UI’da server turi tanlanadi va WSL distributivi
faqat kerak bo‘lganda ko‘rsatiladi.

## Versiya

- Kompyuter: `user@100.73.187.66`, Ubuntu.
- Asos: `d815f47` (`fix/ubuntu-runtime-hardening`).
- Branch: `feat/studio-linux-ssh`.
- Worktree: `~/mininet-worktrees/studio-linux-ssh`.
- Python: `/home/user/v312/bin/python`, 3.12.

## Bajarilgan tekshiruvlar

1. **15 ta yangi backend regression testi o‘tdi**. Native shell quoting,
   Unicode va newline, exit status, eski WSL argv, konfiguratsiya migratsiyasi,
   SFTP import, takroriy import, xatoda cleanup va xavfli tar memberlari tekshirildi.
2. Eski runtime safety suite: **13 ta test o‘tdi**.
3. Barcha unit testlar: **1393 passed, 1 skipped, 1448 subtests passed**,
   64.99 soniya. 5 ta dependency deprecation ogohlantirishi bor.
4. Chromium/Playwright: yangi Linux va eski WSL konfiguratsiyasi uchun UI
   selection, visibility, save va connection-test payload tekshirildi;
   JavaScript xatosi yo‘q. Birinchi browser sinovida CSS `hidden` atributini
   bosib ketishi topildi va tuzatildi; qayta sinov o‘tdi.
5. Studio tuzgan native buyruq Mac → Ubuntu haqiqiy SSH ulanishida bajarildi:
   `studio-native-ssh-ok` va `Linux` javobi olindi.
6. Ubuntu loopback OpenSSH’ga **haqiqiy Paramiko SSH + SFTP** bilan ulanildi.
   Tasodifiy run ID uchun yaratilgan kichik sun’iy dataset import qilindi,
   metadata/CSV aynan tengligi va remote/local arxivlar tozalangani tekshirildi.
   Hostning public SSH kaliti faqat vaqtinchalik known_hosts fayliga yuklandi;
   persistent host trust yoki akkaunt sozlamalari o‘zgartirilmadi. SSH paroli
   getpass orqali olindi, test fayliga yozilmadi.

```bash
python -m unittest lab.tests.test_studio_transport -v
python studio/tests/settings_browser.py
python -m pytest lab/tests ml -q --ignore-glob='lab/tests/real_*'
```

Full regression logi: `/tmp/netlab-studio-full-20261126.log`.
Yangi backend test logi: `/tmp/netlab-studio-transport-20261126.log`.
Python kompilyatsiyasi, JavaScript `node --check` va `git diff --check` o‘tdi.

## Chegaralar

Haqiqiy Windows/WSL serverida sinov bajarilmadi; u yo‘lning argv, import va
cleanup kontrakti test dublari bilan tekshirildi. Mininet simulyatsiyasi bu
transport tekshiruvida ishga tushirilmadi. Real simulyatsiya uchun SSH
foydalanuvchisiga root huquqlari kerak; Studio avtomatik sudo qo‘shmaydi.

Asosiy `~/mininet_test` nusxasi va Mac’dagi saqlanmagan o‘zgarishlar saqlandi.
Ushbu o‘zgarishlar alohida branchda; ishlayotgan xizmatga qo‘llanmagan va
GitHub’ga push qilinmagan.
