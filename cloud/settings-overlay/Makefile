BUILD_DIR ?= .build
CXXFLAGS ?= -O2
includes := -Iinclude -I../../include -I../pico/include -I../settings/include -I../settings-ui/include
flags := -std=c++20 -Wall -Wextra -Werror

.PHONY: test apple apple-test
test: $(BUILD_DIR)/test_viewport
	"$<"

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/test_viewport: viewport.cpp test_viewport.cpp include/steamvr_cloud/settings_overlay/viewport.hpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(flags) $(includes) -UNDEBUG viewport.cpp test_viewport.cpp -o "$@"

ifeq ($(shell uname -s),Darwin)
compiler := xcrun --sdk macosx clang++
apple_flags := $(flags) $(includes) -arch arm64 -mmacosx-version-min=14.0
frameworks := -framework Foundation -framework CoreGraphics -framework CoreText -framework IOSurface

apple: $(BUILD_DIR)/test_surface

apple-test: apple
	"$(BUILD_DIR)/test_surface"

$(BUILD_DIR)/viewport.o: viewport.cpp include/steamvr_cloud/settings_overlay/viewport.hpp | $(BUILD_DIR)
	$(compiler) $(CPPFLAGS) $(CXXFLAGS) $(apple_flags) -MMD -MP -c $< -o "$@"

$(BUILD_DIR)/surface.o: surface.mm include/steamvr_cloud/settings_overlay/surface.hpp | $(BUILD_DIR)
	$(compiler) $(CPPFLAGS) $(CXXFLAGS) $(apple_flags) -fobjc-arc -MMD -MP -c $< -o "$@"

$(BUILD_DIR)/libsteamvr_cloud_settings_overlay.a: $(BUILD_DIR)/viewport.o $(BUILD_DIR)/surface.o
	xcrun --sdk macosx libtool -static -o "$@" $^

$(BUILD_DIR)/test_surface: test_surface.mm $(BUILD_DIR)/libsteamvr_cloud_settings_overlay.a
	$(compiler) $(CPPFLAGS) $(CXXFLAGS) $(apple_flags) -fobjc-arc -UNDEBUG $^ $(frameworks) -o "$@"

-include $(BUILD_DIR)/viewport.d $(BUILD_DIR)/surface.d
else
apple apple-test:
	@printf '%s\n' 'The settings surface renderer requires Apple silicon macOS.' >&2
	@exit 1
endif
