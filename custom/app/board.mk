# board.mk — конфигурация этой камеры: ST426-8M на Fullhan FH8852V201.
#
# Отсюда ipcam-core/mk/common.mk берёт список FEAT_* и превращает его в -DFEAT_* и в список
# собираемых модулей. Функции, которой здесь нет (или стоит 0), в бинарнике нет совсем:
# её модуль не компилируется, а вызовы к нему разрешаются в заглушки из ipcam.h.
#
# Факты по железу — в README.md корня проекта; здесь только выводы из них.

BOARD_NAME := st426-8m

# ---------- оптика и сенсор ----------
# Один сенсор cv2003 (MIPI, 1 lane, I2C 0x35 на /dev/i2c-0, сброс GPIO 13). Коммутатора MIPI
# нет, второй оптики нет, объектив с фиксированным фокусом.
FEAT_GUN   := 0        # второй оптики нет → один конвейер, полей gun_* в настройках нет
FEAT_ZOOM  := 0        # оптического зума нет; цифровой кроп пока не делаем
# Сток пишет 2560x1440 (4 МП) основным потоком и 640x480 вторым (ipcam.conf: venc_width0/1),
# битрейты 512 и 256 кбит/с. Картинка перевёрнута: img_mirror=1, img_flip=1.
# В 64 МБ RAM при mmz=26 МБ 1440p с запасом не очевиден — проверить на живой камере.

# ---------- механика ----------
# Поворотная платформа: motor.ko даёт /dev/motor-0 (pan) и /dev/motor-1 (tilt).
# Ход снят из стокового hw.conf (dump/config/hw.conf) — в своих умолчаниях брать эти числа:
#   max_ptz_horizontal_step=8000, max_ptz_vertical_step=1200
#   ptz_horizontal_speed=9, ptz_vertical_speed=6
#   ptz_home_pos=4849,1003 (ptz.conf) — стоковое исходное положение
#   ptz_horizontal_convert=0, ptz_vertical_convert=0 — направления не инвертированы
FEAT_PTZ   := 1

# ---------- детекция ----------
# bgm.ko: аппаратное сравнение кадров (моделирования фона в этом чипе нет). Стоком не загружается (load_driver.sh его
# пропускает), грузим сами (sd/start.local.sh). Работа с /dev/bgm — src/plat/bgm_core.c, карта — src/hal/hal_motion.c.
# Без зон (zones.conf) карта нужна только белому свету по движению и ничего не записывает.
FEAT_MOTION := 1
# nna.ko: собственный нейроускоритель Fullhan, модель model/persondet.nbg (один класс — человек).
# Формат модели свой, с NBG VeriSilicon (V851SE) не совместим.
# Модель вендорская, на карту её кладёт custom/tools/get_model.sh.
FEAT_NPU   := 1

# ---------- периферия ----------
# Железо есть — подтверждено стоковым config (dump/config/ipcam.conf, hw.conf):
#   audio_enable=1, aenc_samplerate=8000, ai_volume=80 (микрофон), ao_volume=100 (динамик)
#   lamp_type=2, infraredlamp_level=1, whitelamp_level=1, ircut_convert=0
#   photoresistor_type=1, photoresistor_level=0 (датчик освещённости)
#   led_brightness=40, max_led_brightness=85, img_day_night_lux=3, img_ircut_delay=5
# Включать по мере готовности соответствующего hal_*.c: сейчас это заглушки, и с FEAT_*=1
# приложение просто не стартует. Порядок — после видеотракта.
# Звук: вывод (hal_ao_* в hal_audio.c) проверен на камере и на слух, speaker.c играет через него.
# Микрофон: захват, запись и потоки проверены на камере, голос на слух — ещё нет. В настройках выключен
# (audio=off), включается на странице или в vrec.conf. Кодер AAC — custom/tools/build_aacenc.sh.
FEAT_AUDIO   := 1
FEAT_SPEAKER := 1
# Свои звуки — там же, где их ищет cgi-bin/api ($CUSTOM/sounds). Стоковые подсказки вендора лежат в appfs,
# а он в нашей загрузке не смонтирован — их кладёт на карту custom/tools/get_voices.sh ($CUSTOM/voice).
SPK_SOUNDS     := /mnt/sdcard/custom/sounds
SPK_VOICE_DIRS := /mnt/sdcard/custom/voice
# Свет: ipcam-core/src/core/light.c и hal_light.c. Режим — light= в vrec.conf, без него off.
FEAT_LIGHT   := 1
# Wi-Fi atbm603x: драйвер и интерфейсы поднимаются, ассоциацию держал ipcam — своими средствами.
FEAT_WIFI    := 1

# ---------- картинка и сеть ----------
# Включать по мере готовности: функция с FEAT_*=1 обязана работать, а не только собираться.
FEAT_PHOTO  := 1       # jpeg.ko: src/plat/jpeg_core.c, снимки — ipcam-core/src/core/photo.c
FEAT_OSD    := 1       # слой VPU (GOSD): src/hal/hal_overlay.c
FEAT_RTSP   := 1       # live555: custom/tools/build_live555.sh
FEAT_WEBRTC := 1       # mbedTLS и libsrtp: custom/tools/build_webrtc.sh

# ---------- пути на камере ----------
# Своё хозяйство живёт в разделе config (512K, JFFS2) и на SD. Раздел config тесный,
# поэтому бинарник и настройки — на карте, а в config только точка входа.
VREC_CONF  := /mnt/sdcard/custom/app/vrec.conf
ZONES_CONF := /mnt/sdcard/custom/app/zones.conf
