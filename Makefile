# funacan - Libretro core for the Funtech Super A'Can
#
#   make                 build funacan_libretro.so (host platform detected)
#   make platform=unix   Linux / BSD
#   make platform=win    Windows (MinGW-w64)
#   make platform=osx    macOS
#   make platform=ios-arm64 iOS / iPadOS device
#   make platform=tvos-arm64 tvOS
#   make platform=emscripten      wasm32 archive for static frontend linking
#   make platform=emscripten-wasm wasm32 side module for dynamic linking
#   ndk-build -C jni              Android
#   make clean
#
# Cross compilation: override CC, CXX and AR as needed.

ifeq ($(platform),)
	UNAME_S := $(shell uname -s)
	ifeq ($(UNAME_S),Darwin)
		platform := osx
	else ifneq ($(findstring MINGW,$(UNAME_S))$(findstring MSYS,$(UNAME_S)),)
		platform := win
	else
		platform := unix
	endif
endif

TARGET_NAME := funacan
BUILD_DIR := build/$(platform)
.DEFAULT_GOAL := all

WINDOWS_PLATFORMS := win win32 win64
ifneq (,$(filter $(WINDOWS_PLATFORMS),$(platform)))
	TARGET := $(TARGET_NAME)_libretro.dll
	# The GNU PE linker's automatic preferred base hashes the output path.
	SHARED := -shared -static -Wl,--no-undefined,--no-insert-timestamp,--disable-auto-image-base
	PLATFORM_FLAGS :=
	FRONTEND_LIBS := -static
else ifeq ($(platform),osx)
	APPLE_ARCH ?= $(shell uname -m)
	TARGET := $(TARGET_NAME)_libretro.dylib
	SHARED := -dynamiclib -Wl,-undefined,dynamic_lookup
	MACOS_MIN := $(if $(filter arm64,$(APPLE_ARCH)),11.0,10.13)
	PLATFORM_FLAGS := -arch $(APPLE_ARCH) -mmacosx-version-min=$(MACOS_MIN)
else ifneq (,$(findstring ios,$(platform)))
	TARGET := $(TARGET_NAME)_libretro_ios.dylib
	SHARED := -dynamiclib
	PLATFORM_FLAGS := -target arm64-apple-ios11.0 -isysroot "$(shell xcrun --sdk iphoneos --show-sdk-path)"
else ifneq (,$(findstring tvos,$(platform)))
	TARGET := $(TARGET_NAME)_libretro_tvos.dylib
	SHARED := -dynamiclib
	PLATFORM_FLAGS := -target arm64-apple-tvos11.0 -isysroot "$(shell xcrun --sdk appletvos --show-sdk-path)"
else ifneq (,$(filter emscripten emscripten-wasm,$(platform)))
	# Honour an explicit toolchain or the environment set by emmake.
	ifeq ($(origin CC),default)
		CC := emcc
	endif
	ifeq ($(origin CXX),default)
		CXX := em++
	endif
	ifeq ($(origin AR),default)
		AR := emar
	endif
	ifeq ($(platform),emscripten)
		# Libretro's template expects a .bc filename but passes it to
		# RetroArch as a static archive of wasm32 objects.
		TARGET := $(TARGET_NAME)_libretro_emscripten.bc
	else
		TARGET := $(TARGET_NAME)_libretro.wasm
		SHARED := -O3 -sSIDE_MODULE=1
		PLATFORM_FLAGS := -fPIC
	endif
else
	TARGET := $(TARGET_NAME)_libretro.so
	SHARED := -shared -Wl,--no-undefined
	PLATFORM_FLAGS := -fPIC
endif

# A private object tree also gets a private default binary. Pass TARGET
# explicitly when exporting a core elsewhere.
ifneq ($(BUILD_DIR),build/$(platform))
	TARGET := $(BUILD_DIR)/$(TARGET)
endif

include Makefile.common

CC ?= cc
CXX ?= c++
AR ?= ar
HOSTCC ?= cc
GIT_REV := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
CC_ID := $(shell $(CC) --version 2>/dev/null | head -n 1)
CXX_ID := $(shell $(CXX) --version 2>/dev/null | head -n 1)

EXTRA_CFLAGS ?=
EXTRA_CXXFLAGS ?=
EXTRA_LDFLAGS ?=
COMMON_FLAGS_BASE := -O3 -fvisibility=hidden -DNDEBUG -MMD -MP \
	-ffile-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=. \
	-DCORE_REVISION=\"$(GIT_REV)\" \
	$(PLATFORM_FLAGS)
COMMON_FLAGS := $(COMMON_FLAGS_BASE) $(CORE_DEFINES) $(CORE_INCLUDES)
CFLAGS += $(COMMON_FLAGS) $(EXTRA_CFLAGS)
CXXFLAGS += $(COMMON_FLAGS) -fno-exceptions -fno-rtti -std=c++17 $(EXTRA_CXXFLAGS)
LDFLAGS += $(EXTRA_LDFLAGS)
FRONTEND_LIBS ?= -ldl

MUSASHI_OBJS := $(addprefix $(BUILD_DIR)/,$(MUSASHI_SRCS:.c=.o))
OBJS := $(MUSASHI_OBJS) \
        $(addprefix $(BUILD_DIR)/,$(CORE_SRCS:.cpp=.o))
DEPS := $(OBJS:.o=.d)

# Compile and link settings are tracked separately.  A changed compiler,
# define, flag or git revision rebuilds every object; a changed linker flag
# (including extra LDFLAGS such as --build-id=none) or object list relinks the
# target without needlessly recompiling. Compiler version changes are part
# of the identity too, so a toolchain upgrade cannot leave stale objects.
BUILD_CONFIG := $(BUILD_DIR)/.build-config
LINK_CONFIG := $(BUILD_DIR)/.link-config
$(BUILD_CONFIG): FORCE
	@mkdir -p $(dir $@)
	@{ echo '$(CC)'; echo '$(CC_ID)'; echo '$(CXX)'; echo '$(CXX_ID)'; \
	   echo '$(CFLAGS)'; echo '$(CXXFLAGS)'; } > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp
$(LINK_CONFIG): FORCE
	@mkdir -p $(dir $@)
	@{ echo '$(CXX)'; echo '$(CXX_ID)'; echo '$(PLATFORM_FLAGS)'; \
	   echo '$(AR)'; echo '$(SHARED)'; echo '$(LDFLAGS)'; echo '$(TARGET)'; \
	   echo '$(FRONTEND_LIBS)'; echo '$(OBJS)'; } > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp
FORCE:

all: $(TARGET)

$(TARGET): $(OBJS) $(LINK_CONFIG)
ifeq ($(platform),emscripten)
	rm -f $@
	$(AR) rcs $@ $(OBJS)
else
	$(CXX) $(PLATFORM_FLAGS) $(SHARED) $(OBJS) $(LDFLAGS) -o $@
endif

$(BUILD_DIR)/%.o: %.c $(BUILD_CONFIG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.cpp $(BUILD_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Musashi's opcode tables are generated from m68k_in.c.  The generated files
# are kept in the repository for reproducible builds; this rule is only a
# convenience for maintainers editing the Musashi sources. Generate the C
# file first; the header rule only runs the generator if the C rule did not
# restore a missing header. This also works with GNU make 3.81.
generate_musashi = $(HOSTCC) -O2 -o deps/musashi/m68kmake.tmp deps/musashi/m68kmake.c && \
	mv deps/musashi/m68kmake.tmp deps/musashi/m68kmake && \
	cd deps/musashi && ./m68kmake . m68k_in.c

deps/musashi/m68kops.c: deps/musashi/m68k_in.c deps/musashi/m68kmake.c
	$(generate_musashi)

deps/musashi/m68kops.h: deps/musashi/m68kops.c
	@test -f $@ || ($(generate_musashi))
	@touch $@

$(addprefix $(BUILD_DIR)/deps/musashi/,m68kcpu.o m68kops.o): deps/musashi/m68kops.h

# The 68000 has no FPU. Only the standalone SoftFloat test needs its objects.
SOFTFLOAT_CONFIG := deps/softfloat/softfloat.mk
include $(SOFTFLOAT_CONFIG)
SOFTFLOAT_OBJS := $(addprefix $(BUILD_DIR)/,$(SOFTFLOAT_SRCS:.c=.o))
SOFTFLOAT_TEST_FLAGS := $(SOFTFLOAT_DEFINES) $(SOFTFLOAT_INCLUDES)
TEST_BIN_DIR := $(BUILD_DIR)/tests
TEST_COMPONENTS := $(TEST_BIN_DIR)/test_components
TEST_BUS := $(TEST_BIN_DIR)/test_bus
TEST_M68K_BUS := $(TEST_BIN_DIR)/test_m68k_bus
TEST_CRC32 := $(TEST_BIN_DIR)/test_crc32
TEST_SOFTFLOAT := $(TEST_BIN_DIR)/test_softfloat
TEST_SOFTFLOAT_ABI_C := $(TEST_BIN_DIR)/softfloat_abi_c.o
TEST_SOFTFLOAT_ABI_CPP := $(TEST_BIN_DIR)/softfloat_abi_cpp.o
TEST_RUNNER ?=
TEST_M6502 := $(TEST_BIN_DIR)/m6502_verify
TEST_FRONTEND := $(TEST_BIN_DIR)/funacan_frontend$(if $(filter $(WINDOWS_PLATFORMS),$(platform)),.exe)

-include $(DEPS) $(SOFTFLOAT_OBJS:.o=.d) $(TEST_SOFTFLOAT_ABI_C:.o=.d) $(TEST_SOFTFLOAT_ABI_CPP:.o=.d)

test: $(OBJS) $(TEST_COMPONENTS) $(TEST_BUS) $(TEST_M68K_BUS) $(TEST_CRC32) $(TEST_SOFTFLOAT) $(TEST_M6502)
	$(TEST_RUNNER) $(TEST_COMPONENTS)
	$(TEST_RUNNER) $(TEST_BUS)
	$(TEST_RUNNER) $(TEST_M68K_BUS)
	$(TEST_RUNNER) $(TEST_CRC32)
	$(TEST_RUNNER) $(TEST_SOFTFLOAT)
	$(TEST_RUNNER) $(TEST_M6502) --selftest

test-tools:
	python3 tests/test_video_tools.py
	python3 tests/test_release.py
	sh tests/test_build.sh

frontend: $(TEST_FRONTEND)

CORE_HEADERS := $(shell find src -name '*.h')

$(TEST_COMPONENTS): tests/test_components.cpp src/sound/apu.cpp src/sound/apu_mixer.cpp src/video/ppu.cpp $(CORE_HEADERS) $(BUILD_CONFIG) $(LINK_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -DFUNACAN_TEST $(LDFLAGS) -Itests -o $@ $(filter %.cpp,$^)

$(TEST_CRC32): tests/test_crc32.cpp $(CORE_HEADERS) $(BUILD_CONFIG) $(LINK_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter %.cpp,$^)

$(TEST_BUS): tests/test_bus.cpp $(CORE_HEADERS) deps/musashi/m68k.h $(BUILD_CONFIG) $(LINK_CONFIG) $(BUILD_DIR)/src/machine.o $(BUILD_DIR)/src/bus/bus.o $(BUILD_DIR)/src/video/ppu.o $(BUILD_DIR)/src/sound/apu.o $(BUILD_DIR)/src/sound/apu_mixer.o $(MUSASHI_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter %.cpp %.o,$^)

$(TEST_M68K_BUS): tests/test_m68k_bus.cpp deps/musashi/m68k.h $(BUILD_CONFIG) $(LINK_CONFIG) $(MUSASHI_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter %.cpp %.o,$^)

$(SOFTFLOAT_OBJS): $(BUILD_DIR)/%.o: %.c $(BUILD_CONFIG) $(SOFTFLOAT_CONFIG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SOFTFLOAT_TEST_FLAGS) -c $< -o $@

$(TEST_SOFTFLOAT_ABI_C): tests/softfloat_abi.c tests/softfloat_abi.h $(BUILD_CONFIG) $(SOFTFLOAT_CONFIG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SOFTFLOAT_TEST_FLAGS) -Itests -c $< -o $@

$(TEST_SOFTFLOAT_ABI_CPP): tests/softfloat_abi.cpp tests/softfloat_abi.h $(BUILD_CONFIG) $(SOFTFLOAT_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SOFTFLOAT_TEST_FLAGS) -Itests -c $< -o $@

$(TEST_SOFTFLOAT): tests/test_softfloat.cpp tests/softfloat_abi.h $(TEST_SOFTFLOAT_ABI_C) $(TEST_SOFTFLOAT_ABI_CPP) $(SOFTFLOAT_OBJS) $(BUILD_CONFIG) $(LINK_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SOFTFLOAT_TEST_FLAGS) $(LDFLAGS) -Itests -o $@ $(filter %.cpp %.o,$^)

$(TEST_M6502): tools/cpu/m6502_verify.cpp src/sound/m6502.h $(BUILD_CONFIG) $(LINK_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -Isrc/sound -o $@ $(filter %.cpp,$^)

$(TEST_FRONTEND): tests/frontend.cpp deps/libretro/libretro.h $(BUILD_CONFIG) $(LINK_CONFIG)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter %.cpp,$^) $(FRONTEND_LIBS)

VERSION ?= 1.0.0
DIST_DIR ?= dist

dist: $(TARGET)
	python3 tools/package_release.py --version "$(VERSION)" --core "$(TARGET)" \
		--platform "$(DIST_PLATFORM)" --arch "$(DIST_ARCH)" --revision "$(GIT_REV)" --out "$(DIST_DIR)"

dist-source:
	python3 tools/package_release.py --version "$(VERSION)" --revision "$(GIT_REV)" --out "$(DIST_DIR)" --source-only

clean:
	rm -rf -- "$(BUILD_DIR)"
	rm -f -- "$(TARGET)"

.PHONY: all clean test test-tools frontend dist dist-source FORCE
