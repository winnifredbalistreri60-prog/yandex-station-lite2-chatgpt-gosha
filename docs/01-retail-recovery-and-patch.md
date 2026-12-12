# Шаг 1. Восстановление `retail` (`ubi0:rootfs`), патч CA, SSH и постоянная защита от OTA

## 1. Почему колонка зависала и сбрасывалась после перезагрузки

В `factory-10` (`0.10.1.8.2916999080.20250307.factory-10.factory`) диагностика показала:

```sh
cat /proc/cmdline      # rootfstype=ramfs
fw_printenv            # reboot_mode=kernel_panic, boot_to_recovery=0, upgrade_step=2
ubinfo -a              # ubi0_0 ("rootfs", 72.1 MiB) на mtd3 ("system")
cat /sys/class/ubi/ubi0_0/upd_marker   # 1 (damaged volume)
```

Первые 50+ PEB раздела `mtd3` были стёрты (`0xff`), а дальше лежали обрывки старой `UBIFS`. При каждом включении загрузчик пытался запустить `storeboot` с `ubi0:rootfs`, ловил `kernel_panic` и откатывался в `mtd6` (`recovery` = `factory-10` в RAM). Все правки в `/etc` и настройки сбрасывались при следующем отключении питания.

---

## 2. Сеть роутера (ImmortalWrt) и локальный `eQuasar`

Для изоляции колонки от остальной домашней сети использована отдельная Wi-Fi-сеть `Station-Setup`:
- На роутере OpenWrt/ImmortalWrt (`192.168.6.1`, пароль `<ROUTER_PASSWORD>`): выделенный интерфейс/бридж `192.168.7.0/24` без доступа к основной LAN.
- **Диапазон 2.4 ГГц (`MT7981_1_1`):** после переноса с 5 ГГц на 2.4 ГГц уровень сигнала вырос с `-82 dBm` (потери пакетов, `DE-AUTH reason=3`) до `-62..-68 dBm` при 0% потерь.
- **DNS и `eQuasar` на ПК (`192.168.6.113`):**
  - `station-dns` (`dnsmasq` на `:5354`) направляет `quasar.yandex.net`, `quasar.yandex.ru`, `scbh.yandex.net` на локальный `eQuasar` (без AAAA-записей).
  - `eQuasar` (`nginx` на `:8081` и `:8443` с цепочкой `eMudhra EM OV TLS CA - G3C` / `AAA Certificate Services`) отдаёт `{"hasUpdate":false}` на `/check_updates` и включает сетевой ADB в `/get_sync_info`, проксируя остальные запросы.

---

## 3. Резервные копии перед записью во флеш

Перед любыми операциями с NAND через `adb` сняты полные копии разделов с проверкой SHA-256 на обеих сторонах (у нас `exec-out` обрывался, поэтому использовались `dd` в `/tmp` на колонке + `adb pull`):

```sh
for n in 0 1 4 2 6; do
  adb shell "dd if=/dev/mtd${n}ro of=/tmp/mtd$n.bin bs=131072 2>/dev/null; sha256sum /tmp/mtd$n.bin"
  adb pull /tmp/mtd$n.bin ./mtd$n.bin
  adb shell "rm -f /tmp/mtd$n.bin"
done
adb shell fw_printenv > uboot-env.txt
adb shell cat /proc/mtd > proc-mtd.txt
```

Разметка `plum`:
- `mtd0` — `bootloader` (`bl2`)
- `mtd1` — `tpl`
- `mtd2` — `boot` (ядро `4.9.113` `ANDROID!`, размер ядра `5916672` байт — уже присутствовало от прежнего обновления!)
- `mtd3` — `system` (`ubi0:rootfs`)
- `mtd4` — `nv` (`/tee`, ключи/калибровки)
- `mtd5` — `bkupgrade` (`ubi1:bkupgrade` → `/bkupgrade`, сюда же указывает симлинк `/data -> /bkupgrade/data`)
- `mtd6` — `recovery` (`factory-10`)

---

## 4. Получение официального `rootfs.ubifs` и безопасная запись

Выбрана официальная сборка **`0.369.1.50.4794654278.20261021.133`** (~68 МБ, CRC32 `4091009982`), так как она подтверждена для Alisa Voice и инструкции `hackalice.me`.

1. Пакет скачан с официального S3 и загружен в `/tmp/ota.enc` (RAM).
2. Расшифрован на колонке через TEE-утилиту:
   ```sh
   yandex-ota-decrypt /tmp/ota.enc /tmp/ota.dec
   mkdir -p /tmp/swr && cd /tmp/swr
   cpio -idm sw-description sw-description.sig rootfs.ubifs < /tmp/ota.dec
   ```
3. Проверены контрольные суммы и подпись:
   - SHA-256 `rootfs.ubifs`: `658f2d5d64e7c8a265b22b6cfe9c4a8ee6d37b2755ab9d4064ead2c7bb221141`.
   - RSA-PSS подпись (проверена на ПК и на колонке):
     ```sh
     openssl dgst -sha256 -sigopt rsa_padding_mode:pss -verify swupdate-public.pem -signature sw-description.sig sw-description
     # Verified OK
     swupdate -n -v -k /etc/swupdate-public.pem -i /tmp/ota.dec
     # [swupdate_verify_file] : Verified OK
     ```
4. **Почему не запускали полный `swupdate`:** в `sw-description` этого OTA присутствуют скрипты прошивки `u-boot` (`mtd0` и `mtd1`). Чтобы не рисковать «кирпичом» при записи загрузчика, записали **только** `rootfs.ubifs` в уже пустой/повреждённый том `/dev/ubi0_0`:
   ```sh
   ubiupdatevol /dev/ubi0_0 /tmp/swr/rootfs.ubifs
   cat /sys/class/ubi/ubi0_0/upd_marker   # 0
   cat /sys/class/ubi/ubi0_0/corrupted    # 0
   rm -rf /tmp/swr /tmp/ota.dec
   ```
   *(Проверка `mtd2.bin` подтвердила, что ядро на `mtd2` уже из серии `4.9.113`, совпадающей с модулями `/lib/modules/4.9.113` внутри `rootfs.ubifs`.)*

---

## 5. Патчи до первой перезагрузки (`/mnt/retail`)

Не выходя из `factory-10`, смонтировали новый том:

```sh
mkdir -p /mnt/retail
mount -t ubifs -o rw ubi0:rootfs /mnt/retail
```

Перед любыми правками оригиналы файлов `ca-certificates.crt`, `launch.json`, `ota_script.pub` и `device_ota_update.sh` скопированы на ПК и в `/data/opt/backup/*.orig`.

### 5.1. Патч CA-бандла (`hackalice.me/start/retail-ca/`)
Использован `retail-ca-certificates-with-aaa.pem` (123 сертификата, с корнем `AAA Certificate Services`):

```sh
TARGET=/mnt/retail/system/vendor/quasar/certs/ca-certificates.crt
cp -a "$TARGET" "$TARGET.orig"
cp /tmp/retail-ca.crt "$TARGET"
chmod 0644 "$TARGET" && chown 0:0 "$TARGET"
sha256sum "$TARGET"
# Ожидается: 5b62f4434ecee31e1e0dfbd57a50fce15be54c4fdfc0f4ccc4a140f0c88f68db
```

### 5.2. Постоянная блокировка OTA
1. `/mnt/retail/system/vendor/quasar/ota_script.pub` — заменён на фиктивный RSA-ключ (любой OTA-пакет не пройдёт проверку).
2. `/mnt/retail/system/vendor/quasar/device_ota_update.sh` — заменён на [configs/device_ota_update.sh](../configs/device_ota_update.sh) (`exit 0`, права `0755`).
3. `/mnt/retail/system/vendor/quasar/launch.json` — из списка `nodes[0].tasks` удалена задача `--updatesd`.

### 5.3. Постоянный SSH (`dropbear`) и маркеры ADB
1. Статические ARM-бинарники `dropbear` и `dropbearkey` (из `Marker284/yandex-station-binaries`) размещены в `/data/opt/bin/`, сгенерирован ключ хоста `/data/opt/etc/dropbear/hk_ed25519`.
2. Установлен init-скрипт [configs/S99zdropbear](../configs/S99zdropbear) в `/mnt/retail/etc/init.d/S99zdropbear` (`0755`, порт `2222`).
3. В `/data/quasar/` (путь подтверждён по `/mnt/retail/system/vendor/quasar/adb_options.inc`) закреплены маркеры сетевого ADB:
   ```sh
   mkdir -p /data/quasar
   touch /data/quasar/activate_adb_quasmodrom /data/quasar/activate_network_adb
   chattr +i /data/quasar/activate_adb_quasmodrom /data/quasar/activate_network_adb
   ```

---

## 6. Переключение U-Boot и проверка

```sh
fw_setenv upgrade_step 1
fw_setenv boot_to_recovery 0
fw_printenv upgrade_step boot_to_recovery
sync
mount -o remount,ro /mnt/retail
umount /mnt/retail
sync
reboot
```

После перезагрузки (включая повторный тест с выключением питания):
- `mount | grep ' / '` → `ubi0:rootfs on / type ubifs (ro,relatime)`
- `uname -r` → `4.9.113`
- Колонка сама подключается к `Station-Setup`, проходит в `eQuasar` с версией `0.369.1.50.4794654278.20261021.133`, отвечает штатная «Алиса», а по `:2222` (SSH) и `:5555` (ADB) доступен `uid=0(root)`. Процесс `updatesd` отсутствует.
