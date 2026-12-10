# Ubuntu runtime hardening — 2026-11-26

## Ishchi holat

Ish `user@100.73.187.66` kompyuterida, `6108372` asosidan boshlangan
`fix/ubuntu-runtime-hardening` branchida bajarildi. Alohida ishchi katalog:
`~/mininet-worktrees/ubuntu-runtime-hardening`.
Asosiy `~/mininet_test` katalogi va Mac’dagi saqlanmagan tahrirlar o‘zgartirilmadi.

Oldingi `4893c7b` parallel save tuzatishi yangi kodda yo‘q edi. U `3551c82`
commit sifatida moslashtirildi: yangi server importlari va barcha unit testlarni
avtomatik topadigan amaldagi pytest CI saqlandi. Eski alohida CI bosqichlari
qaytarilmadi. Parallel saqlashning 5 regression testi yangi serverda o‘tdi.

## Installer o‘zgarishlari

- Requirements faylining absolyut yo‘li skript boshida aniqlanadi.
- Mininet apt orqali topilmasa, git checkout alohida vaqtinchalik katalogda
  yaratiladi va muvaffaqiyatda ham, xatoda ham tozalanadi. Chaqiruvchining cwd’i
  saqlanadi; oldingi umumiy `/tmp/mininet` katalogi o‘chirilmaydi.
- `/data` egasi qat’iy `ubuntu:ubuntu` o‘rniga `sudo` chaqirgan foydalanuvchi va
  uning primary guruhi bo‘ladi. Bevosita root chaqiruvida root ishlatiladi.
- `NETLAB_DATA_USER` orqali egani aniq tanlash mumkin. Noma’lum foydalanuvchi
  tizim paketlari o‘zgartirilishidan oldin rad etiladi.
- Faqat boshqariladigan `/data` kataloglari egasi o‘zgaradi; mavjud fayllarga
  rekursiv chown qo‘llanmaydi.

## Tekshiruv usuli

Python 3.12.16: `/home/user/v312/bin/python`.
Installerning 7 regression testi skriptning boshqaruv oqimini Bash’da bajaradi,
ammo apt, git, pip, chown, sysctl va xizmat buyruqlari stub qilinadi. Faqat root
tekshiruvi va absolyut yozish manzillari vaqtinchalik sandboxga moslashtiriladi.
Haqiqiy paket o‘rnatish yoki tizim sozlamalarini o‘zgartirish bajarilmadi.

Tekshirilgan holatlar: apt muvaffaqiyati, git fallback, bo‘shliqli repo yo‘li,
foydalanuvchi/guruh tanlash, root, egani override qilish, noma’lum ega,
git yoki source-install xatosida cleanup va non-root rad etilishi.

```bash
bash -n install_light.sh
/home/user/v312/bin/python -m unittest lab.tests.test_light_installer -v
/home/user/v312/bin/python -m pytest lab/tests ml -q --ignore-glob='lab/tests/real_*'
```

Real Mininet tarmog‘i va installer tizimga qo‘llanmadi. Testlar hamda kod
alohida worktree’da; o‘zgarishlar GitHub’ga push qilinmagan.

## Yakuniy natija

- To‘liq `lab/tests` + `ml` pytest: **1378 passed, 1 skipped**, qo‘shimcha
  **1443 subtest passed**, 50.55 soniya.
- Skip — opt-in jonli server testi (`NETLAB_LIVE_SERVER` yoqilmagan).
- 5 ta kutubxona deprecation ogohlantirishi bor; test xatosi yo‘q.
- `bash -n`, o‘zgargan Python fayllari kompilyatsiyasi va `git diff --check` o‘tdi.
- Test logi: `/tmp/netlab-runtime-regressions-20261126.log`.
