CXX ?= c++
BUILD_DIR ?= .build
includes := -Iinclude -I../core/include -I../../include
warnings := -Wall -Wextra -Wpedantic -Werror
CXXFLAGS ?= -O2 -g

.PHONY: all test apple apple-test clean
all: test

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/ipc_protocol.o: src/protocol.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(includes) $(CXXFLAGS) -std=c++20 $(warnings) -MMD -MP -c $< -o $@

$(BUILD_DIR)/ipc_protocol_test.o: tests/protocol_test.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(includes) $(CXXFLAGS) -std=c++20 $(warnings) -MMD -MP -c $< -o $@

$(BUILD_DIR)/ipc_protocol_test: $(BUILD_DIR)/ipc_protocol.o $(BUILD_DIR)/ipc_protocol_test.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) $(LDLIBS) -o $@

test: $(BUILD_DIR)/ipc_protocol_test
	$(BUILD_DIR)/ipc_protocol_test

ifeq ($(shell uname -s),Darwin)
APPLE_CXX := xcrun --sdk macosx clang++
apple_flags := -std=c++20 -arch arm64 -mmacosx-version-min=14.0 $(warnings)
apple_frameworks := -framework Foundation -framework IOSurface -framework Metal
apple_library := $(BUILD_DIR)/libsteamvr_cloud_darwin_control.a
apple_test := $(BUILD_DIR)/ipc_apple_test

$(BUILD_DIR)/ipc_protocol_apple.o: src/protocol.cpp | $(BUILD_DIR)
	$(APPLE_CXX) $(CPPFLAGS) $(includes) $(CXXFLAGS) $(apple_flags) -MMD -MP -c $< -o $@

$(BUILD_DIR)/ipc_control.o: src/control.mm | $(BUILD_DIR)
	$(APPLE_CXX) $(CPPFLAGS) $(includes) $(CXXFLAGS) $(apple_flags) -fobjc-arc -MMD -MP -c $< -o $@

$(apple_library): $(BUILD_DIR)/ipc_protocol_apple.o $(BUILD_DIR)/ipc_control.o
	xcrun --sdk macosx libtool -static -o $@ $^

$(apple_test): tests/apple_test.mm $(apple_library)
	$(APPLE_CXX) $(CPPFLAGS) $(includes) $(CXXFLAGS) $(apple_flags) -fobjc-arc -MMD -MP \
		$^ $(apple_frameworks) $(LDFLAGS) $(LDLIBS) -o $@
	codesign --force --sign - --identifier org.steamvrcloud.control-test $@

apple: $(apple_library) $(apple_test)

apple-test: apple
	@ipc_hash=$$(codesign --display --verbose=4 $(apple_test) 2>&1 | sed -n 's/^CDHash=//p'); \
		test -n "$$ipc_hash" && $(apple_test) "$$ipc_hash"
else
apple apple-test:
	@printf '%s\n' 'The native control adapter requires an Apple silicon macOS SDK.' >&2
	@exit 1
endif

clean:
	$(RM) $(BUILD_DIR)/ipc_protocol_test $(BUILD_DIR)/ipc_protocol_test.d \
		$(BUILD_DIR)/ipc_protocol.o $(BUILD_DIR)/ipc_protocol.d $(BUILD_DIR)/ipc_protocol_test.o \
		$(BUILD_DIR)/ipc_protocol_apple.o $(BUILD_DIR)/ipc_protocol_apple.d \
		$(BUILD_DIR)/ipc_control.o $(BUILD_DIR)/ipc_control.d \
		$(BUILD_DIR)/libsteamvr_cloud_darwin_control.a \
		$(BUILD_DIR)/ipc_apple_test $(BUILD_DIR)/ipc_apple_test.d

-include $(BUILD_DIR)/ipc_protocol.d $(BUILD_DIR)/ipc_protocol_test.d $(BUILD_DIR)/ipc_protocol_apple.d \
	$(BUILD_DIR)/ipc_control.d $(BUILD_DIR)/ipc_apple_test.d
