# board.mk — configuration of this camera: ST426-8M on Fullhan FH8852V201.
#
# From here ipcam-core/mk/common.mk takes the FEAT_* list and turns it into -DFEAT_* and into the list
# of modules to build. A feature that is not here (or is 0) is not in the binary at all:
# its module is not compiled, and calls to it resolve to the stubs from ipcam.h.
#
# Hardware facts are in doc/stock-firmware.md; here are only the conclusions from them.

BOARD_NAME := st426-8m

# ---------- optics and sensor ----------
# One cv2003 sensor (MIPI, 1 lane, I2C 0x35 on /dev/i2c-0, reset GPIO 13). There is no MIPI
# switch, no second optics, the lens has a fixed focus.
FEAT_GUN   := 0        # no second optics → one pipeline, no gun_* fields in the settings
FEAT_ZOOM  := 0        # no optical zoom; digital crop is not done for now
# Stock writes 2560x1440 (4 MP) as the main stream and 640x480 as the second (ipcam.conf: venc_width0/1),
# bitrates 512 and 256 kbit/s. The picture is flipped: img_mirror=1, img_flip=1.
# In 64 MB of RAM with mmz=26 MB, 1440p with headroom is not obvious — check on a live camera.

# ---------- mechanics ----------
# Pan/tilt platform: motor.ko provides /dev/motor-0 (pan) and /dev/motor-1 (tilt).
# Travel is taken from the stock hw.conf (dump/config/hw.conf) — use these numbers in own defaults:
#   max_ptz_horizontal_step=8000, max_ptz_vertical_step=1200
#   ptz_horizontal_speed=9, ptz_vertical_speed=6
#   ptz_home_pos=4849,1003 (ptz.conf) — stock home position
#   ptz_horizontal_convert=0, ptz_vertical_convert=0 — directions are not inverted
FEAT_PTZ   := 1

# ---------- detection ----------
# bgm.ko: hardware frame comparison (this chip has no background modelling). Not loaded by stock (load_driver.sh
# skips it), we load it ourselves (sd/start.local.sh). Work with /dev/bgm — src/plat/bgm_core.c, the map — src/hal/hal_motion.c.
# Without zones (zones.conf) the map is needed only by the white light on motion and records nothing.
FEAT_MOTION := 1
# nna.ko: Fullhan's own neural accelerator, model model/persondet.nbg (one class — person).
# The model format is its own, not compatible with VeriSilicon NBG (V851SE).
# The model is the vendor's, custom/tools/get_model.sh puts it on the card.
FEAT_NPU   := 1

# ---------- peripherals ----------
# The hardware is there — confirmed by the stock config (dump/config/ipcam.conf, hw.conf):
#   audio_enable=1, aenc_samplerate=8000, ai_volume=80 (microphone), ao_volume=100 (speaker)
#   lamp_type=2, infraredlamp_level=1, whitelamp_level=1, ircut_convert=0
#   photoresistor_type=1, photoresistor_level=0 (light sensor)
#   led_brightness=40, max_led_brightness=85, img_day_night_lux=3, img_ircut_delay=5
# Enable as the corresponding hal_*.c becomes ready: for now these are stubs, and with FEAT_*=1
# the application simply does not start. Order — after the video pipeline.
# Audio: output (hal_ao_* in hal_audio.c) verified on the camera and by ear, speaker.c plays through it.
# Microphone: capture, recording and streams verified on the camera, voice by ear — not yet. Off in the settings
# (audio=off), enabled on the web page or in vrec.conf. AAC encoder — custom/tools/build_aacenc.sh.
FEAT_AUDIO   := 1
FEAT_SPEAKER := 1
# Own sounds are where cgi-bin/api looks for them ($CUSTOM/sounds). The vendor's stock prompts are in appfs,
# which is not mounted in our boot — custom/tools/get_voices.sh puts them on the card ($CUSTOM/voice).
SPK_SOUNDS     := /mnt/sdcard/custom/sounds
SPK_VOICE_DIRS := /mnt/sdcard/custom/voice
# Light: ipcam-core/src/core/light.c and hal_light.c. Mode — light= in vrec.conf, off without it.
FEAT_LIGHT   := 1
# Wi-Fi atbm603x: the driver and interfaces come up, the association was held by ipcam — by our own means.
FEAT_WIFI    := 1

# ---------- picture and network ----------
# Enable as ready: a feature with FEAT_*=1 must work, not merely build.
FEAT_PHOTO  := 1       # jpeg.ko: src/plat/jpeg_core.c, snapshots — ipcam-core/src/core/photo.c
FEAT_OSD    := 1       # VPU layer (GOSD): src/hal/hal_overlay.c
FEAT_RTSP   := 1       # live555: custom/tools/build_live555.sh
FEAT_WEBRTC := 1       # mbedTLS and libsrtp: custom/tools/build_webrtc.sh

# ---------- paths on the camera ----------
# Our own things live in the config partition (512K, JFFS2) and on the SD. The config partition is tight,
# so the binary and settings are on the card, and config holds only the entry point.
VREC_CONF  := /mnt/sdcard/custom/app/vrec.conf
ZONES_CONF := /mnt/sdcard/custom/app/zones.conf
