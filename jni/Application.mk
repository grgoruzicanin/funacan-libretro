APP_ABI := armeabi-v7a arm64-v8a x86 x86_64
APP_PLATFORM := android-21
APP_STL := c++_static
APP_OPTIM := release
APP_CPPFLAGS := -std=c++17
# Opt in on NDK r27; r28+ enable this by default for the 64-bit ABIs.
APP_SUPPORT_FLEXIBLE_PAGE_SIZES := true
