# Сборка приложения ST426-8M (Fullhan FH8852V201).
#
#   make CORE=$HOME/ipcam-core             общий код из рабочей копии, а не из core/
#   make core-info                         что включено этой платой
#
# Общий код — ipcam-core (submodule core/ в корне репозитория). Платформенное — здесь, в src/hal и src/plat.
#
# Тулчейн: arm-openipc-linux-musleabi- (gcc 13.3.0 + musl), готовый у OpenIPC ровно под эту
# плату — releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz. Запускать в контейнере
# openipc-build:24.04: тулчейну нужен GLIBC 2.38 (на хосте 2.31). См. doc/stock-firmware.md → «Чем работать
# дальше». Без тулчейна работает только цель `headers` (проверка заголовков хостовым cc).
#
# SOFT-FLOAT, и это не выбор: все 19 библиотек SDK — soft-float, Tag_CPU_name "ARM v4T"
# (сборка под младшую ревизию; на нашем Cortex-A7 исполняются). Смешать с hard-float нельзя —
# линкер отвечает "uses VFP register arguments, <obj> does not", multilib в тулчейне нет.
# Стоковый ipcam hard-float, но MPP в нём влинкован статически, так что API он не отдаёт.
# Следствие: libc берём свою (musl из тулчейна), от стокового rootfs приложение не зависит.

CORE  ?= $(abspath ../../core)
BOARD_MK := $(abspath board.mk)

CROSS ?= arm-openipc-linux-musleabi-
CC    := $(CROSS)gcc
CXX   := $(CROSS)g++
STRIP := $(CROSS)strip

APP   := $(abspath .)
BUILD := $(APP)/out/build
OUT   := $(APP)/out/sd/custom/app

# Заголовки SDK Fullhan: настоящие, из OpenIPC/openfullhan (libraries/include/fh8852v200),
# лежат в sdk/include — базовые типы, коды ошибок, ISP и интерфейс драйвера сенсора.
# Структур VPSS/VENC там нет, их добирать из .so и ipcam — см. doc/fullhan-api.md.
FH_SDK ?= $(APP)/sdk
FH_INC ?= $(FH_SDK)/include

# SoC — Cortex-A7 (ARMv7), поэтому -march/-mtune под него: инструкции ядра используем свои.
# А вот float ABI обязан совпасть с библиотеками SDK — отсюда soft-float, см. шапку.
# OpenIPC собирает эту плату как ARMv6 (ARM1176, ревизия V200); у нас V201 с A7, но
# библиотеки от этого не меняются — они ARMv4T и совместимы вверх.
ARCHFLAGS := -march=armv7-a -mtune=cortex-a7 -mfloat-abi=soft
CFLAGS    := -Os -pipe $(ARCHFLAGS) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CXXFLAGS  := -Os -pipe $(ARCHFLAGS) -Wall -Wno-unused-parameter
CPPFLAGS  := -I$(APP)/src -I$(FH_INC)
LDFLAGS   := $(ARCHFLAGS) -Wl,--gc-sections -Wl,-rpath,/lib:/usr/lib

# Библиотеки SDK — из OpenIPC (general/package/fullhan-osdrv-fh8852v200/files/lib), 19 штук:
# libvmm libisp libispcore libdsp libadvapi{,_isp,_md,_osd,_smartir} libacw_mpi libi2s_mpi
# libmipi libivs libaf libdbi libdci libhd_rpc libaudio_codec libfh_crypto_api.
# В стоковом appfs их нет: там весь MPP влинкован в ipcam статически.
# FH_LIB задать, когда библиотеки будут разложены в sdk/lib, и добавить сюда нужные -l.
FH_LIB ?= $(FH_SDK)/lib
LDLIBS := -lpthread -ldl -lrt -lm

# ---------- платформенное ----------
HAL_SRC  := $(wildcard $(APP)/src/hal/*.c)
# Пробники со своим main() в приложение не входят — у каждого своя цель.
# Самостоятельные программы: у каждой свой main, в vrec их линковать нельзя. Сюда же ispspy —
# это библиотека для LD_PRELOAD, она подменяет ioctl и в приложении тоже не нужна.
# Список обязан покрывать ВСЕ такие файлы: PLAT_SRC берётся подстановкой по каталогу, и забытый
# пробник попадёт в сборку vrec и уронит её на "multiple definition of main".
PROBE_SRC := $(addprefix $(APP)/src/plat/, \
                 firstframe.c viprobe.c memsize.c memtest.c bufmap.c ispown.c \
                 framegrab.c ispdump.c ispoke.c memdump.c detectwatch.c snsregs.c \
                 ispdetect.c ispspy.c isptrace.c lightprobe.c ptzprobe.c bleprobe.c wdog.c aoprobe.c aiprobe.c \
                 nnaprobe.c npuprobe.c bgmprobe.c)
# Подмена ioctl и выделения памяти под вендорские libisp/libispcore: нужна пробникам, которые с ними
# линкуются (viprobe, memsize, bufmap). В приложении этих библиотек нет, а подмена ioctl задела бы своё.
SHIM_SRC  := $(addprefix $(APP)/src/plat/, isp_alloc_shim.c isp_bufsize_shim.c isp_ioctl_shim.c)
PLAT_SRC  := $(filter-out $(PROBE_SRC) $(SHIM_SRC),$(wildcard $(APP)/src/plat/*.c))

include $(CORE)/mk/common.mk

# ---------- live555 (RTSP) ----------
# Собирается один раз: custom/tools/build_live555.sh. Порядок -l важен: каждая библиотека пользуется следующими.
# После common.mk, потому что FEAT_RTSP приходит из board.mk.
LIVE ?= $(APP)/out/live555
ifneq ($(filter 1,$(FEAT_RTSP)),)          # filter, а не ifeq: в board.mk после значения пробелы
LIVE_LIBS := $(addprefix $(LIVE)/lib/lib, liveMedia.a groupsock.a BasicUsageEnvironment.a UsageEnvironment.a)
# cppflags пишет сборка live555: пути к заголовкам и определения, с которыми собрана сама библиотека.
$(BUILD)/core_rtsp.o: CPPFLAGS += @$(LIVE)/cppflags
$(BUILD)/core_rtsp.o: $(LIVE)/cppflags
$(LIVE)/cppflags $(LIVE_LIBS):
	@echo "нет live555 в $(LIVE): запустите custom/tools/build_live555.sh" >&2; exit 1
endif

# ---------- mbedTLS и libsrtp (WebRTC) ----------
# Собирается один раз: custom/tools/build_webrtc.sh. Устроено так же, как live555 выше.
WRTC ?= $(APP)/out/webrtc
ifneq ($(filter 1,$(FEAT_WEBRTC)),)
WRTC_LIBS := $(addprefix $(WRTC)/lib/lib, mbedtls.a mbedx509.a mbedcrypto.a srtp2.a)
$(BUILD)/core_webrtc.o: CPPFLAGS += @$(WRTC)/cppflags
$(BUILD)/core_webrtc.o: $(WRTC)/cppflags
$(WRTC)/cppflags $(WRTC_LIBS):
	@echo "нет mbedTLS и libsrtp в $(WRTC): запустите custom/tools/build_webrtc.sh" >&2; exit 1
endif

# ---------- vo-aacenc (AAC для микрофона) ----------
# Собирается один раз: custom/tools/build_aacenc.sh.
AAC ?= $(APP)/out/aacenc
ifneq ($(filter 1,$(FEAT_AUDIO)),)
AAC_LIBS := $(AAC)/lib/libvo-aacenc.a
$(BUILD)/core_audio.o: CPPFLAGS += @$(AAC)/cppflags
$(BUILD)/core_audio.o: $(AAC)/cppflags
$(AAC)/cppflags $(AAC_LIBS):
	@echo "нет vo-aacenc в $(AAC): запустите custom/tools/build_aacenc.sh" >&2; exit 1
endif

$(BUILD)/%.o: $(APP)/src/hal/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(DEPFLAGS) -c $< -o $@
$(BUILD)/%.o: $(APP)/src/plat/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(DEPFLAGS) -c $< -o $@

.PHONY: all headers clean firstframe viprobe ispown sensor-regs isp-regs framegrab isptrace lightprobe ptzprobe bleprobe aoprobe aiprobe nnaprobe npuprobe bgmprobe
all: $(OUT)/vrec wdog

# ---------- сторожевой таймер ----------
# Отдельная программа, запускает её start.local.sh. Статическая: работает закреплённой в памяти, без карты.
WDOG := $(APP)/out/sd/custom/bin/wdog
.PHONY: wdog
wdog: $(WDOG)
$(WDOG): $(APP)/src/plat/wdog.c | $(BUILD)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -static $< -o $(BUILD)/wdog
	$(STRIP) -o $@ $(BUILD)/wdog
	@ls -l $@

# ---------- пробник видеотракта ----------
# Проверяет на живой камере то, чего реверс дать не может: соответствие «имя поля → смещение»
# и расход памяти канала (влезает ли 1440p в mmz). Подробности — в шапке firstframe.c
# и в doc/fullhan-api.md. В приложение не входит: свой main(), своя цель.
#
#   custom/tools/build.sh firstframe   собрать
#   custom/tools/probe_run.sh          залить на камеру и запустить
#
# Линкуется только с SDK: общий код тут не нужен. libdsp свои зависимости в NEEDED не
# объявляет, поэтому порядок -l задаём руками, а libc.so.0 (uClibc-имя, которого у musl нет)
# закрываем симлинком на libc.so — ровно как OpenIPC делает для Goke.
#
# Берём только то, что пробнику нужно: libdsp (VENC/VPSS/SYS_Init) и libvmm (видеопамять).
# libisp/libispcore сюда НЕ добавлять: libispcore требует __assert — это uClibc-имя, в musl
# есть только __assert_fail. Понадобится ISP (hal_vi_start, пункт 4.3) — закрывать обёрткой
# на стороне приложения, а не выбрасывать библиотеку.
FF_LIBS := -L$(FH_LIB) -ldsp -lvmm

# libc.so.0 — uClibc-имя, которого у musl нет; закрываем симлинком на свою libc.
# Нужно и firstframe, и viprobe, поэтому вынесено в отдельное правило.
$(BUILD)/libc.so.0: | $(BUILD)
	@ln -sf $$($(CC) -print-file-name=libc.so) $@

firstframe: $(BUILD)/firstframe
$(BUILD)/firstframe: $(APP)/src/plat/firstframe.c $(BUILD)/libc.so.0 | $(BUILD)
	@test -f $(FH_LIB)/libdsp.so \
	    || { echo "нет библиотек SDK в $(FH_LIB): запустите custom/tools/get_sdk_libs.sh" >&2; exit 1; }
	$(CC) $(CFLAGS) $(CPPFLAGS) $< $(FF_LIBS) -L$(BUILD) -Wl,-rpath-link,$(BUILD) $(LDFLAGS) -o $@
	@echo "собрано: $@"
	@$(CROSS)readelf -dW $@ | grep -E 'NEEDED|RPATH' || true

# ---------- пробник захвата (сенсор -> ISP -> VPSS) ----------
# Нужны libisp и libispcore, а значит и наша обёртка над __assert: это имя из uClibc,
# в musl есть только __assert_fail, и сигнатуры у них разные (4 аргумента против 3).
# Подробности — в шапке uclibc_compat.c. Проверено: с обёрткой обе библиотеки
# линкуются с нашим musl-бинарником, неразрешённых символов не остаётся.
#
# Драйвер сенсора cv2003 — наш: SDK сенсоров не содержит, ISP принимает его через
# API_ISP_SensorRegCb(). Регистровые таблицы и таблица усиления генерируются из
# custom/sensor/*.txt целью sensor-regs.
VI_SRC  := $(APP)/src/plat/viprobe.c $(APP)/src/plat/cv2003_sensor.c \
           $(APP)/src/plat/uclibc_compat.c $(APP)/src/plat/isp_ioctl_shim.c \
           $(APP)/src/plat/isp_bufsize_shim.c \
           $(APP)/src/plat/isp_alloc_shim.c
VI_LIBS := -L$(FH_LIB) -lisp -lispcore -ldsp -lvmm

viprobe: $(BUILD)/viprobe
$(BUILD)/viprobe: $(VI_SRC) $(BUILD)/libc.so.0 | $(BUILD)
	@test -f $(FH_LIB)/libisp.so \
	    || { echo "нет библиотек SDK в $(FH_LIB): запустите custom/tools/get_sdk_libs.sh" >&2; exit 1; }
	$(CC) $(CFLAGS) $(CPPFLAGS) $(VI_SRC) $(VI_LIBS) -L$(BUILD) -Wl,-rpath-link,$(BUILD) \
	    $(LDFLAGS) -lpthread -lm -ldl -Wl,-E -o $@
	@echo "собрано: $@"
	@$(CROSS)readelf -dW $@ | grep -E 'NEEDED|RPATH' || true

# memsize — сколько памяти ISP просит на самом деле (API_ISP_GetBuffSize, без выделения).
# Нужен, чтобы отделить «библиотека насчитала мусор» от «не удалось выделить разумное»:
# в dmesg видели mmb_alloc(isp, 478187776) при пуле 26 МиБ.
MEM_SRC := $(APP)/src/plat/memsize.c $(APP)/src/plat/uclibc_compat.c \
           $(APP)/src/plat/isp_ioctl_shim.c

memsize: $(BUILD)/memsize
$(BUILD)/memsize: $(MEM_SRC) $(BUILD)/libc.so.0 | $(BUILD)
	@test -f $(FH_LIB)/libisp.so \
	    || { echo "нет библиотек SDK в $(FH_LIB): запустите custom/tools/get_sdk_libs.sh" >&2; exit 1; }
	$(CC) $(CFLAGS) $(CPPFLAGS) $(MEM_SRC) $(VI_LIBS) -L$(BUILD) -Wl,-rpath-link,$(BUILD) \
	    $(LDFLAGS) -lpthread -lm -ldl -Wl,-E -o $@
	@echo "собрано: $@"

memtest: $(BUILD)/memtest
$(BUILD)/memtest: $(APP)/src/plat/memtest.c $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(APP)/src/plat/memtest.c -L$(BUILD) -Wl,-rpath-link,$(BUILD) $(LDFLAGS) -o $@
	@echo "собрано: $@"

BUFMAP_SRC := $(APP)/src/plat/bufmap.c $(APP)/src/plat/uclibc_compat.c \
              $(APP)/src/plat/isp_ioctl_shim.c $(APP)/src/plat/isp_bufsize_shim.c

bufmap: $(BUILD)/bufmap
$(BUILD)/bufmap: $(BUFMAP_SRC) $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(BUFMAP_SRC) $(VI_LIBS) -L$(BUILD) -Wl,-rpath-link,$(BUILD) \
	    $(LDFLAGS) -lpthread -lm -ldl -Wl,-E -o $@
	@echo "собрано: $@"

# ispown — свой ISP поверх /dev/mem, по стоковой схеме, БЕЗ libisp/libispcore.
# Вендорские библиотеки V1.1.0.P12 на этой плате неработоспособны: требуют девять
# отображений с неизвестными физадресами (doc/fullhan-api.md, «разбор стока
# объяснил тупик»). Сток обходится одним отображением 0xe8400000+0x3240 и прямой
# записью регистров — это и воспроизводит isp_core.c.
#
# Отсюда и состав: из вендорского только libvmm, и та нужна лишь для памяти VPSS
# (vpss_core.c). libisp, libispcore и libdsp не нужны вовсе.
# Сенсор добавляет cv2003_sensor.c (таблица isp_sensor_if) и uclibc_compat.c:
# последний нужен потому, что драйвер сенсора зовёт __assert с сигнатурой uClibc.
#
# vpss_core.c — свой VPSS поверх того же /dev/isp, мимо libdsp: та шлёт команды с
# типом 'V', а драйвер этой камеры знает их только с типом 'i'. libvmm — тонкая
# обёртка над /dev/vmm, к libdsp отношения не имеет, и сток берёт память именно
# через неё (buffer_malloc_withname).
ISPOWN_SRC := $(APP)/src/plat/ispown.c $(APP)/src/plat/isp_core.c \
              $(APP)/src/plat/isp_sensor.c $(APP)/src/plat/cv2003_sensor.c \
              $(APP)/src/plat/vpss_core.c $(APP)/src/plat/uclibc_compat.c \
              $(APP)/src/plat/media_consumers.c $(APP)/src/plat/venc_core.c \
              $(APP)/src/plat/isp_ae.c $(APP)/src/plat/isp_awb.c \
              $(APP)/src/plat/isp_stat.c

ispown: $(BUILD)/ispown
$(BUILD)/ispown: $(ISPOWN_SRC) $(APP)/src/plat/isp_regs_stock.h $(BUILD)/libc.so.0 | $(BUILD)
	@python3 -I $(APP)/../tools/gen_isp_regs.py --check
	$(CC) $(CFLAGS) $(CPPFLAGS) $(ISPOWN_SRC) -L$(FH_LIB) -L$(BUILD) \
	    -Wl,-rpath-link,$(FH_LIB) -Wl,-rpath-link,$(BUILD) \
	    $(LDFLAGS) -lvmm -o $@
	@$(CROSS)readelf -dW $@ | grep -E 'NEEDED' || true
	@echo "собрано: $@"

# Срез регистров ISP для сверки с живым стоком. Только чтение, без
# вендорских библиотек — статический, чтобы запускаться и на стоке.
framegrab: $(BUILD)/framegrab
$(BUILD)/framegrab: $(APP)/src/plat/framegrab.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@

ispdump: $(BUILD)/ispdump
$(BUILD)/ispdump: $(APP)/src/plat/ispdump.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

isptrace: $(BUILD)/isptrace
$(BUILD)/isptrace: $(APP)/src/plat/isptrace.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

ispoke: $(BUILD)/ispoke
$(BUILD)/ispoke: $(APP)/src/plat/ispoke.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

memdump: $(BUILD)/memdump
$(BUILD)/memdump: $(APP)/src/plat/memdump.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

detectwatch: $(BUILD)/detectwatch
$(BUILD)/detectwatch: $(APP)/src/plat/detectwatch.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

snsregs: $(BUILD)/snsregs
$(BUILD)/snsregs: $(APP)/src/plat/snsregs.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

ispdetect: $(BUILD)/ispdetect
$(BUILD)/ispdetect: $(APP)/src/plat/ispdetect.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

# Свет без vrec: проверяет сам hal_light.c. Запуск — в шапке lightprobe.c.
lightprobe: $(BUILD)/lightprobe
$(BUILD)/lightprobe: $(APP)/src/plat/lightprobe.c $(APP)/src/hal/hal_light.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -o $@
	@echo "собрано: $@"

# Моторы без vrec: проверяет сам hal_ptz.c. Запуск — в шапке ptzprobe.c.
ptzprobe: $(BUILD)/ptzprobe
$(BUILD)/ptzprobe: $(APP)/src/plat/ptzprobe.c $(APP)/src/hal/hal_ptz.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -o $@
	@echo "собрано: $@"

# BLE в чипе Wi-Fi: команды HCI через /dev/atbm_ioctl. Запуск — в шапке bleprobe.c.
bleprobe: $(BUILD)/bleprobe
$(BUILD)/bleprobe: $(APP)/src/plat/bleprobe.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

# Динамик без vrec: проверяет сам hal_audio.c. Запуск по шагам — в шапке aoprobe.c.
aoprobe: $(BUILD)/aoprobe
$(BUILD)/aoprobe: $(APP)/src/plat/aoprobe.c $(APP)/src/hal/hal_audio.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -lm -o $@
	@echo "собрано: $@"

# Микрофон без vrec: включает hal_audio.c целиком. Ключи — в шапке aiprobe.c.
aiprobe: $(BUILD)/aiprobe
$(BUILD)/aiprobe: $(APP)/src/plat/aiprobe.c $(APP)/src/hal/hal_audio.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -lpthread -lm -o $@
	@echo "собрано: $@"

# Сеть на ускорителе без vrec: nna_core.c на кадрах из файла. Запуск — в шапке nnaprobe.c.
nnaprobe: $(BUILD)/nnaprobe
$(BUILD)/nnaprobe: $(APP)/src/plat/nnaprobe.c $(APP)/src/plat/nna_core.c $(APP)/src/plat/nna_core.h \
                   $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) $(VREC_LD) -lvmm -o $@
	@echo "собрано: $@"

# Модель фона рядом с работающим vrec. Запуск — в шапке bgmprobe.c.
bgmprobe: $(BUILD)/bgmprobe
$(BUILD)/bgmprobe: $(addprefix $(APP)/src/plat/, bgmprobe.c bgm_core.c vpss_core.c bgm_core.h vpss_core.h) \
                   $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) $(VREC_LD) -lvmm -o $@
	@echo "собрано: $@"

# Сеть на живом кадре: весь HAL как в vrec, но вместо vrec.o — свой main. Запуск — в шапке npuprobe.c.
npuprobe: $(BUILD)/npuprobe
$(BUILD)/npuprobe: $(BUILD)/npuprobe.o $(filter-out %/core_vrec.o,$(CORE_OBJ)) $(HAL_OBJ) $(PLAT_OBJ) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(BUILD)/libc.so.0
	$(CXX) $(ARCHFLAGS) -Wl,--gc-sections $(filter %.o,$^) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(VREC_LD) -lvmm $(LDLIBS) -o $@
	$(STRIP) $@
	@echo "собрано: $@"

# ---------- генерация таблиц регистров ISP ----------
# Источник правды — дизассемблирование стокового ipcam; заголовок из него делает
# скрипт. Руками 639 регистров и две кривые не переписываем. Сборка ispown
# проверяет актуальность сама (--check), так что забыть пересоздать не выйдет.
isp-regs:
	python3 -I $(APP)/../tools/gen_isp_regs.py

# ---------- генерация таблиц сенсора ----------
# Источник правды — текстовые файлы в custom/sensor (там комментарии про VTS, fps и
# происхождение чисел); заголовки из них делает скрипт. Руками 208 пар регистров
# и 249 значений усиления не переписываем.
sensor-regs:
	python3 -I $(APP)/../tools/gen_sensor_regs.py

# Из SDK приложению нужна только libvmm (видеопамять). Она требует libc.so.0 — имя из uClibc; для линкера его
# закрывает симлинк, на камере — сам загрузчик musl: libc.* он считает собой.
#
# Загрузчик зашит в бинарник полным путём на карте: rootfs камеры — uClibc, /lib/ld-musl-arm.so.1 там нет,
# а подкладывать его в чужой rootfs незачем. Каталог тот же, что LIBS в app.conf.
VREC_LIBDIR ?= /mnt/sdcard/custom/app/lib
VREC_LD := -Wl,--dynamic-linker=$(VREC_LIBDIR)/libc.so -Wl,-rpath,$(VREC_LIBDIR) \
           -Wl,--as-needed -static-libgcc -static-libstdc++ \
           -L$(FH_LIB) -L$(BUILD) -Wl,-rpath-link,$(FH_LIB) -Wl,-rpath-link,$(BUILD)

$(OUT)/vrec: $(CORE_OBJ) $(HAL_OBJ) $(PLAT_OBJ) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(BUILD)/libc.so.0 | $(OUT)
	@test -f $(FH_LIB)/libvmm.so \
	    || { echo "нет библиотек SDK в $(FH_LIB): запустите custom/tools/get_sdk_libs.sh" >&2; exit 1; }
	@python3 -I $(APP)/../tools/gen_isp_regs.py --check
	$(CXX) $(ARCHFLAGS) -Wl,--gc-sections $(filter %.o,$^) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(VREC_LD) -lvmm $(LDLIBS) -o $(BUILD)/vrec
	$(STRIP) -o $@ $(BUILD)/vrec
	@mkdir -p $(OUT)/lib
	@install -m 755 $(FH_LIB)/libvmm.so $$($(CC) -print-file-name=libc.so) $(OUT)/lib/
	@$(CROSS)readelf -lW $@ | grep interpreter; $(CROSS)readelf -dW $@ | grep NEEDED
	@ls -l $@ $(OUT)/lib

# Проверка заголовков хостовым компилятором: что общие заголовки с этим board.mk
# согласованы (все FEAT_* разведены, заглушки на месте). Тулчейн и SDK не нужны.
headers:
	@for h in core/board.h core/log.h core/ipcam.h core/core.h \
	          hal/hal_video.h hal/hal_ptz.h hal/hal_light.h hal/hal_motion.h \
	          hal/hal_npu.h hal/hal_audio.h; do \
	    printf '%-24s ' "$$h"; \
	    echo "#include \"$$h\"" > $(BUILD)/.hdr.c 2>/dev/null || mkdir -p $(BUILD); \
	    echo "#include \"$$h\"" > $(BUILD)/.hdr.c; \
	    echo "int main(void){return 0;}" >> $(BUILD)/.hdr.c; \
	    cc -I$(CORE)/include $(BOARD_DEFS) -Wall -Wextra -fsyntax-only $(BUILD)/.hdr.c \
	        && echo ok || exit 1; \
	done; rm -f $(BUILD)/.hdr.c

clean:
	rm -rf $(BUILD) $(OUT)/vrec
