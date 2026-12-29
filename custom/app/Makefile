# Build of the ST426-8M (Fullhan FH8852V201) application.
#
#   make CORE=$HOME/ipcam-core             common code from a working copy rather than from core/
#   make core-info                         what this board enables
#
# Common code is ipcam-core (submodule core/ in the repository root). Platform code is here, in src/hal and src/plat.
#
# Toolchain: arm-openipc-linux-musleabi- (gcc 13.3.0 + musl), ready from OpenIPC exactly for this
# board — releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz. Run in the
# openipc-build:24.04 container: the toolchain needs GLIBC 2.38 (the host has 2.31). See doc/stock-firmware.md → "What to build
# with". Without the toolchain only the `headers` target works (header check with the host cc).
#
# SOFT-FLOAT, and this is not a choice: all 19 SDK libraries are soft-float, Tag_CPU_name "ARM v4T"
# (built for a lower revision; they run on our Cortex-A7). Mixing with hard-float is impossible —
# the linker answers "uses VFP register arguments, <obj> does not", the toolchain has no multilib.
# The stock ipcam is hard-float, but MPP is linked into it statically, so it does not expose the API.
# Consequence: we take our own libc (musl from the toolchain), the application does not depend on the stock rootfs.

CORE  ?= $(abspath ../../core)
BOARD_MK := $(abspath board.mk)

CROSS ?= arm-openipc-linux-musleabi-
CC    := $(CROSS)gcc
CXX   := $(CROSS)g++
STRIP := $(CROSS)strip

APP   := $(abspath .)
BUILD := $(APP)/out/build
OUT   := $(APP)/out/sd/custom/app

# Fullhan SDK headers: the real ones, from OpenIPC/openfullhan (libraries/include/fh8852v200),
# they are in sdk/include — basic types, error codes, ISP and the sensor driver interface.
# The VPSS/VENC structures are not there, they have to be gathered from the .so files and ipcam — see doc/fullhan-api.md.
FH_SDK ?= $(APP)/sdk
FH_INC ?= $(FH_SDK)/include

# The SoC is a Cortex-A7 (ARMv7), so -march/-mtune are for it: we use the core's instructions in our own code.
# But the float ABI must match the SDK libraries — hence soft-float, see the header comment.
# OpenIPC builds this board as ARMv6 (ARM1176, revision V200); ours is V201 with A7, but
# that does not change the libraries — they are ARMv4T and upward compatible.
ARCHFLAGS := -march=armv7-a -mtune=cortex-a7 -mfloat-abi=soft
CFLAGS    := -Os -pipe $(ARCHFLAGS) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CXXFLAGS  := -Os -pipe $(ARCHFLAGS) -Wall -Wno-unused-parameter
CPPFLAGS  := -I$(APP)/src -I$(FH_INC)
LDFLAGS   := $(ARCHFLAGS) -Wl,--gc-sections -Wl,-rpath,/lib:/usr/lib

# SDK libraries are from OpenIPC (general/package/fullhan-osdrv-fh8852v200/files/lib), 19 of them:
# libvmm libisp libispcore libdsp libadvapi{,_isp,_md,_osd,_smartir} libacw_mpi libi2s_mpi
# libmipi libivs libaf libdbi libdci libhd_rpc libaudio_codec libfh_crypto_api.
# The stock appfs does not have them: there the whole MPP is statically linked into ipcam.
# Set FH_LIB once the libraries are laid out in sdk/lib, and add the needed -l here.
FH_LIB ?= $(FH_SDK)/lib
LDLIBS := -lpthread -ldl -lrt -lm

# ---------- platform code ----------
HAL_SRC  := $(wildcard $(APP)/src/hal/*.c)
# Probes with their own main() are not part of the application — each has its own target.
# Standalone programs: each has its own main, they must not be linked into vrec. ispspy belongs here too —
# it is a library for LD_PRELOAD, it substitutes ioctl and is not needed in the application either.
# The list must cover ALL such files: PLAT_SRC is taken by a wildcard over the directory, and a forgotten
# probe would get into the vrec build and break it with "multiple definition of main".
PROBE_SRC := $(addprefix $(APP)/src/plat/, \
                 firstframe.c viprobe.c memsize.c memtest.c bufmap.c ispown.c \
                 framegrab.c ispdump.c ispoke.c memdump.c detectwatch.c snsregs.c \
                 ispdetect.c ispspy.c isptrace.c lightprobe.c ptzprobe.c bleprobe.c wdog.c aoprobe.c aiprobe.c \
                 nnaprobe.c npuprobe.c bgmprobe.c)
# ioctl and memory allocation substitution for the vendor libisp/libispcore: needed by the probes that link
# with them (viprobe, memsize, bufmap). The application has no such libraries, and substituting ioctl would hit our own code.
SHIM_SRC  := $(addprefix $(APP)/src/plat/, isp_alloc_shim.c isp_bufsize_shim.c isp_ioctl_shim.c)
PLAT_SRC  := $(filter-out $(PROBE_SRC) $(SHIM_SRC),$(wildcard $(APP)/src/plat/*.c))

include $(CORE)/mk/common.mk

# ---------- live555 (RTSP) ----------
# Built once: custom/tools/build_live555.sh. The -l order matters: each library uses the following ones.
# After common.mk, because FEAT_RTSP comes from board.mk.
LIVE ?= $(APP)/out/live555
ifneq ($(filter 1,$(FEAT_RTSP)),)          # filter, not ifeq: in board.mk there are spaces after the value
LIVE_LIBS := $(addprefix $(LIVE)/lib/lib, liveMedia.a groupsock.a BasicUsageEnvironment.a UsageEnvironment.a)
# cppflags is written by the live555 build: header paths and the definitions the library itself was built with.
$(BUILD)/core_rtsp.o: CPPFLAGS += @$(LIVE)/cppflags
$(BUILD)/core_rtsp.o: $(LIVE)/cppflags
$(LIVE)/cppflags $(LIVE_LIBS):
	@echo "нет live555 в $(LIVE): запустите custom/tools/build_live555.sh" >&2; exit 1
endif

# ---------- mbedTLS and libsrtp (WebRTC) ----------
# Built once: custom/tools/build_webrtc.sh. Arranged the same way as live555 above.
WRTC ?= $(APP)/out/webrtc
ifneq ($(filter 1,$(FEAT_WEBRTC)),)
WRTC_LIBS := $(addprefix $(WRTC)/lib/lib, mbedtls.a mbedx509.a mbedcrypto.a srtp2.a)
$(BUILD)/core_webrtc.o: CPPFLAGS += @$(WRTC)/cppflags
$(BUILD)/core_webrtc.o: $(WRTC)/cppflags
$(WRTC)/cppflags $(WRTC_LIBS):
	@echo "нет mbedTLS и libsrtp в $(WRTC): запустите custom/tools/build_webrtc.sh" >&2; exit 1
endif

# ---------- vo-aacenc (AAC for the microphone) ----------
# Built once: custom/tools/build_aacenc.sh.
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

# ---------- watchdog ----------
# A separate program, started by start.local.sh. Static: runs locked in memory, without the card.
WDOG := $(APP)/out/sd/custom/bin/wdog
.PHONY: wdog
wdog: $(WDOG)
$(WDOG): $(APP)/src/plat/wdog.c | $(BUILD)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -static $< -o $(BUILD)/wdog
	$(STRIP) -o $@ $(BUILD)/wdog
	@ls -l $@

# ---------- video pipeline probe ----------
# Checks on a live camera what reverse engineering cannot give: the "field name → offset" correspondence
# and the channel memory consumption (whether 1440p fits into mmz). Details are in the header of firstframe.c
# and in doc/fullhan-api.md. Not part of the application: its own main(), its own target.
#
#   custom/tools/build.sh firstframe   build
#   custom/tools/probe_run.sh          upload to the camera and run
#
# Linked only with the SDK: common code is not needed here. libdsp does not declare its dependencies
# in NEEDED, so we set the -l order by hand, and libc.so.0 (a uClibc name that musl does not have)
# is covered by a symlink to libc.so — exactly as OpenIPC does for Goke.
#
# We take only what the probe needs: libdsp (VENC/VPSS/SYS_Init) and libvmm (video memory).
# Do NOT add libisp/libispcore here: libispcore requires __assert — this is a uClibc name, musl
# has only __assert_fail. If the ISP is needed (hal_vi_start, item 4.3), cover it with a wrapper
# on the application side rather than throw the library out.
FF_LIBS := -L$(FH_LIB) -ldsp -lvmm

# libc.so.0 is a uClibc name that musl does not have; we cover it with a symlink to our own libc.
# Needed by both firstframe and viprobe, so it is factored out into a separate rule.
$(BUILD)/libc.so.0: | $(BUILD)
	@ln -sf $$($(CC) -print-file-name=libc.so) $@

firstframe: $(BUILD)/firstframe
$(BUILD)/firstframe: $(APP)/src/plat/firstframe.c $(BUILD)/libc.so.0 | $(BUILD)
	@test -f $(FH_LIB)/libdsp.so \
	    || { echo "нет библиотек SDK в $(FH_LIB): запустите custom/tools/get_sdk_libs.sh" >&2; exit 1; }
	$(CC) $(CFLAGS) $(CPPFLAGS) $< $(FF_LIBS) -L$(BUILD) -Wl,-rpath-link,$(BUILD) $(LDFLAGS) -o $@
	@echo "собрано: $@"
	@$(CROSS)readelf -dW $@ | grep -E 'NEEDED|RPATH' || true

# ---------- capture probe (sensor -> ISP -> VPSS) ----------
# libisp and libispcore are needed, and therefore also our wrapper over __assert: this is a name from uClibc,
# musl has only __assert_fail, and their signatures differ (4 arguments against 3).
# Details are in the header of uclibc_compat.c. Verified: with the wrapper both libraries
# link with our musl binary, no unresolved symbols remain.
#
# The cv2003 sensor driver is ours: the SDK contains no sensors, the ISP accepts it through
# API_ISP_SensorRegCb(). The register tables and the gain table are generated from
# custom/sensor/*.txt by the sensor-regs target.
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

# memsize — how much memory the ISP actually asks for (API_ISP_GetBuffSize, without allocation).
# Needed to separate "the library computed garbage" from "failed to allocate a reasonable amount":
# dmesg showed mmb_alloc(isp, 478187776) with a 26 MiB pool.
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

# ispown — own ISP on top of /dev/mem, following the stock scheme, WITHOUT libisp/libispcore.
# The vendor libraries V1.1.0.P12 are unusable on this board: they require nine
# mappings with unknown physical addresses (doc/fullhan-api.md, "analysis of stock
# explained the dead end"). Stock manages with a single mapping 0xe8400000+0x3240 and direct
# register writes — that is what isp_core.c reproduces.
#
# Hence the composition: of the vendor parts only libvmm, and even it is needed only for VPSS memory
# (vpss_core.c). libisp, libispcore and libdsp are not needed at all.
# The sensor adds cv2003_sensor.c (the isp_sensor_if table) and uclibc_compat.c:
# the latter is needed because the sensor driver calls __assert with the uClibc signature.
#
# vpss_core.c — own VPSS on top of the same /dev/isp, bypassing libdsp: that one sends commands with
# type 'V', while this camera's driver knows them only with type 'i'. libvmm is a thin
# wrapper over /dev/vmm, has nothing to do with libdsp, and stock takes memory precisely
# through it (buffer_malloc_withname).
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

# ISP register snapshot for comparison with live stock. Read only, without
# vendor libraries — static, so that it can also run on stock.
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

# Light without vrec: tests hal_light.c itself. How to run — in the header of lightprobe.c.
lightprobe: $(BUILD)/lightprobe
$(BUILD)/lightprobe: $(APP)/src/plat/lightprobe.c $(APP)/src/hal/hal_light.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -o $@
	@echo "собрано: $@"

# Motors without vrec: tests hal_ptz.c itself. How to run — in the header of ptzprobe.c.
ptzprobe: $(BUILD)/ptzprobe
$(BUILD)/ptzprobe: $(APP)/src/plat/ptzprobe.c $(APP)/src/hal/hal_ptz.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -o $@
	@echo "собрано: $@"

# BLE in the Wi-Fi chip: HCI commands through /dev/atbm_ioctl. How to run — in the header of bleprobe.c.
bleprobe: $(BUILD)/bleprobe
$(BUILD)/bleprobe: $(APP)/src/plat/bleprobe.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -o $@
	@echo "собрано: $@"

# Speaker without vrec: tests hal_audio.c itself. Step-by-step run — in the header of aoprobe.c.
aoprobe: $(BUILD)/aoprobe
$(BUILD)/aoprobe: $(APP)/src/plat/aoprobe.c $(APP)/src/hal/hal_audio.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $^ -lm -o $@
	@echo "собрано: $@"

# Microphone without vrec: includes hal_audio.c as a whole. Keys — in the header of aiprobe.c.
aiprobe: $(BUILD)/aiprobe
$(BUILD)/aiprobe: $(APP)/src/plat/aiprobe.c $(APP)/src/hal/hal_audio.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -static $< -lpthread -lm -o $@
	@echo "собрано: $@"

# Network on the accelerator without vrec: nna_core.c on frames from a file. How to run — in the header of nnaprobe.c.
nnaprobe: $(BUILD)/nnaprobe
$(BUILD)/nnaprobe: $(APP)/src/plat/nnaprobe.c $(APP)/src/plat/nna_core.c $(APP)/src/plat/nna_core.h \
                   $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) $(VREC_LD) -lvmm -o $@
	@echo "собрано: $@"

# Background model next to a running vrec. How to run — in the header of bgmprobe.c.
bgmprobe: $(BUILD)/bgmprobe
$(BUILD)/bgmprobe: $(addprefix $(APP)/src/plat/, bgmprobe.c bgm_core.c vpss_core.c bgm_core.h vpss_core.h) \
                   $(BUILD)/libc.so.0 | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) $(VREC_LD) -lvmm -o $@
	@echo "собрано: $@"

# Network on a live frame: the whole HAL as in vrec, but its own main instead of vrec.o. How to run — in the header of npuprobe.c.
npuprobe: $(BUILD)/npuprobe
$(BUILD)/npuprobe: $(BUILD)/npuprobe.o $(filter-out %/core_vrec.o,$(CORE_OBJ)) $(HAL_OBJ) $(PLAT_OBJ) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(BUILD)/libc.so.0
	$(CXX) $(ARCHFLAGS) -Wl,--gc-sections $(filter %.o,$^) $(LIVE_LIBS) $(WRTC_LIBS) $(AAC_LIBS) $(VREC_LD) -lvmm $(LDLIBS) -o $@
	$(STRIP) $@
	@echo "собрано: $@"

# ---------- generation of ISP register tables ----------
# The source of truth is the disassembly of the stock ipcam; a script makes a header
# from it. We do not copy 639 registers and two curves by hand. The ispown build
# checks by itself that they are up to date (--check), so forgetting to regenerate is impossible.
isp-regs:
	python3 -I $(APP)/../tools/gen_isp_regs.py

# ---------- generation of sensor tables ----------
# The source of truth is the text files in custom/sensor (they have comments about VTS, fps and
# where the numbers come from); a script makes headers from them. We do not copy 208 register pairs
# and 249 gain values by hand.
sensor-regs:
	python3 -I $(APP)/../tools/gen_sensor_regs.py

# From the SDK the application needs only libvmm (video memory). It requires libc.so.0, a name from uClibc; for the linker
# it is covered by a symlink, on the camera — by the musl loader itself: it considers libc.* to be itself.
#
# The loader is hardcoded into the binary as a full path on the card: the camera's rootfs is uClibc, there is no /lib/ld-musl-arm.so.1 there,
# and there is no reason to slip it into a foreign rootfs. The directory is the same as LIBS in app.conf.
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

# Header check with the host compiler: that the common headers are consistent with this
# board.mk (all FEAT_* are wired, stubs are in place). The toolchain and SDK are not needed.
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
