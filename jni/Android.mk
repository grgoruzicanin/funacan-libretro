LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)

FUNACAN_ANDROID_MODULE ?= funacan_libretro
LOCAL_MODULE := $(FUNACAN_ANDROID_MODULE)

LOCAL_SRC_FILES := \
	../deps/musashi/m68kcpu.c \
	../deps/musashi/m68kops.c \
	../src/machine.cpp \
	../src/bus/bus.cpp \
	../src/video/ppu.cpp \
	../src/sound/apu.cpp \
	../src/sound/apu_mixer.cpp \
	../src/libretro/libretro.cpp

# SoftFloat headers provide Musashi's extFloat80_t context type only.
LOCAL_C_INCLUDES := \
	$(LOCAL_PATH)/../src \
	$(LOCAL_PATH)/../deps/musashi \
	$(LOCAL_PATH)/../deps/libretro \
	$(LOCAL_PATH)/../deps/softfloat \
	$(LOCAL_PATH)/../deps/softfloat/source/include

LOCAL_CFLAGS := -O3 -DNDEBUG \
	-DM68K_EMULATE_010=M68K_OPT_OFF \
	-DM68K_EMULATE_EC020=M68K_OPT_OFF \
	-DM68K_EMULATE_020=M68K_OPT_OFF \
	-DM68K_EMULATE_030=M68K_OPT_OFF \
	-DM68K_EMULATE_040=M68K_OPT_OFF \
	-DM68K_EMULATE_INT_ACK=M68K_OPT_ON \
	-DM68K_EMULATE_ADDRESS_ERROR=M68K_OPT_ON \
	-DM68K_EMULATE_TRACE=M68K_OPT_ON \
	-DM68K_EMULATE_PREFETCH=M68K_OPT_ON \
	-DM68K_68000_BUS_TIMING=M68K_OPT_ON \
	-DCORE_VERSION=\"1.0.2\" \
	-DCORE_REVISION=\"$(shell git -C $(LOCAL_PATH)/.. describe --always --dirty 2>/dev/null || echo unknown)\"

LOCAL_CPPFLAGS := -std=c++17 -fno-exceptions -fno-rtti -fvisibility=hidden
LOCAL_LDLIBS := -llog

include $(BUILD_SHARED_LIBRARY)
