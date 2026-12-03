# Parallel loyiha saqlash — Ubuntu tekshiruvi, 2026-11-12

## Muhit va asos

- Ish Ubuntu kompyuterida bajarildi: `user@100.73.187.66`.
- Asos: `8e5e08f` — POX va masofaviy SDN kontrollerlari qo‘shilgan server nusxasi.
- Branch: `fix/atomic-project-save`.
- Ishchi nusxa: `~/mininet-worktrees/atomic-project-save`.
- Python: `/home/user/v312/bin/python`, 3.12.16.
- Asosiy `~/mininet_test` main branchidagi foydalanuvchining 3 qo‘shimcha commiti saqlandi.

## Xato va tuzatish

Bir loyiha ikki oynadan parallel saqlanganda ikkala so‘rov bir xil
`<name>.json.tmp` fayliga yozardi. `os.replace` oldiga ikki so‘rovli barrier
qo‘yilgan reproduksiyada bittasi HTTP 200, ikkinchisi HTTP 500 qaytardi.
Yozish/serialization/replace xatolarida vaqtinchalik fayl ham qolardi.

Endi har so‘rov loyiha papkasining o‘zida alohida `TemporaryDirectory` oladi.
JSON UTF-8 bilan yoziladi, fayl yopilgach `os.replace` bilan atomik e’lon qilinadi.
Xatolarda vaqtinchalik papka tozalanadi; oldingi saqlangan loyiha saqlanib qoladi.
Oddiy fayl yaratishdagi umask va API’ning `ok`/`warnings` kontrakti saqlanadi.

Bir vaqtdagi tahrirlarda oxirgi muvaffaqiyatli replace saqlanadi. Bu o‘zgarish
revision tekshiruvi yoki tahrirlarni birlashtirish mexanizmini qo‘shmaydi.

## Dalillar

Yangi 5 regression testi tuzatishdan oldin: **4 failed, 1 passed**.
Tuzatishdan keyin **67 test o‘tdi** (12.676 s):

```bash
/home/user/v312/bin/python -W ignore::DeprecationWarning -m unittest \
  lab.tests.test_project_save \
  lab.tests.test_project_validation \
  lab.tests.test_project_values \
  lab.tests.test_project_preparation \
  lab.tests.test_live_project_guards \
  lab.tests.smoke_project_inputs \
  lab.tests.test_sdn_controllers -v
```

Yangi testlar haqiqiy vaqtinchalik fayllar va HTTP so‘rovlaridan foydalanadi:
parallel save, qisman yozish xatosi, replace xatosi, birinchi saqlashda
serialization xatosi, UTF-8 matn va validatsiya ogohlantirishlari.
Ular CI’dagi project regression bosqichiga qo‘shildi.
`git diff --check` va o‘zgargan Python fayllari kompilyatsiyasi ham o‘tdi.

Sinov loyihalari va natijalari alohida vaqtinchalik kataloglarda saqlandi.
8080-portdagi real NetLab jarayoni qayta ishga tushirilmadi; real tarmoq yoki
foydalanuvchining loyihalari sinov uchun o‘zgartirilmadi. Ushbu branch hali
ishlayotgan serverga qo‘llanmagan va GitHub’ga push qilinmagan.
