CXX ?= c++
AR ?= ar
BUILD_DIR ?= .build
CORE_BUILD_DIR ?= $(abspath $(BUILD_DIR)/core)
CPPFLAGS += -Iinclude -I../../include -I../core/include
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread

core_library := $(CORE_BUILD_DIR)/libsteamvr_cloud_core.a
library := $(BUILD_DIR)/libsteamvr_cloud_metal.a
test_program := $(BUILD_DIR)/metal_test
pool_object := $(BUILD_DIR)/stereo_pool.o
harness_object := $(BUILD_DIR)/harness_wire.o

.PHONY: all test apple mac-integration clean refresh-core
all: $(library)

test: $(test_program)
	$(test_program)

$(BUILD_DIR):
	mkdir -p $@

refresh-core:
	$(MAKE) -C ../core BUILD_DIR=$(CORE_BUILD_DIR) all

$(core_library): | refresh-core
	@test -f $@

$(BUILD_DIR)/stereo_pool.o: src/stereo_pool.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/harness_wire.o: apple/harness_wire.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(library): $(pool_object)
	$(RM) $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/metal_test.o: tests/metal_test.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(test_program): $(BUILD_DIR)/metal_test.o $(harness_object) $(library) $(core_library)
	$(CXX) $(CXXFLAGS) $(filter %.o %.a,$^) $(LDFLAGS) $(LDLIBS) -o $@

ifeq ($(shell uname -s)-$(shell uname -m),Darwin-arm64)
APPLE_CXX ?= xcrun --sdk macosx clang++
DARWIN_BUILD_DIR ?= $(abspath $(BUILD_DIR)/darwin-ipc)
darwin_library := $(DARWIN_BUILD_DIR)/libsteamvr_cloud_darwin_control.a
darwin_frameworks := -framework Foundation -framework IOSurface -framework Metal
apple_flags := -arch arm64 -mmacosx-version-min=14.0
smoke_program := $(BUILD_DIR)/metal_ipc_smoke

.PHONY: refresh-darwin
refresh-darwin:
	$(MAKE) -C ../darwin-ipc BUILD_DIR=$(DARWIN_BUILD_DIR) apple

$(darwin_library): | refresh-darwin
	@test -f $@

apple: $(smoke_program)

mac-integration: $(smoke_program)
	/bin/bash apple/run_integration.sh "$(abspath $(smoke_program))" \
		"$$STEAMVR_METAL_SIGN_IDENTITY" "$$STEAMVR_METAL_TEAM_ID"

$(BUILD_DIR)/apple_stereo.o: apple/apple_stereo.mm | $(BUILD_DIR)
	$(APPLE_CXX) $(CPPFLAGS) $(CXXFLAGS) $(apple_flags) -fobjc-arc -MMD -MP -c $< -o $@

$(BUILD_DIR)/metal_ipc_smoke.o: apple/metal_ipc_smoke.mm | $(BUILD_DIR)
	$(APPLE_CXX) $(CPPFLAGS) -I../darwin-ipc/include $(CXXFLAGS) $(apple_flags) -fobjc-arc -MMD -MP -c $< -o $@

$(smoke_program): $(BUILD_DIR)/metal_ipc_smoke.o $(BUILD_DIR)/apple_stereo.o $(harness_object) $(library) \
		$(core_library) $(darwin_library)
	$(APPLE_CXX) $(apple_flags) $(filter %.o %.a,$^) $(darwin_frameworks) $(LDFLAGS) $(LDLIBS) -o $@
else
apple mac-integration:
	@printf '%s\n' 'The Metal integration target requires an Apple silicon Mac and its SDK.' >&2
	@exit 1
endif

clean:
	$(RM) -r $(BUILD_DIR)

-include $(pool_object:.o=.d) $(harness_object:.o=.d) $(BUILD_DIR)/metal_test.d $(BUILD_DIR)/apple_stereo.d \
	$(BUILD_DIR)/metal_ipc_smoke.d
