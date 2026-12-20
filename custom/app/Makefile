# Сборка приложения ST426-8M (Fullhan FH8852V201).
#
#   make CORE=../../../ipcam-core          общий код из соседнего каталога
#   make core-info                         что включено этой платой
#
# Общий код — ipcam-core (submodule). Платформенное — здесь, в src/hal и src/plat.
#
# Тулчейн: rootfs камеры на uClibc 0.9.33.2, armhf (VFPv4 + NEON), libstdc++ gcc 6.x.
# Нужен arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0 (им собрано стоковое ядро) — см. README,
# «Чем работать дальше». Пока тулчейна нет, цель `headers` проверяет только заголовки.

CORE  ?= $(abspath ../../../ipcam-core)
BOARD_MK := $(abspath board.mk)

CROSS ?= arm-fullhanv3-linux-uclibcgnueabi-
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

ARCHFLAGS := -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard
CFLAGS    := -Os -pipe $(ARCHFLAGS) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CXXFLAGS  := -Os -pipe $(ARCHFLAGS) -Wall -Wno-unused-parameter
CPPFLAGS  := -I$(APP)/src -I$(FH_INC)
LDFLAGS   := $(ARCHFLAGS) -Wl,--gc-sections -Wl,-rpath,/lib:/usr/lib

# Весь MPP влинкован в стоковый ipcam, отдельных .so в appfs нет — линковаться пока не с чем.
# Сюда пойдут библиотеки SDK, когда он найдётся.
LDLIBS := -lpthread -ldl -lrt -lm

# ---------- платформенное ----------
HAL_SRC  := $(wildcard $(APP)/src/hal/*.c)
PLAT_SRC := $(wildcard $(APP)/src/plat/*.c)

include $(CORE)/mk/common.mk

$(BUILD)/%.o: $(APP)/src/hal/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(DEPFLAGS) -c $< -o $@
$(BUILD)/%.o: $(APP)/src/plat/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(DEPFLAGS) -c $< -o $@

.PHONY: all headers clean
all: $(OUT)/vrec

$(OUT)/vrec: $(CORE_OBJ) $(HAL_OBJ) $(PLAT_OBJ) | $(OUT)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $(BUILD)/vrec
	$(STRIP) -o $@ $(BUILD)/vrec
	@ls -l $@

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
