# Яндекс Станция Лайт 2 (`plum`) · Retail + ChatGPT Voice + «Гоша» + Xray

Полное техническое руководство и исходный код локального детектора **«Гоша»** для автономной работы **ChatGPT Voice** на **Яндекс Станции Лайт 2** (`plum`, Amlogic AXG A113X) с сохранением штатной **«Алисы»**, постоянной защитой от OTA-обновлений и прямым маршрутом сервисов Яндекса мимо VPN.

## Итоговая конфигурация

- **Платформа:** `plum` (`amlogic, axg`, ядро `4.9.113 aarch64`, userspace `armhf`, Buildroot `2020.02.1`).
- **Постоянная прошивка (`ubi0:rootfs`):** официальная `retail 0.369.1.50.4794654278.20261021.133` с патчем CA-бандла по [hackalice.me](https://hackalice.me/start/retail-ca/).
- **Штатная «Алиса»:** полностью работает на встроенных споттерах, запросы к Яндексу идут напрямую (в обход VPN).
- **Нативный ChatGPT Voice:** [Alisa Voice 0.3.12](https://github.com/rison1337/Alisa-ChatGPT-voice-assistant) непосредственно на колонке (`maind` и `libyandex_evil.so` подтверждены точными хешами, `wrapped` формат).
- **Локальный wake-word «Гоша» / «Гоша, хватит»:** компактная свёрточная нейросеть на C (`detect` + `weights.bin`, 92 КБ, ~2% одного ядра CPU), перехватывающая аудиопоток после VQE без записи на диск и отправки в облако.
- **Индикация и дисплей:** при слове **«Гоша»** мгновенно (параллельно с подключением) вспыхивает зелёное кольцо на 450 мс, во время активного диалога с ChatGPT горит `pulse-green` (`active`), а отдельный аниматор дисплея ([display.c](gosha/display.c)) показывает на 7-сегментных часах спокойные дышащие глазки в режиме ожидания, волну по контуру при обдумывании, 4-полосный голосовой эквалайзер по реальному звуку речи (`audible_blocks`) при ответе и плавно возвращает точное время при выходе.
- **Встроенный Xray:** `VLESS + XHTTP + TLS` с `fwmark 0xa150` и раздельным роутингом (Яндекс и локальная сеть — `direct`, ChatGPT — через VLESS).
- **Доступ и защита:** постоянный **SSH (`dropbear` :2222)** по ключу, закреплённый сетевой **ADB (`:5555`, `chattr +i`)**, постоянное отключение **OTA** (`--updatesd` удалён, `ota_script.pub` и `device_ota_update.sh` заменены на заглушки), 100% автономный старт после отключения питания.

---

## Хронология и решённые проблемы

| Проблема | Причина | Решение |
|---|---|---|
| Колонка зависала и «отваливалась» после каждой перезагрузки (голубое кольцо, потеря Wi-Fi и настроек) | На `ubi0:rootfs` (`mtd3`) стоял флаг `upd_marker=1` (*damaged volume*): старое OTA оборвалось, при старте случался `kernel_panic` и откат в временный `factory-10` (`ramfs` из `mtd6`) | Записан только проверенный `rootfs.ubifs` из официального `0.369.1.50` через `ubiupdatevol` (не трогая загрузчик `mtd0`/`mtd1`, ядро `mtd2` и `recovery` `mtd6`), подробнее — [01-retail-recovery-and-patch.md](docs/01-retail-recovery-and-patch.md) |
| Слабый Wi-Fi 5 ГГц (`-82 dBm`, `CheckRxError!`, разрывы связи) | Высокое затухание на 5 ГГц в месте установки | Перевод выделенной сети `Station-Setup` на роутере ImmortalWrt в диапазон **2.4 ГГц** (сигнал `-62..-68 dBm`, 0% потерь) |
| Не откликалась на «Алису» и требовала экспериментальный режим в `factory-10` | В `factory-10` не было встроенных `spotter_models` и отличался формат `maind` | Переход на постоянный `retail 0.369.1.50` с проверенными `maind` / `libyandex_evil.so` и встроенными споттерами |
| Риск «кирпича» при полном `.swu`-обновлении | Официальный `.swu` перезаписывает загрузчик (`mtd0`, `mtd1`), при обрыве питания восстановление возможно только по USB | Загрузка в `factory-10`, распаковка `.swu` и точечная запись **только** `rootfs.ubifs` в `ubi0_0`, затем патч CA/OTA/SSH до первой перезагрузки |
| Трафик Яндекса не должен идти через зарубежный VPN | Общее перенаправление поломает или замедлит Алису/Кинопоиск/Музыку | Изоляция сокетов клиента через `mark.so` (`fwmark 0xa150`) + `sniffing` и `direct`-правила для доменов и подсетей Яндекса в `vless.json` |
| Детектор «Гоша» сначала не срабатывал, затем открывал чат ~4.2 с | Слишком строгий порог и шаг 80 мс; 600 мс блокирующей зелёной вспышки до `system("alisa-standalone open")` | Шаг 40 мс и порог открытия `0.84`; неблокирующий `fork()` + `execl()` параллельно с 450 мс зелёной вспышкой → открытие **~3.4–3.5 с** (STUN оставлен включённым, без него +1 с) |
| Фраза «Гоша, хватит» определялась на 1 кадре и не закрывала чат | Длинная фраза из двух слов помещалась в окно 1.29 с лишь на один шаг (уверенность `83–87%`) | Закрытие при активном чате переведено на срабатывание с 1 кадра `>= 0.80` (или 2 кадров `>= 0.72`) |
| В режиме ChatGPT на дисплее Лайт 2 оставались обычные часы | Встроенный `clock-eyes.sh` рассчитан только на Мини 3 (`bergamot`) | Написан [gosha/display.c](gosha/display.c): изоляция sysfs-файлов яркости через bind-mount, глазки, волна мысли, эквалайзер под реальную речь и возврат точных часов |

---

## Управление голосом и сенсорным диодом

- **«Алиса …»** — обычная Алиса (работает напрямую, мимо VPN).
- **«Гоша»** — мгновенная зелёная вспышка, открытие глаз на дисплее и запуск голосового чата с ChatGPT (`pulse-green`).
- **«Гоша, хватит»** — выход из ChatGPT и возврат в режим ожидания.
- Штатные резервные команды: «Алиса, открой чат», «Алиса, создай новый чат», «Алиса, закрой чат», «Алиса, открой предыдущий чат».
- **Сенсорный диод ([button.c](gosha/button.c), через `uinput` `gosha-touch`):**
  - **одиночное короткое нажатие:** переключение режима **Алиса ↔ Гоша** (ChatGPT);
  - **двойное нажатие** (интервал до 320 мс): **стоп / пауза** (если ChatGPT открыт — закрывает его, иначе отправляет штатное нажатие в `maind`);
  - **долгое удержание (от 0.8 с)** и **громкость `-` / `+`:** прозрачно передаются в `maind`.

---

## Полная автономность без ПК (`eQuasar` и `station-dns` больше не нужны)

После настройки постоянной прошивки `retail 0.369.1.50` колонка работает полностью самостоятельно: ПК можно выключать, а сама защита вшита на устройстве.

- **Почему локальный TLS-прокси `eQuasar` больше не нужен:**
  - служба `updatesd` полностью отключена (`--updatesd` удалён из `/system/vendor/quasar/launch.json` и `/data/opt/alisa-standalone/launch.bridge.json`), ключ `ota_script.pub` и `device_ota_update.sh` заменены заглушками, а `/bkupgrade/ota` занят обычным файлом;
  - в `ca-certificates.crt` сохранены все корневые сертификаты retail-сборки — колонка напрямую работает с `quasar.yandex.net` без локальной подмены TLS.
- **Защита доступа от облака (`activate_adb.sh` + `chattr +i` + `dropbear`):**
  - `SSH` (`dropbear :2222` через `S99zdropbear`) вообще не зависит от сервисов Яндекса;
  - в `/system/vendor/quasar/activate_adb.sh` добавлена защита, игнорирующая команду `deactivate` (второй слой поверх `chattr +i` на `/data/quasar/activate_adb_quasmodrom` и `/data/quasar/activate_network_adb`).
- **Резервный DNS и самовосстановление инвариантов (`S98zautonomy`):**
  - `/data/resolv.conf.tail` (симлинк `/etc/resolv.conf.tail`) добавляет резервные DNS `77.88.8.8` и `1.1.1.1` через штатный hook `dhcpcd`;
  - компактный init-скрипт [scripts/S98zautonomy](scripts/S98zautonomy) перед стартом `S99quasar` проверяет и при необходимости восстанавливает `/bkupgrade/ota`, `/data/resolv.conf.tail` и маркеры ADB;
  - на роутере в подсети колонки убраны переадресации DNS/HTTP/HTTPS на ПК (`station-dns` и `equasar` остановлены и сняты с автозапуска).
- **Аварийная открытая Wi-Fi точка после сброса (`Lite2-ADB-Rescue`):**
  - всё необходимое вшито прямо в корневой раздел `ubi0:rootfs` (`/usr/sbin/hostapd` из Debian `armhf`, микро-DHCPv4 сервер [scripts/rescue-dhcpd.c](scripts/rescue-dhcpd.c) на `5.4 КБ`, [scripts/rescue-ap.sh](scripts/rescue-ap.sh), [scripts/rescue-ap.conf](scripts/rescue-ap.conf) и `denyinterfaces p2p0` в `/etc/dhcpcd.conf`);
  - **активируется только при отсутствии настроенного Wi-Fi** (если в `/bkupgrade/data/wpa_supplicant.conf` нет ни одного блока `network=`, например после сброса к заводским): поднимает на интерфейсе `p2p0` открытую сеть `Lite2-ADB-Rescue` без пароля, раздаёт IP из `10.10.10.10–49` и держит открытым сетевой ADB на `10.10.10.1:5555`;
  - **автоматически выключается** (закрывает `hostapd`, `rescue-dhcpd` и кладёт `p2p0`), как только в `wpa_supplicant.conf` появляется настроенная Wi-Fi сеть. В обычной работе открытая точка доступа не вещает.
- **Автообновление VPN-подписки на самой колонке ([scripts/sub-update.sh](scripts/sub-update.sh), [scripts/https-get.c](scripts/https-get.c)):**
  - ссылка подписки хранится локально в `/data/opt/alisa-cli/sub.url` (`chmod 600`);
  - микро-утилита [scripts/https-get.c](scripts/https-get.c) (~8 КБ, использует штатный `libssl.so.1.1` со строгой проверкой сертификата и перебором всех DNS A-записей) позволяет качать HTTPS-подписки без BusyBox SSL; при блокировке прямого доступа провайдером `sub-update.sh` автоматически пробует догрузить подписку через туннель Xray (`mark.so`);
  - скрипт на чистом BusyBox `sh` + `awk` декодирует base64 и проверяет каждый узел в изолированном Xray-стенде на `:18089` с реальной пробой `vpn-health`;
  - выбирает самый быстрый рабочий узел (`chatgpt_http_status: 200`), сохраняет `direct`-маршруты Яндекса, автоматически обходит XHTTP-ошибку 400 (`mode: stream-one`, `xPaddingBytes: 100-200`), никогда не применяет нерабочий конфиг и оставляет откат `vless.json.prev`;
  - интегрирован в `vpn.sh watch`: синхронизируется через ~30 с после старта, каждые 6 часов в режиме ожидания и сразу после 2 подряд ошибок `vpn-health`.

---

## Структура репозитория

- [scripts/sub-update.sh](scripts/sub-update.sh), [scripts/https-get.c](scripts/https-get.c) — автономный BusyBox-апдейтер VLESS-подписки с поддержкой HTTPS (строгий TLS + откат через туннель Xray) и бенчмарком узлов без риска для текущего туннеля.
- [scripts/S98zautonomy](scripts/S98zautonomy) — компактный init-страж автономности (`/bkupgrade/ota`, резервный DNS, маркеры ADB и запуск аварийной точки доступа при отсутствии Wi-Fi).
- [scripts/rescue-ap.sh](scripts/rescue-ap.sh), [scripts/rescue-ap.conf](scripts/rescue-ap.conf), [scripts/rescue-dhcpd.c](scripts/rescue-dhcpd.c) — открытая Wi-Fi точка доступа `Lite2-ADB-Rescue` (`10.10.10.1:5555`) и мини-DHCPv4 сервер для восстановления ADB после сброса.

- [docs/01-retail-recovery-and-patch.md](docs/01-retail-recovery-and-patch.md) — диагностика памяти MTD/UBI, восстановление `retail` из `factory-10`, патч CA-бандла, постоянная блокировка OTA, SSH (`dropbear`) и Wi-Fi 2.4 ГГц.
- [docs/02-xray-and-alisa-voice.md](docs/02-xray-and-alisa-voice.md) — SSH-ключи, установка Alisa Voice 0.3.12, настройка Xray с обходом Яндекса, зелёная подсветка и проверка автономного ребута.
- [docs/03-gosha-wakeword.md](docs/03-gosha-wakeword.md) — устройство, обучение, сборка, интеграция и оптимизация задержки локального детектора «Гоша».
- [gosha/](gosha/) — исходный код на C ([detect.c](gosha/detect.c), [display.c](gosha/display.c), [button.c](gosha/button.c)), патч аудиоперехвата ([vqe_tap.patch](gosha/vqe_tap.patch)), скрипт сборки ([build.sh](gosha/build.sh)), пайплайн обучения и проверки ([synth.py](gosha/synth.py), [augment.py](gosha/augment.py), [features.py](gosha/features.py), [train.py](gosha/train.py), [holdout.py](gosha/holdout.py), [checkhold.py](gosha/checkhold.py)), готовые веса ([weights.bin](gosha/weights.bin)) и патчер `run.sh` ([patch_run_sh.py](gosha/patch_run_sh.py)).
- [configs/](configs/) — шаблоны и init-скрипты без секретов ([vless.template.json](configs/vless.template.json), [S99zdropbear](configs/S99zdropbear), [S99zz-alisa-voice](configs/S99zz-alisa-voice), [device_ota_update.sh](configs/device_ota_update.sh), [alisa.wrapper.sh](configs/alisa.wrapper.sh)).

---

## Безопасность и откат

1. Перед любыми изменениями снимайте полные резервные копии разделов (`mtd0`, `mtd1`, `mtd2`, `mtd4`, `mtd6`, `fw_printenv`) и оригинальных файлов `retail` (`ca-certificates.crt`, `launch.json`, `ota_script.pub`, `device_ota_update.sh`) на ПК.
2. Не публикуйте свои файлы `vless.json`, ссылки на подписки, `session.json`, `browser-profile/`, приватные SSH-ключи и TLS-ключи `eQuasar`.
3. На колонке открыт ADB (`:5555`) и SSH (`:2222`), поэтому держите её только в изолированной доверенной Wi-Fi-сети (например, отдельный интерфейс/подсеть на роутере).
4. Чтобы временно выключить «Гошу» без удаления: удалите `/data/opt/alisa-standalone/gosha/enabled` (или создайте `gosha/off`) и перезапустите `run.sh`; чтобы полностью откатить патч — восстановите файлы из `/data/opt/alisa-standalone/before-gosha/`.
