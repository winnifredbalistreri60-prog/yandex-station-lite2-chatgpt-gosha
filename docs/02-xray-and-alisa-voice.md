# Шаг 2. Настройка SSH-ключа, Xray с обходом Яндекса и Alisa Voice 0.3.12

## 1. Вход по SSH-ключу

После загрузки `retail` в `/root/.ssh/authorized_keys` добавляется публичный ключ для работы утилит `alisa-voice-linux` без пароля:

```sh
sshpass -p '' ssh -p 2222 root@<STATION_IP> '
  mount -o remount,rw /
  mkdir -p /root/.ssh && chmod 700 /root/.ssh
  cat > /root/.ssh/authorized_keys && chmod 600 /root/.ssh/authorized_keys
  sync && mount -o remount,ro /
' < ~/.ssh/lite2.pub
```

Обёртка [configs/alisa.wrapper.sh](../configs/alisa.wrapper.sh) больше **не переопределяет** `ALICE_NATIVE_WIRE_FORMAT=fields` (это требовалось только в `factory-10`; на `retail 0.369.1.50` используется стандартный `wrapped`).

---

## 2. Xray (VLESS + XHTTP + TLS) с прямым маршрутом для Яндекса

Установленный в `/data/opt/alisa-cli/` клиент `Xray 26.10.21` (ARMv7) запускается перед голосовым модулем через `boot.sh` / `vpn.sh` и использует библиотеку `mark.so` (`fwmark 0xa150`). Это уже отделяет сокеты ChatGPT от системного `maind`.

Дополнительно в `/data/opt/alisa-cli/vless.json` включены:
- `sniffing` (`http`, `tls`, `quic`) на обоих входящих (`gpt-tun` и `gpt-socks`);
- `outbound` с тегом `"direct"` (`freedom`);
- правила маршрутизации `direct` для локальных подсетей (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `169.254.0.0/16`), доменов Яндекса (`yandex.ru`, `yandex.net`, `yandex.com`, `yandex.by`, `yandex.kz`, `ya.ru`, `yastatic.net`, `kinopoisk.ru`, `edadeal.ru`, `auto.ru`, `avto.ru`) и IP-диапазонов Яндекса.

Готовый шаблон без секретов — [configs/vless.template.json](../configs/vless.template.json).

> **Примечание по ссылкам подписки:** парсер `vless.py` в `alisa-voice-linux` отклоняет VLESS-ссылки, если в query одновременно присутствуют и `mode=auto`, и `extra={"mode":"auto"}`. Удаление параметра `extra` перед разбором (или ручная генерация `vless.json` по шаблону) решает проблему. Проверка конфигурации выполняется только на файле с расширением `.json`:
> ```sh
> /data/opt/alisa-cli/xray run -test -c /data/opt/alisa-cli/vless.json
> ```

---

## 3. Установка штатного Alisa Voice 0.3.12

1. Установка компонентов и включение автозапуска с ПК:
   ```sh
   ./alisa install --yes --no-start
   ./alisa autostart on
   ./alisa settings --led pulse-green --led-scope active
   ```
2. Проверка совместимости `./alisa doctor`:
   - `firmware_status`: `"verified"` (`warnings: []`, `ok: true`)
   - `maind` SHA-256: `7d431541e2737a94f8499953204dbb1306877e0cf7d36170c4b1a9e19974ba14`
   - `libyandex_evil.so` SHA-256: `fa7ad1544fe9ddfccedcf15acc031768345b0b8c7333bc1c0b47bc476dd4152f`
3. Убедиться, что ни `/system/vendor/quasar/launch.json`, ни `/data/opt/alisa-standalone/launch.bridge.json` не содержат `--updatesd`.
4. Перенести сохранённую сессию ChatGPT (`session.json`) в `/data/opt/alisa-standalone/state/web-session.json` (`chmod 600`) и проверить доступность через Xray:
   ```sh
   . /data/opt/alisa-standalone/runtime.env
   /data/opt/alisa-standalone/bin/alisa-standalone vpn-health
   # {"chatgpt_http_status":200,...}
   ```
5. Init-скрипт [configs/S99zz-alisa-voice](../configs/S99zz-alisa-voice) постоянно записан в `/etc/init.d/S99zz-alisa-voice` (`ubi0:rootfs`).

---

## 4. Проверка автономного старта после перезагрузки

После команды `reboot` без участия ПК на колонке самостоятельно поднимаются:
- Wi-Fi `Station-Setup` (2.4 ГГц)
- `adbd` (`:5555`) и `dropbear` (`:2222`)
- `xray run -c /data/opt/alisa-cli/vless.json`
- `quasar_launcher2` + `maind` (`--platformd`, `--mediad`, `--telemetry`, `--fluent-bitd`; без `--updatesd`)
- `alisa-standalone serve` (`agent_connected: true`, `login_saved: true`, `led_style: pulse-green`)
- детектор `./detect` (`audio ready`)
